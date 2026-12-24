// Wall switch without a hub. Button 1 is the top one. Each button has an action and a target, set from Home Assistant (p2p_button.yaml):
//   Shelly          192.168.1.101/4    output 1-4. The switch calls the Shelly; the Shelly calls back (/b/<button>/<0|1>) and only that changes the light.
//   Home Assistant  input_button.x, binary_sensor.y   runs the first (automation, script, scene, button, input_button, input_boolean, switch or light) over the
//                                       ESPHome connection; the light follows the second (optional).
//   AC              192.168.1.110/L1.001   CoolMaster address / unit, over its TCP port 10102. The switch asks it only at startup and after a press; it can't call back,
//                                       so for changes made elsewhere add its Home Assistant entity: 192.168.1.110/L1.001, climate.x
// A double click and a long press each have their own action and target; the light only follows the single click.
// Only a button that has a double click waits (350 ms) for a second one, and only one that has a long press (600 ms) runs its click on release.
// Cleanup: whenever a switch adds, changes or removes its callbacks on a Shelly, it also checks everyone else's there. It asks each switch
// (GET /uses) and removes a callback only if the unit it points to answers that it doesn't use it. No answer, or anything else there: not ours to touch.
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
static const int MAX = 4, SLOTS = 3 * MAX,               // slot = button - 1; + MAX for its double click, + 2 * MAX for its long press
                  ENABLE_PIN = 11;               // lights work only while the enable pin is released (pull-up)
struct Target { int8_t type; char ip[16]; int ch; char unit[12]; };

static int count = 0, led[MAX];
static Target T[SLOTS] = {};
static char reg_ip[16] = "";
struct Sweep { char ip[16]; uint8_t pass, fails; bool again; uint32_t next; };   // a Shelly whose callbacks need a check; ip "" = free
static Sweep sweeps[6] = {};
static volatile uint32_t cleaned = 0;                    // callbacks removed since startup
static volatile uint16_t gen[SLOTS];                      // counts edits: results for an older target are dropped
static volatile int8_t want[MAX] = {-1, -1, -1, -1}, status[SLOTS];   // want: last reported value, -1 = unknown
static volatile uint32_t pressed_at[MAX], round_trip[MAX], trips[MAX], callbacks[MAX], errors[MAX], next_check[MAX];
static volatile uint8_t settle[MAX];                     // AC looks still to come after a press: 2 = the first, 1 = one more because it differed
static QueueHandle_t q;
// Main loop only:
static std::string action_s[SLOTS], target_s[SLOTS], run_s[SLOTS], follow_s[SLOTS], subscribed[MAX];
static char label[MAX][48];                              // the Shelly output's own name (written by the worker)
static std::vector<std::pair<const char *, const char *>> ac_names;   // unit -> name, only for the status text
static uint32_t edited[SLOTS], reboot_at = 0;
static bool relay[MAX] = {};                             // switched only from Home Assistant; off at startup

static Target target(int i) { Target t; taskENTER_CRITICAL(); t = T[i]; taskEXIT_CRITICAL(); return t; }  // the macros open a scope
static void report(int i, bool on) {
  want[i] = on;
  if (!pressed_at[i]) return;
  uint32_t ms = millis() - pressed_at[i]; pressed_at[i] = 0;
  if (ms < 10000) { round_trip[i] = ms; trips[i]++; }      // longer: that answer was lost, this is another change
}

// One HTTP request. Returns the body ("" on failure or if it is incomplete).
static String http(const char *ip, const String &r, int tries) {
  WiFiClient c; c.setTimeout(2000);
  bool up = false;                                                  // retry only the connection: nothing was sent yet, so a toggle can't run twice
  for (int k = 0; k < tries && !up; k++) { if (k) vTaskDelay(pdMS_TO_TICKS(150)); up = c.connect(ip, 80, 1000); }
  if (!up) return "";
  c.write((const uint8_t *) r.c_str(), r.length());
  String out; uint32_t t = millis(); int len = -1, body = -1;
  while (millis() - t < 2500 && out.length() < 12000) {
    int n = c.available();
    if (n > 0) { uint8_t buf[257]; int k = c.read(buf, n > 256 ? 256 : n); if (k > 0) { buf[k] = 0; out += (const char *) buf; } }
    else if (!c.connected()) break;
    else vTaskDelay(pdMS_TO_TICKS(4));
    if (body < 0 && (body = out.indexOf("\r\n\r\n")) >= 0) { int p = out.indexOf("Content-Length:"); if (p >= 0) len = out.substring(p + 15).toInt(); }
    if (body >= 0 && len >= 0 && (int) out.length() >= body + 4 + len) break;
  }
  c.stop();
  int ok = out.indexOf(" 200 ");
  if (ok < 0 || ok > 12 || body < 0 || (len >= 0 && (int) out.length() < body + 4 + len)) return "";
  return out.substring(body + 4);
}
// POST /rpc. A press tries to connect 3 times, a background check once: it must not hold up the next press.
static String rpc(const char *ip, const String &method, const String &params, int tries = 1) {
  String b = "{\"id\":1,\"method\":\"" + method + "\",\"params\":" + params + "}";
  String out = http(ip, "POST /rpc HTTP/1.1\r\nHost: " + String(ip) + "\r\nConnection: close\r\nContent-Type: application/json\r\nContent-Length: " + String((unsigned) b.length()) + "\r\n\r\n" + b, tries);
  return out.indexOf("\"error\"") >= 0 ? String("") : out;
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

// Check this Shelly's callbacks soon. Called from the main loop, the web server and the worker.
static void queue_sweep(const char *ip) {
  taskENTER_CRITICAL();
  Sweep *f = nullptr;
  for (auto &w : sweeps) { if (!strcmp(w.ip, ip)) { f = &w; break; } if (!w.ip[0] && !f) f = &w; }
  if (f && !strcmp(f->ip, ip)) { f->again = true; f->next = millis() + 1000; }                   // already queued: start over
  else if (f) { *f = {}; strcpy(f->ip, ip); f->next = millis() + 1000; }
  taskEXIT_CRITICAL();
}

struct Hook { int id, cid, n, on; char ip[16]; String name, url; };
// Reads the next switch callback (http://<ip>/b/<n>/<0|1>, named <switch>-<n>-on/off) from a Webhook.List. Anything else on the Shelly is skipped, so it is never touched.
static bool next_hook(const String &list, int &pos, Hook &h) {
  while (pos >= 0) {
    int a = list.indexOf("{\"id\":", pos); if (a < 0) return false;
    int e = list.indexOf("{\"id\":", a + 6); pos = e;
    String s = e < 0 ? list.substring(a) : list.substring(a, e);
    int c = s.indexOf("\"cid\":"), m = s.indexOf("\"name\":\""), u = s.indexOf("\"urls\":[\""); if (c < 0 || m < 0 || u < 0) continue;
    h.id = s.substring(6).toInt(); h.cid = s.substring(c + 6).toInt();
    h.name = s.substring(m + 8, s.indexOf("\"", m + 8));
    int z = s.indexOf("\"", u + 9); if (z < 0 || s[z + 1] != ']') continue;                       // exactly one address
    h.url = s.substring(u + 9, z);
    unsigned w[4]; char x;
    if (sscanf(h.url.c_str(), "http://%u.%u.%u.%u/b/%d/%d%c", &w[0], &w[1], &w[2], &w[3], &h.n, &h.on, &x) != 6) continue;
    if (w[0] > 255 || w[1] > 255 || w[2] > 255 || w[3] > 255 || h.n < 1 || h.n > 9 || h.on < 0 || h.on > 1) continue;
    if (!h.name.endsWith("-" + String(h.n) + (h.on ? "-on" : "-off"))) continue;
    snprintf(h.ip, sizeof h.ip, "%u.%u.%u.%u", w[0], w[1], w[2], w[3]);
    return true;
  }
  return false;
}

static bool ensure_hooks(int i, const Target &g) {
  String list = rpc(g.ip, "Webhook.List", "{}");
  if (list.indexOf("\"hooks\"") < 0) return false;
  bool ok = true, wrote = false;
  for (int on = 0; ok && on < 2; on++) {
    String name = hook_name(i, on), url = "http://" + String(reg_ip) + "/b/" + String(i + 1) + "/" + String(on);
    String body = "\"cid\":" + String(g.ch) + ",\"enable\":true,\"event\":\"" + (on ? "switch.on" : "switch.off") + "\",\"name\":\"" + name + "\",\"urls\":[\"" + url + "\"]}";
    Hook h; int pos = 0; bool found = false;
    while (!found && next_hook(list, pos, h)) found = h.name == name;
    if (found && h.url == url && h.cid == g.ch) continue;                                          // already right: no write
    wrote = true;
    ok = (found ? rpc(g.ip, "Webhook.Update", "{\"id\":" + String(h.id) + "," + body) : rpc(g.ip, "Webhook.Create", "{" + body)) != "";
  }
  if (wrote) queue_sweep(g.ip);
  return ok;
}

// Does the switch at h.ip still use this callback? 1 yes, 0 no, -1 unknown: no answer, or not a switch like this one
static int in_use(const char *shelly, const Hook &h, String &peer, String &answer) {
  if (!strcmp(h.ip, reg_ip)) {
    if (h.n > count) return 0;
    Target g = target(h.n - 1); return g.type == SHELLY && !strcmp(g.ip, shelly) && h.name == hook_name(h.n - 1, h.on);
  }
  if (peer != h.ip) { peer = h.ip; answer = http(h.ip, "GET /uses HTTP/1.1\r\nHost: " + peer + "\r\nConnection: close\r\n\r\n", 1); }   // asked once for all its callbacks in a row
  if (!answer.startsWith("{\"switch\":\"") || answer.indexOf("\",\"uses\":[") < 0 || !answer.endsWith("]}")) return -1;
  String owner = answer.substring(11, answer.indexOf("\"", 11));
  return h.name == owner + "-" + String(h.n) + (h.on ? "-on" : "-off") && answer.indexOf("{\"button\":" + String(h.n) + ",\"shelly\":\"" + shelly + "\"") >= 0;
}
static bool remove_hook(const char *ip, const Hook &h) {
  String list = rpc(ip, "Webhook.List", "{}"); if (list.indexOf("\"hooks\"") < 0) return false;    // list again: ids are reused
  Hook x; int pos = 0;
  while (next_hook(list, pos, x)) if (x.id == h.id && x.name == h.name && x.url == h.url) {
    if (rpc(ip, "Webhook.Delete", "{\"id\":" + String(h.id) + "}") == "") return false;
    cleaned++; break;
  }
  return true;
}
static void sweep_later(Sweep &w, uint32_t ms) {
  taskENTER_CRITICAL(); if (!w.again) w.next = millis() + ms; taskEXIT_CRITICAL();             // a request made meanwhile keeps its own, earlier time
}
static void end_sweep(Sweep &w) {
  taskENTER_CRITICAL();
  if (!w.again) w.ip[0] = 0;
  taskEXIT_CRITICAL();
}
// One look at a Shelly's callbacks. Only those whose own switch says so are removed; one that doesn't answer (restarting?) is asked twice more, then left alone.
static void sweep(Sweep &w) {
  char ip[16]; strcpy(ip, w.ip);
  if (w.again) { w.again = false; w.pass = w.fails = 0; }
  String list = rpc(ip, "Webhook.List", "{}"); bool ok = list.indexOf("\"hooks\"") >= 0;
  bool unknown = false; String peer, answer; Hook h; int pos = 0;
  while (ok && next_hook(list, pos, h)) {
    if (uxQueueMessagesWaiting(q)) { sweep_later(w, 1000); return; }                           // a press goes first; start this look again
    int use = in_use(ip, h, peer, answer);
    if (use < 0) unknown = true;
    if (use == 0) ok = remove_hook(ip, h);
  }
  // Gone Shelly: stop after 5 tries. If it comes back, its first call to us starts this again (Handler).
  if (!ok) { if (++w.fails >= 5) end_sweep(w); else sweep_later(w, 5000); return; }
  if (!unknown || w.pass >= 2) { end_sweep(w); return; }
  w.pass++; w.fails = 0; sweep_later(w, 20000);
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
  settle[i] = settle[i] == 2 && s != want[i] ? 1 : 0;
  want[i] = s;
}

static void do_press(int slot) {
  Target g = target(slot); bool ok = false, extra = slot >= MAX; int i = slot % MAX;
  if (g.type == SHELLY) ok = rpc(g.ip, "Switch.Toggle", "{\"id\":" + String(g.ch) + "}", 3) != "";
  if (g.type == AC) {
    int s = ac_state(g);
    if (s >= 0) ok = cool(g.ip, String(s ? "off " : "on ") + g.unit).indexOf("OK") >= 0;
    if (extra) { if (!ok) errors[i]++; return; }
    if (!ok) next_check[i] = millis();                                         // shows why in the status
    else { report(i, !s); settle[i] = 2; next_check[i] = millis() + 3000; }     // assume it worked, look after 3 s
  }
  if (!ok) { errors[i]++; if (!extra) pressed_at[i] = 0; }
}

// Presses first; otherwise one button's check at a time: AC only at startup and 3 s after a press, Shelly once a minute (its callbacks have no retries).
static void worker(void *) {
  static uint8_t fails[MAX] = {}; static uint16_t seen[MAX] = {};
  for (;;) {
    int8_t b;
    if (xQueueReceive(q, &b, pdMS_TO_TICKS(100)) == pdTRUE) { do_press(b); continue; }
    if (WiFi.status() != WL_CONNECTED) continue;
    IPAddress a = WiFi.localIP(); if (a[0] == 0) continue;
    char me[16]; snprintf(me, sizeof me, "%u.%u.%u.%u", a[0], a[1], a[2], a[3]);
    if (strcmp(me, reg_ip)) { strcpy(reg_ip, me); for (int i = 0; i < count; i++) next_check[i] = millis(); }
    bool busy = false;
    for (int i = 0; i < count; i++) {
      if ((int32_t) (millis() - next_check[i]) < 0) continue;
      uint16_t v = gen[i]; Target g = target(i); uint32_t wait = 60000;
      if (seen[i] != v) { seen[i] = v; fails[i] = 0; }                         // edited: forget the old target's failures
      next_check[i] = millis() + wait;                                         // an edit meanwhile overrides it
      if (g.type == SHELLY) {
        bool ok = ensure_hooks(i, g) && shelly_state(i, g, v);
        if (ok) read_label(i, g, v);
        if (gen[i] == v) status[i] = ok ? S_OK : S_SHELLY;
        fails[i] = ok ? 0 : fails[i] < 4 ? fails[i] + 1 : 4;
        if (!ok) wait = fails[i] < 4 ? 2500u << fails[i] : 60000;              // 5, 10, 20 s, then once a minute
      } else if (g.type == AC) {
        ac_check(i, g, v);
        if (gen[i] == v && status[i] != S_OK) { fails[i] = fails[i] < 4 ? fails[i] + 1 : 4; wait = fails[i] < 4 ? 2500u << fails[i] : 60000; }
        else { fails[i] = 0; wait = settle[i] ? 7000 : 0x40000000; }                // then not again (12 days)
      }
      if (gen[i] == v) next_check[i] = millis() + wait;
      busy = true; break;
    }
    for (auto &w : sweeps) if (!busy && w.ip[0] && (int32_t) (millis() - w.next) >= 0) { sweep(w); break; }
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
    size_t k = s.find(','), p = s.find('/'); follow_s[i] = k == std::string::npos ? "" : trim(s.substr(k + 1));
    std::string u = p == std::string::npos || p > k ? "" : trim(s.substr(p + 1, k == std::string::npos ? k : k - p - 1));
    ok = u.size() >= 4 && u.size() < sizeof n.unit && u[0] == 'L' && u.find('.') != std::string::npos && u.find_first_not_of("0123456789.", 1) == std::string::npos && parse_ip(s.substr(0, p), n.ip) && (follow_s[i].empty() || follow_s[i].compare(0, 8, "climate.") == 0);
    if (ok) strcpy(n.unit, u.c_str());
  }
  if (!ok) { n = {}; n.type = BAD; }
  Target o = target(i);
  if (o.type == n.type && !strcmp(o.ip, n.ip) && o.ch == n.ch && !strcmp(o.unit, n.unit) && n.type != HA) return;
  taskENTER_CRITICAL();
  T[i] = n; gen[i]++;
  if (i < MAX) { label[i][0] = 0; want[i] = -1; settle[i] = 0; pressed_at[i] = 0; next_check[i] = millis(); }
  status[i] = n.type == NONE ? S_NONE : n.type == BAD ? S_BAD : S_WAIT;
  taskEXIT_CRITICAL();
  if (i < MAX && o.type == SHELLY && (n.type != SHELLY || strcmp(o.ip, n.ip))) queue_sweep(o.ip);   // the previous Shelly still has our callbacks
}
inline void set_action(int n, const std::string &s) { action_s[n - 1] = s; edited[n - 1] = millis() | 1; }
inline void set_target(int n, const std::string &s) { target_s[n - 1] = trim(s); edited[n - 1] = millis() | 1; }
static bool used(int slot) { int8_t t = target(slot).type; return t != NONE && t != BAD; }

// ---- gesture ----
static uint8_t taps[MAX];
inline void tap(int n) { taps[n - 1]++; }                // a click from Home Assistant
// Called every 10 ms with the button's state. Returns the slot to run, -1 = nothing.
inline int gesture(int n, bool down) {
  static struct { bool down, done; uint32_t since, first; } st[MAX] = {};      // first: when a click started waiting for a second one
  int i = n - 1; auto &g = st[i]; uint32_t now = millis(); bool click = false;
  if (down && !g.down) { g.since = now; g.done = !used(i + 2 * MAX); click = g.done; }
  else if (!down && g.down) click = !g.done;
  g.down = down;
  if (down && !g.done && now - g.since >= 600) { g.done = true; return i + 2 * MAX; }
  if (!click && taps[i]) { taps[i]--; click = true; }
  if (click) {
    if (g.first) { g.first = 0; return i + MAX; }
    if (!used(i + MAX)) return i;
    g.first = now | 1;
  }
  if (g.first && (!down || g.done) && (int32_t) (now - g.first) >= 350) { g.first = 0; return i; }
  return -1;
}
// ---- gesture end ----
static bool ha_ready() { return esphome::api::global_api_server != nullptr && esphome::api::global_api_server->is_connected_with_state_subscription(); }
// What the wall light does: 0 dimmed, 1 on, 2 off (its relay is on).
static int light(int i) { return relay[i] ? 2 : want[i] == 1; }
static const char *const LIGHT[] = {"Dimmed", "On", "Off"};
inline esphome::optional<std::string> light_changed(int n) {
  static int8_t last[MAX] = {-1, -1, -1, -1}; int8_t v = light(n - 1);
  if (v == last[n - 1]) return {};
  last[n - 1] = v; return std::string(LIGHT[v]);
}
// Press to answer in ms, once per press.
inline esphome::optional<float> round_trip_changed(int n) {
  static uint32_t last[MAX] = {}; uint32_t v = trips[n - 1];
  if (v == last[n - 1]) return {};
  last[n - 1] = v; return (float) round_trip[n - 1];
}
inline void set_relay(int n, bool on) { relay[n - 1] = on; }
inline std::string status_text(int n) {
  int i = n - 1; Target g = target(i);
  if (status[i + MAX] == S_BAD) return "Check double target";
  if (status[i + 2 * MAX] == S_BAD) return "Check long target";
  if (g.type == HA) return ha_ready() ? "OK: " + run_s[i] : STATUS[S_HA];
  if (status[i] != S_OK) return STATUS[status[i]];
  if (g.type == AC) {
    for (auto &a : ac_names) if (!strcmp(a.first, g.unit)) return std::string("OK: AC ") + a.second;
    return std::string("OK: AC ") + g.unit;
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
  if (t == HA && !ha_ready()) { errors[i % MAX]++; return false; }
  if (i < MAX && t > NONE && t < BAD) pressed_at[i] = millis() | 1;
  if (t == HA) return true;
  if (t == SHELLY || t == AC) { xQueueSend(q, &i, 0); }
  return false;
}

class Handler : public AsyncWebHandler {
 public:
  bool canHandle(AsyncWebServerRequest *r) const override { return r->url().startsWith("/b/") || r->url() == "/state" || r->url() == "/uses"; }
  void handleRequest(AsyncWebServerRequest *r) override {
    String u = r->url();
    if (u == "/state") {
      static const char *const TYPE[] = {"none", "shelly", "ha", "ac", "invalid"};
      String s = "{\"ip\":\"" + String(reg_ip) + "\",\"uptime\":" + String((unsigned) (millis() / 1000)) + ",\"cleaned\":" + String((unsigned) cleaned) + ",\"buttons\":[";
      for (int i = 0; i < count; i++) {
        Target g = target(i); String at = g.type == SHELLY ? String(g.ip) + "/" + String(g.ch + 1) : g.type == AC ? String(g.ip) + "/" + g.unit : g.type == HA ? String(ha_entity(i + 1).c_str()) : String("");
        s += String(i ? "," : "") + "{\"button\":" + String(i + 1) + ",\"type\":\"" + TYPE[g.type] + "\",\"target\":\"" + at + "\",\"status\":\"" + status_text(i + 1).c_str() + "\",\"on\":" + String(want[i]) + ",\"relay\":" + String(relay[i] ? 1 : 0) + ",\"light\":\"" + LIGHT[light(i)] + "\"" + ",\"callbacks\":" + String((unsigned) callbacks[i]) + ",\"press_to_light_ms\":" + String((unsigned) round_trip[i]) + ",\"errors\":" + String((unsigned) errors[i]) + "}";
      }
      r->send(200, "application/json", s + "]}"); return;
    }
    if (u == "/uses") {                                                        // for other switches: which Shelly each button uses
      String s = "{\"switch\":\"" + String(esphome::App.get_name().c_str()) + "\",\"uses\":["; bool any = false;
      for (int i = 0; i < count; i++) {
        Target g = target(i); if (g.type != SHELLY) continue;
        s += String(any ? "," : "") + "{\"button\":" + String(i + 1) + ",\"shelly\":\"" + g.ip + "\",\"output\":" + String(g.ch + 1) + "}"; any = true;
      }
      r->send(200, "application/json", s + "]}"); return;
    }
    int i = u.length() == 6 ? u[3] - '1' : -1, v = u.length() == 6 ? u[5] - '0' : -1;
    if (i < 0 || i >= count || v < 0 || v > 1) { r->send(400, "text/plain", "bad"); return; }
    Target g = target(i); IPAddress a = r->client()->remoteIP(); char from[16]; snprintf(from, sizeof from, "%u.%u.%u.%u", a[0], a[1], a[2], a[3]);
    if (g.type != SHELLY || strcmp(g.ip, from)) { queue_sweep(from); r->send(409, "text/plain", "not used"); return; }   // a leftover callback: ignore it and clean up there
    callbacks[i]++; report(i, v); r->send(200, "text/plain", "ok");
  }
};

static bool follows(int i) { int8_t t = target(i).type; return (t == HA || t == AC) && !follow_s[i].empty(); }

// The light pins, button 1 (top) first.
inline void setup(std::initializer_list<int> leds) {
  for (int p : leds) if (count < MAX) led[count++] = p;
  pinMode(ENABLE_PIN, INPUT_PULLUP);
  for (int i = 0; i < count; i++) { pinMode(led[i], INPUT_PULLUP); for (int k = i; k < SLOTS; k += MAX) { apply(k); edited[k] = 0; } }
  for (int i = 0; i < count; i++) {
    if (!follows(i)) continue;
    subscribed[i] = follow_s[i];
    esphome::api::global_api_server->subscribe_home_assistant_state(follow_s[i], {}, std::function<void(esphome::StringRef)>([i](esphome::StringRef s) {
      if (!follows(i) || follow_s[i] != subscribed[i] || s == "" || s == "unavailable" || s == "unknown") return;
      bool on = target(i).type == AC ? s != "off" : s == "on";                 // a climate's state is its mode
      if (target(i).type == AC && (on == want[i] || settle[i])) return;         // already shown, or a press is being checked
      callbacks[i]++; report(i, on);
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
  for (int i = 0; i < SLOTS; i++) {
    if (!edited[i] || millis() - edited[i] < 400) continue;                    // type and target often change together
    edited[i] = 0; apply(i);
    // Home Assistant asks what to follow only when it connects, so a new entity needs a restart (settings are saved first).
    if (i < MAX && follows(i) && follow_s[i] != subscribed[i]) reboot_at = millis() + 3000;
  }
  if (reboot_at && (int32_t) (millis() - reboot_at) >= 0) { reboot_at = 0; esphome::App.safe_reboot(); }
  for (int i = 0; i < count; i++) {
    int8_t v = light(i); if (v == shown[i]) continue; shown[i] = v;   // while the relay is on, the light is off
    if (v) { pinMode(led[i], OUTPUT); digitalWrite(led[i], v == 2 ? HIGH : LOW); } else pinMode(led[i], INPUT_PULLUP);
  }
}
}  // namespace p2p
