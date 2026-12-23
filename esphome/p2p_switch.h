// Peer-to-peer wall switch: a press calls the Shelly directly; the Shelly calls back; only that callback changes the light.
// No hub, no Home Assistant. The switch registers its own callbacks (webhooks) and corrects them when its address changes.
#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClient.h>
#include <FreeRTOS.h>
#include <queue.h>
#include <task.h>
#include "esphome/core/hal.h"
#include "esphome/components/web_server_base/web_server_base.h"

namespace p2p {
struct Gang { const char *ip; int ch; int led; };
// EDIT THIS: Shelly address, output number (from 0), and this switch's name (used to name its webhooks).
static const Gang G[3] = {{"192.168.1.101", 0, 24}, {"192.168.1.101", 1, 26}, {"192.168.1.102", 0, 14}};  // top, middle, bottom
static const char *NAME = "wall-switch-1";
static const int ENABLE_PIN = 11;       // lights work only while this pin is released (pull-up)
static volatile int8_t want[3] = {-1, -1, -1}; // last value the Shelly reported; -1 = unknown
static int8_t shown[3] = {-1, -1, -1};
static volatile uint32_t pressed_at[3], round_trip[3], rpc_ms[3], callbacks[3], errors[3];
static volatile bool registered[3];
static QueueHandle_t q;
static char reg_ip[16] = "";

// POST /rpc. Returns the body ("" on failure).
static String rpc(const char *ip, const String &method, const String &params) {
  WiFiClient c; c.setTimeout(2000);
  bool up = false;                                                  // retry only the connection: nothing was sent yet, so a toggle can't run twice
  for (int k = 0; k < 3 && !(up = c.connect(ip, 80, 1000)); k++) vTaskDelay(pdMS_TO_TICKS(150));
  if (!up) return "";
  String b = "{\"id\":1,\"method\":\"" + method + "\",\"params\":" + params + "}";
  String r = "POST /rpc HTTP/1.1\r\nHost: " + String(ip) + "\r\nConnection: close\r\nContent-Type: application/json\r\nContent-Length: " + String((unsigned) b.length()) + "\r\n\r\n" + b;
  c.write((const uint8_t *) r.c_str(), r.length());
  String out; uint32_t t = millis(); int len = -1, body = -1;
  while (millis() - t < 2500 && out.length() < 6000) {
    int n = c.available();
    if (n > 0) { uint8_t buf[257]; int k = c.read(buf, n > 256 ? 256 : n); if (k > 0) { buf[k] = 0; out += (const char *) buf; } }
    else if (!c.connected()) break;
    else vTaskDelay(pdMS_TO_TICKS(4));
    if (body < 0 && (body = out.indexOf("\r\n\r\n")) >= 0) { int p = out.indexOf("Content-Length:"); if (p >= 0) len = out.substring(p + 15).toInt(); }
    if (body >= 0 && len >= 0 && (int) out.length() >= body + 4 + len) break;
  }
  c.stop();
  if (out.indexOf(" 200 ") < 0 || body < 0 || out.indexOf("\"error\"", body) >= 0) return "";
  return out.substring(body + 4);
}

static void read_state(int i) {
  uint32_t before = callbacks[i];
  String b;
  for (int k = 0; k < 3 && b.indexOf("\"output\":") < 0; k++) { if (k) vTaskDelay(pdMS_TO_TICKS(400)); b = rpc(G[i].ip, "Switch.GetStatus", "{\"id\":" + String(G[i].ch) + "}"); }
  if (b.indexOf("\"output\":") < 0) { errors[i]++; return; }
  if (callbacks[i] == before) want[i] = b.indexOf("\"output\":true") >= 0;   // a newer callback wins
}

static bool ensure_hooks(int i, const String &me) {
  String list = rpc(G[i].ip, "Webhook.List", "{}");
  if (list.indexOf("\"hooks\"") < 0) return false;
  for (int on = 0; on < 2; on++) {
    String name = String(NAME) + "-" + String(i) + (on ? "-on" : "-off"), url = "http://" + me + "/cb/" + String(i) + "/" + String(on);
    int p = list.indexOf("\"" + name + "\"");
    String body = "\"cid\":" + String(G[i].ch) + ",\"enable\":true,\"event\":\"" + (on ? "switch.on" : "switch.off") + "\",\"name\":\"" + name + "\",\"urls\":[\"" + url + "\"]}";
    if (p < 0) { if (rpc(G[i].ip, "Webhook.Create", "{" + body) == "") return false; continue; }
    if (list.indexOf("\"" + url + "\"") >= 0) continue;                       // already right: no write
    int k = list.lastIndexOf("\"id\":", p); if (k < 0) return false;
    if (rpc(G[i].ip, "Webhook.Update", "{\"id\":" + String(list.substring(k + 5).toInt()) + "," + body) == "") return false;
  }
  return true;
}

static bool all_known() { for (int i = 0; i < 3; i++) if (!registered[i] || want[i] < 0) return false; return true; }

// Presses first; otherwise once a minute compare with the Shellys (their callbacks have no retries).
static void worker(void *) {
  uint32_t last = 0; bool first = true;
  for (;;) {
    int8_t b;
    if (xQueueReceive(q, &b, pdMS_TO_TICKS(500)) == pdTRUE) {
      uint32_t t = millis();
      if (rpc(G[b].ip, "Switch.Toggle", "{\"id\":" + String(G[b].ch) + "}") == "") errors[b]++;
      rpc_ms[b] = millis() - t;
      continue;
    }
    if (WiFi.status() != WL_CONNECTED) { first = true; continue; }
    IPAddress a = WiFi.localIP(); char ab[16]; snprintf(ab, sizeof ab, "%u.%u.%u.%u", a[0], a[1], a[2], a[3]); String me = ab;
    if (me == "0.0.0.0") continue;
    if (me != reg_ip) { for (int i = 0; i < 3; i++) registered[i] = false; strncpy(reg_ip, me.c_str(), 15); first = true; }
    if (!first && millis() - last < (all_known() ? 60000u : 5000u)) continue;
    first = false; last = millis();
    for (int i = 0; i < 3 && uxQueueMessagesWaiting(q) == 0; i++) { registered[i] = ensure_hooks(i, me); read_state(i); }
  }
}

class Handler : public AsyncWebHandler {
 public:
  bool canHandle(AsyncWebServerRequest *r) const override { return r->url().startsWith("/cb/") || r->url() == "/state"; }
  void handleRequest(AsyncWebServerRequest *r) override {
    String u = r->url();
    if (u == "/state") {
      String s = "{\"ip\":\"" + String(reg_ip) + "\",\"uptime\":" + String((unsigned) (millis() / 1000)) + ",\"gangs\":[";
      for (int i = 0; i < 3; i++) s += String(i ? "," : "") + "{\"on\":" + String(want[i]) + ",\"registered\":" + String(registered[i] ? 1 : 0) + ",\"callbacks\":" + String((unsigned) callbacks[i]) + ",\"rpc_ms\":" + String((unsigned) rpc_ms[i]) + ",\"press_to_callback_ms\":" + String((unsigned) round_trip[i]) + ",\"errors\":" + String((unsigned) errors[i]) + "}";
      r->send(200, "application/json", s + "]}"); return;
    }
    int i = u.length() == 7 ? u[4] - '0' : -1, v = u.length() == 7 ? u[6] - '0' : -1;
    if (i < 0 || i > 2 || v < 0 || v > 1) { r->send(400, "text/plain", "bad"); return; }
    callbacks[i]++; want[i] = v;
    if (pressed_at[i]) { round_trip[i] = millis() - pressed_at[i]; pressed_at[i] = 0; }
    r->send(200, "text/plain", "ok");
  }
};

inline void setup() {
  pinMode(ENABLE_PIN, INPUT_PULLUP);
  for (auto &g : G) { pinMode(g.led, OUTPUT); digitalWrite(g.led, LOW); }
  q = xQueueCreate(6, sizeof(int8_t));
  auto *w = esphome::web_server_base::global_web_server_base; w->init(); w->add_handler(new Handler());
  xTaskCreate(worker, "p2p", 6144 / sizeof(StackType_t), nullptr, 3, nullptr);
}
inline void press(int8_t i) { pressed_at[i] = millis(); xQueueSend(q, &i, 0); }
// The weak pull-up lights the lamp without moving the relay on the same pin; driving it high would click.
inline void loop() {
  for (int i = 0; i < 3; i++) { int8_t v = want[i]; if (v == shown[i]) continue; shown[i] = v;
    if (v == 1) pinMode(G[i].led, INPUT_PULLUP); else { pinMode(G[i].led, OUTPUT); digitalWrite(G[i].led, LOW); } }
}
}  // namespace p2p
