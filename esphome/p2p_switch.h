// Wall switch without a hub. Button 1 is the top one. Each button has an action and a target, set from Home Assistant (p2p_button.yaml):
//   Shelly          192.168.1.101/4    output 1-4. The switch calls the Shelly; the Shelly calls back (/b/<button>/<0|1>) and only that changes the light.
//   Home Assistant  input_button.x, binary_sensor.y   runs the first (automation, script, scene, button, input_button, input_boolean, switch or light) over the
//                                       ESPHome connection; the light follows the second (optional).
//   AC              192.168.1.110/L1.001   CoolMaster address / unit, over its TCP port 10102. It can't call back, so the switch asks it.
#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClient.h>
#include <FreeRTOS.h>
#include <queue.h>
#include <task.h>
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/components/api/api_server.h"
#include "esphome/components/web_server_base/web_server_base.h"

namespace p2p {
enum Type : int8_t { NONE, SHELLY, HA, AC, BAD };        
enum Status : int8_t { S_NONE, S_BAD, S_WAIT, S_OK, S_SHELLY, S_COOL, S_UNIT, S_HA };
static const char *const STATUS[] = {"Not set", "Check target", "Connecting", "OK", "Shelly not reachable", "CoolMaster not reachable", "AC unit not found", "Waiting for Home Assistant"};
static const int MAX = 4, ENABLE_PIN = 11;               // lights work only while the enable pin is released (pull-up)
struct Target { int8_t type; char ip[16]; int ch; char unit[12]; };

static int count = 0, led[MAX];
static Target T[MAX] = {}, old_t[MAX] = {};              // old_t: a Shelly that still has our callbacks
static char reg_ip[16] = "";
static volatile uint8_t old_tries[MAX];
static volatile uint16_t gen[MAX];                       // counts edits: results for an older target are dropped
static volatile int8_t want[MAX] = {-1, -1, -1, -1}, status[MAX];   // want: last reported value, -1 = unknown
static volatile uint32_t pressed_at[MAX], round_trip[MAX], callbacks[MAX], errors[MAX], next_check[MAX], fast_until[MAX];
static QueueHandle_t q;
// Main loop only:
static std::string action_s[MAX], target_s[MAX], run_s[MAX], follow_s[MAX], subscribed[MAX];
static char label[MAX][48];                              // the Shelly output's own name (written by the worker)
static std::vector<std::pair<const char *, const char *>> ac_names;   // unit -> name, only for the status text
static uint32_t edited[MAX], reboot_at = 0;
static bool relay[MAX] = {};                             // switched only from Home Assistant; off at startup

static Target target(int i) { Target t; taskENTER_CRITICAL(); t = T[i]; taskEXIT_CRITICAL(); return t; }  // the macros open a scope
static void report(int i, bool on) {
  want[i] = on;
  if (pressed_at[i]) { round_trip[i] = millis() - pressed_at[i]; pressed_at[i] = 0; }
}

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

static bool shelly_state(int i, const Target &g, uint16_t v) {
  uint32_t before = callbacks[i];
  String b = rpc(g.ip, "Switch.GetStatus", "{\"id\":" + String(g.ch) + "}");
  if (b.indexOf("\"output\":") < 0) return false;
  if (callbacks[i] == before && gen[i] == v) want[i] = b.indexOf("\"output\":true") >= 0;   // a newer callback wins
  return true;
}
static void read_label(int i, const Target &g, uint16_t v) {
  String b = rpc(g.ip, "Switch.GetConfig", "{\"id\":" + String(g.ch) + "}"); int p = b.indexOf("\"name\":\""); if (p < 0) return;
  String s = b.substring(p + 8, b.indexOf("\"", p + 8)); char l[48] = ""; if (s.length() >= sizeof l || s.indexOf("\\") >= 0) return;
  strcpy(l, s.c_str());
  taskENTER_CRITICAL(); if (gen[i] == v) memcpy(label[i], l, sizeof l); taskEXIT_CRITICAL();
}
static String hook_name(int i, int on) { return String(esphome::App.get_name().c_str()) + "-" + String(i + 1) + (on ? "-on" : "-off"); }

static bool ensure_hooks(int i, const Target &g) {
  String list = rpc(g.ip, "Webhook.List", "{}");
  if (list.indexOf("\"hooks\"") < 0) return false;
  for (int on = 0; on < 2; on++) {
    String name = hook_name(i, on), url = "http://" + String(reg_ip) + "/b/" + String(i + 1) + "/" + String(on);
    int p = list.indexOf("\"" + name + "\"");
    String body = "\"cid\":" + String(g.ch) + ",\"enable\":true,\"event\":\"" + (on ? "switch.on" : "switch.off") + "\",\"name\":\"" + name + "\",\"urls\":[\"" + url + "\"]}";
    if (p < 0) { if (rpc(g.ip, "Webhook.Create", "{" + body) == "") return false; continue; }
    int c = list.lastIndexOf("\"cid\":", p);
    if (list.indexOf("\"" + url + "\"") >= 0 && c >= 0 && list.substring(c + 6).toInt() == g.ch) continue;   // already right: no write
    int k = list.lastIndexOf("\"id\":", p); if (k < 0) return false;
    if (rpc(g.ip, "Webhook.Update", "{\"id\":" + String(list.substring(k + 5).toInt()) + "," + body) == "") return false;
  }
  return true;
}
// The button moved to something else: remove its callbacks from the previous Shelly.
static void remove_old_hooks(int i) {
  if (!old_tries[i]) return;
  Target o, n = target(i); taskENTER_CRITICAL(); o = old_t[i]; taskEXIT_CRITICAL();
  if (n.type == SHELLY && !strcmp(o.ip, n.ip)) { old_tries[i] = 0; return; }  // moved back
  String list = rpc(o.ip, "Webhook.List", "{}"); bool ok = list.indexOf("\"hooks\"") >= 0;
  for (int on = 0; ok && on < 2; on++) {
    int p = list.indexOf("\"" + hook_name(i, on) + "\""), k = p < 0 ? -1 : list.lastIndexOf("\"id\":", p);
    if (k >= 0) ok = rpc(o.ip, "Webhook.Delete", "{\"id\":" + String(list.substring(k + 5).toInt()) + "}") != "";
  }
  old_tries[i] = ok ? 0 : old_tries[i] - 1;
}

// One CoolMaster command; returns the reply, "" if there was none. Prompt ">" before and after.
static String cool(const char *ip, const String &cmd) {
  WiFiClient c; if (!c.connect(ip, 10102, 1000)) return "";
  String out; bool sent = false; uint32_t t = millis();
  while (millis() - t < 2500) {
    int n = c.available();
    if (n <= 0) { if (!c.connected()) break; vTaskDelay(pdMS_TO_TICKS(4)); continue; }
    uint8_t buf[129]; int k = c.read(buf, n > 128 ? 128 : n); if (k <= 0) continue;
    buf[k] = 0; out += (const char *) buf;
    if (!out.endsWith(">")) continue;
    if (sent) { c.stop(); return out; }
    sent = true; out = ""; String l = cmd + "\r\n"; c.write((const uint8_t *) l.c_str(), l.length());
  }
  c.stop(); return "";
}
// 1 on, 0 off, -1 no answer, -2 no such unit
static int ac_state(const Target &g) {
  String r = cool(g.ip, "ls2 " + String(g.unit)); if (r == "") return -1;
  int p = r.indexOf(String(g.unit) + " "); if (p < 0) return -2;
  String s = r.substring(p + strlen(g.unit)); s.trim();
  return s.startsWith("ON") ? 1 : s.startsWith("OFF") ? 0 : -2;
}
static void ac_check(int i, const Target &g, uint16_t v) {
  int s = ac_state(g); if (gen[i] != v) return;
  status[i] = s >= 0 ? S_OK : s == -1 ? S_COOL : S_UNIT;
  if (s < 0) return;
  if (want[i] >= 0 && s != want[i]) fast_until[i] = 0;                        // the change we waited for
  if (s != want[i]) report(i, s);
}

static void do_press(int i) {
  Target g = target(i); bool ok = false;
  if (g.type == SHELLY) ok = rpc(g.ip, "Switch.Toggle", "{\"id\":" + String(g.ch) + "}") != "";
  if (g.type == AC) {
    int s = ac_state(g);
    if (s >= 0) ok = cool(g.ip, String(s ? "off " : "on ") + g.unit).indexOf("OK") >= 0;
    if (ok) { want[i] = s; fast_until[i] = millis() + 10000; next_check[i] = millis() + 300; }   // the light waits until the unit itself says so
  }
  if (!ok) { errors[i]++; pressed_at[i] = 0; }
}

// Presses first; otherwise one button's check at a time: AC every 10 s (every 0.5 s after a press), Shelly once a minute (its callbacks have no retries).
static void worker(void *) {
  for (;;) {
    int8_t b;
    if (xQueueReceive(q, &b, pdMS_TO_TICKS(100)) == pdTRUE) { do_press(b); continue; }
    if (WiFi.status() != WL_CONNECTED) continue;
    IPAddress a = WiFi.localIP(); if (a[0] == 0) continue;
    char me[16]; snprintf(me, sizeof me, "%u.%u.%u.%u", a[0], a[1], a[2], a[3]);
    if (strcmp(me, reg_ip)) { strcpy(reg_ip, me); for (int i = 0; i < count; i++) next_check[i] = millis(); }
    for (int i = 0; i < count; i++) {
      if ((int32_t) (millis() - next_check[i]) < 0) continue;
      uint16_t v = gen[i]; Target g = target(i); uint32_t wait = 60000;
      next_check[i] = millis() + wait;                                         // an edit meanwhile overrides it
      remove_old_hooks(i);
      if (g.type == SHELLY) {
        bool ok = ensure_hooks(i, g) && shelly_state(i, g, v);
        if (ok) read_label(i, g, v);
        if (gen[i] == v) status[i] = ok ? S_OK : S_SHELLY;
        if (!ok) wait = 5000;
      } else if (g.type == AC) { ac_check(i, g, v); wait = (int32_t) (fast_until[i] - millis()) > 0 && fast_until[i] ? 500 : 10000; }
      if (old_tries[i]) wait = 5000;
      if (gen[i] == v) next_check[i] = millis() + wait;
      break;
    }
  }
}

// ---- settings (main loop) ----
static bool parse_ip(const std::string &s, char *out) {
  unsigned a, b, c, d; char x;
  if (sscanf(s.c_str(), "%u.%u.%u.%u%c", &a, &b, &c, &d, &x) != 4 || a < 1 || a > 223 || b > 255 || c > 255 || d < 1 || d > 254) return false;
  snprintf(out, 16, "%u.%u.%u.%u", a, b, c, d); return true;
}
static const char *ha_verb(const std::string &e) {
  static const char *const V[][2] = {{"automation.", "trigger"}, {"script.", "turn_on"}, {"scene.", "turn_on"}, {"input_button.", "press"}, {"button.", "press"}, {"input_boolean.", "toggle"}, {"switch.", "toggle"}, {"light.", "toggle"}};
  for (auto &v : V) { size_t n = strlen(v[0]); if (e.size() > n && e.compare(0, n, v[0]) == 0 && e.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_", n) == std::string::npos) return v[1]; }
  return nullptr;
}
inline std::string ha_action(int n) { const std::string &e = run_s[n - 1]; const char *v = ha_verb(e); return v ? e.substr(0, e.find('.') + 1) + v : ""; }
inline std::string ha_entity(int n) { return run_s[n - 1]; }
static std::string trim(std::string s) {
  while (!s.empty() && s.back() == ' ') s.pop_back();
  while (!s.empty() && s.front() == ' ') s.erase(0, 1);
  return s;
}

static void apply(int i) {
  Target n = {}; const std::string &s = target_s[i], &a = action_s[i]; bool ok = true;
  if (a == "Shelly") {
    n.type = SHELLY;
    size_t p = s.find('/'); ok = p != std::string::npos && s.size() == p + 2 && s[p + 1] >= '1' && s[p + 1] <= '4' && parse_ip(s.substr(0, p), n.ip);
    if (ok) n.ch = s[p + 1] - '1';
  } else if (a == "Home Assistant") {
    n.type = HA;
    size_t p = s.find(','); run_s[i] = trim(s.substr(0, p)); follow_s[i] = p == std::string::npos ? "" : trim(s.substr(p + 1));
    ok = ha_verb(run_s[i]) != nullptr && (follow_s[i].empty() || follow_s[i].find('.') != std::string::npos);
  } else if (a == "AC") {
    n.type = AC;
    size_t p = s.find('/'); std::string u = p == std::string::npos ? "" : s.substr(p + 1);
    ok = u.size() >= 4 && u.size() < sizeof n.unit && u[0] == 'L' && u.find('.') != std::string::npos && u.find_first_not_of("0123456789.", 1) == std::string::npos && parse_ip(s.substr(0, p), n.ip);
    if (ok) strcpy(n.unit, u.c_str());
  }
  if (!ok) { n = {}; n.type = BAD; }
  Target o = target(i);
  if (o.type == n.type && !strcmp(o.ip, n.ip) && o.ch == n.ch && !strcmp(o.unit, n.unit) && n.type != HA) return;
  taskENTER_CRITICAL();
  if (o.type == SHELLY && (n.type != SHELLY || strcmp(o.ip, n.ip))) { old_t[i] = o; old_tries[i] = 5; }
  T[i] = n; label[i][0] = 0; gen[i]++; want[i] = -1; fast_until[i] = 0; pressed_at[i] = 0; next_check[i] = millis();
  status[i] = n.type == NONE ? S_NONE : n.type == BAD ? S_BAD : S_WAIT;
  taskEXIT_CRITICAL();
}
inline void set_action(int n, const std::string &s) { action_s[n - 1] = s; edited[n - 1] = millis() | 1; }
inline void set_target(int n, const std::string &s) { target_s[n - 1] = trim(s); edited[n - 1] = millis() | 1; }
static bool ha_ready() { return esphome::api::global_api_server != nullptr && esphome::api::global_api_server->is_connected_with_state_subscription(); }
// What the wall light does: 0 dimmed, 1 on, 2 off (its relay is on).
static int light(int i) { return relay[i] ? 2 : want[i] == 1; }
static const char *const LIGHT[] = {"Dimmed", "On", "Off"};
inline esphome::optional<std::string> light_changed(int n) {
  static int8_t last[MAX] = {-1, -1, -1, -1}; int8_t v = light(n - 1);
  if (v == last[n - 1]) return {};
  last[n - 1] = v; return std::string(LIGHT[v]);
}
inline void set_relay(int n, bool on) { relay[n - 1] = on; }
inline std::string status_text(int n) {
  int i = n - 1; Target g = target(i);
  if (g.type == HA) return ha_ready() ? "OK: " + run_s[i] : STATUS[S_HA];
  if (status[i] != S_OK) return STATUS[status[i]];
  if (g.type == AC) {
    for (auto &a : ac_names) if (!strcmp(a.first, g.unit)) return std::string("OK: AC ") + a.second;
    return "OK: " + target_s[i];
  }
  char l[48]; taskENTER_CRITICAL(); memcpy(l, label[i], sizeof l); taskEXIT_CRITICAL();
  return "OK: " + (l[0] ? std::string(l) : target_s[i]);
}
inline esphome::optional<std::string> status_changed(int n) {
  static std::string last[MAX]; std::string s = status_text(n);
  if (s == last[n - 1]) return {};
  last[n - 1] = s; return s;
}

// True: the caller has to run the Home Assistant action.
inline bool press(int n) {
  int8_t i = n - 1, t = target(i).type;
  if (t == HA) { if (!ha_ready()) { errors[i]++; return false; } pressed_at[i] = millis() | 1; return true; }
  if (t == SHELLY || t == AC) { pressed_at[i] = millis() | 1; xQueueSend(q, &i, 0); }
  return false;
}

class Handler : public AsyncWebHandler {
 public:
  bool canHandle(AsyncWebServerRequest *r) const override { return r->url().startsWith("/b/") || r->url() == "/state"; }
  void handleRequest(AsyncWebServerRequest *r) override {
    String u = r->url();
    if (u == "/state") {
      static const char *const TYPE[] = {"none", "shelly", "ha", "ac", "invalid"};
      String s = "{\"ip\":\"" + String(reg_ip) + "\",\"uptime\":" + String((unsigned) (millis() / 1000)) + ",\"buttons\":[";
      for (int i = 0; i < count; i++) {
        Target g = target(i); String at = g.type == SHELLY ? String(g.ip) + "/" + String(g.ch + 1) : g.type == AC ? String(g.ip) + "/" + g.unit : g.type == HA ? String(ha_entity(i + 1).c_str()) : String("");
        s += String(i ? "," : "") + "{\"button\":" + String(i + 1) + ",\"type\":\"" + TYPE[g.type] + "\",\"target\":\"" + at + "\",\"status\":\"" + status_text(i + 1).c_str() + "\",\"on\":" + String(want[i]) + ",\"relay\":" + String(relay[i] ? 1 : 0) + ",\"light\":\"" + LIGHT[light(i)] + "\"" + ",\"callbacks\":" + String((unsigned) callbacks[i]) + ",\"press_to_light_ms\":" + String((unsigned) round_trip[i]) + ",\"errors\":" + String((unsigned) errors[i]) + "}";
      }
      r->send(200, "application/json", s + "]}"); return;
    }
    int i = u.length() == 6 ? u[3] - '1' : -1, v = u.length() == 6 ? u[5] - '0' : -1;
    if (i < 0 || i >= count || v < 0 || v > 1 || target(i).type != SHELLY) { r->send(400, "text/plain", "bad"); return; }
    callbacks[i]++; report(i, v); r->send(200, "text/plain", "ok");
  }
};

// The light pins, button 1 (top) first.
inline void setup(std::initializer_list<int> leds) {
  for (int p : leds) if (count < MAX) led[count++] = p;
  pinMode(ENABLE_PIN, INPUT_PULLUP);
  for (int i = 0; i < count; i++) { pinMode(led[i], INPUT_PULLUP); apply(i); edited[i] = 0; }
  for (int i = 0; i < count; i++) {
    if (target(i).type != HA || follow_s[i].empty()) continue;
    subscribed[i] = follow_s[i];
    esphome::api::global_api_server->subscribe_home_assistant_state(follow_s[i], {}, std::function<void(esphome::StringRef)>([i](esphome::StringRef s) {
      if (target(i).type == HA && follow_s[i] == subscribed[i]) { callbacks[i]++; report(i, s == "on"); }
    }));
  }
  q = xQueueCreate(8, sizeof(int8_t));
  auto *w = esphome::web_server_base::global_web_server_base; w->init(); w->add_handler(new Handler());
  xTaskCreate(worker, "p2p", 6144 / sizeof(StackType_t), nullptr, 3, nullptr);
}

// Light and relay share a pin and work opposite to each other: low = light on, relay off. High = light off, but the relay clicks,
// so a light that is off gets the weak pull-up instead: silent, but only dimmed. Driving the enable pin high when all are off was tried and removed: the lights stayed off afterwards.
inline void loop() {
  static int8_t shown[MAX] = {-1, -1, -1, -1};
  for (int i = 0; i < count; i++) {
    if (!edited[i] || millis() - edited[i] < 400) continue;                    // type and target often change together
    edited[i] = 0; apply(i);
    // Home Assistant asks what to follow only when it connects, so a new entity needs a restart (settings are saved first).
    if (target(i).type == HA && !follow_s[i].empty() && follow_s[i] != subscribed[i]) reboot_at = millis() + 3000;
  }
  if (reboot_at && (int32_t) (millis() - reboot_at) >= 0) { reboot_at = 0; esphome::App.safe_reboot(); }
  for (int i = 0; i < count; i++) {
    int8_t v = light(i); if (v == shown[i]) continue; shown[i] = v;   // while the relay is on, the light is off
    if (v) { pinMode(led[i], OUTPUT); digitalWrite(led[i], v == 2 ? HIGH : LOW); } else pinMode(led[i], INPUT_PULLUP);
  }
}
}  // namespace p2p
