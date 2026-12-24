// ESP32 AiDot light controller
// ---------------------------------------------------------------------------
// A stripped-down, standalone port of Home Assistant's `aidot` integration
// (homeassistant/components/aidot + python-aidot 0.3.59): on/off + brightness only.
//
// First boot: join the open Wi-Fi "ESP32"; a setup page pops up (or go to http://192.168.4.1/).
// Enter your Wi-Fi + AiDot app login. After that, open http://<ESP32's IP>/ (port 80)
// in a browser on your home Wi-Fi — the setup page and serial monitor show the IP.
//
// The AiDot cloud is only used to fetch each bulb's key; control is local (LAN).
// ---------------------------------------------------------------------------

#include <Arduino.h>
#include <ArduinoJson.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>
#include <esp_sleep.h>
#include <esp_system.h>
#include <esp_task_wdt.h>

#include "aidot_bulb.h"
#include "antenna.h"  // built-in / external antenna (XIAO ESP32C6 only)
#include "ota.h"
#include "aidot_cloud.h"
#include "cloud.h"  // remote access from anywhere (optional)
#include "countries.h"
#include "home.h"  // boxes on the same Wi-Fi find each other
#include "knob.h"
#include "remote.h"  // Zigbee scene remote (ESP32-C6 build only)
#include "web_pages.h"

static const char* AP_SSID = "ESP32";  // open network, no password, only while setting up

struct Settings {
  String wifiSsid, wifiPass, email, password, country;
};

static Settings g_cfg;
static Preferences g_prefs;
static WebServer g_server(80);
static DNSServer g_dns;

static bool g_portal = false;
static uint32_t g_portalIdleRebootAt = 0;  // retry saved Wi-Fi if nobody uses the portal
static uint32_t g_rebootAt = 0;
static String g_status;      // banner shown on the control page
static String g_wifiChoices; // <option>s from the last Wi-Fi scan

// Portal "join Wi-Fi" progress: 0 idle, 1 trying, 2 connected, 3 failed
static int g_joinState = 0;
static uint32_t g_joinStartMs = 0;

// Fail-safes
static const uint32_t WDT_TIMEOUT_MS = 90000;       // loop frozen this long -> reboot
static const uint32_t WIFI_LOST_REBOOT_MS = 120000; // Wi-Fi gone this long -> reboot (then setup network)
static const uint32_t MIN_FREE_HEAP = 16000;        // memory nearly gone -> reboot
static const uint32_t CRASH_LOOP_LIMIT = 3;         // this many crashes in a row -> safe mode
static uint32_t g_wifiDownSince = 0, g_wifiRetryAt = 0;
static uint32_t g_cloudRetryAt = 0, g_cloudRetryGap = 300000;
static bool g_safeMode = false;
// Survives a crash/watchdog reset (but not power-off), so we can spot a boot loop.
RTC_NOINIT_ATTR static uint32_t g_crashMagic, g_crashCount;

static void addKnobBulbPicker(String& h);  // below, with the knob page
static void addDisabledPicker(String& h);
static void readKnobBulbPicker();
static void saveDisabledBulbs(const String& ids);
static String readBulbChecks(const String& name);

// ------------------------------------------------------------------ storage

// Lights disabled in Settings. They're kept out of g_bulbs, so nothing on this box (knob, remote,
// pages, "all") can reach them; Settings still lists them so they can be enabled again.
static BulbConfig g_offBulbs[MAX_BULBS];
static int g_offCount = 0;
static String g_offIds;  // comma-separated bulb ids

static void addBulb(const BulbConfig& c) {
  if (bulbListHas(g_offIds, c.id)) {
    if (g_offCount < MAX_BULBS) g_offBulbs[g_offCount++] = c;
  } else if (g_bulbCount < MAX_BULBS) {
    bulbInit(g_bulbs[g_bulbCount++], c);
  }
}

// Fill the bulb list from flash.
static void loadSavedBulbs() {
  g_prefs.begin("aidot", true);
  g_offIds = g_prefs.getString("off", "");
  const String bulbs = g_prefs.getString("bulbs", "");
  g_prefs.end();
  g_bulbCount = g_offCount = 0;
  g_bulbListGen++;
  JsonDocument d;
  if (!bulbs.length() || deserializeJson(d, bulbs)) return;
  for (JsonObjectConst o : d.as<JsonArrayConst>()) {
    BulbConfig c;
    c.id = o["i"] | "";
    c.name = o["n"] | "";
    c.modelId = o["m"] | "";
    c.aesKey = o["k"] | "";
    c.password = o["p"] | "";
    c.ip = o["ip"] | "";
    c.simpleVersion = o["s"] | false;
    addBulb(c);
  }
}

static void loadSettings() {
  g_prefs.begin("aidot", true);
  g_cfg.wifiSsid = g_prefs.getString("ssid", "");
  g_cfg.wifiPass = g_prefs.getString("wpass", "");
  g_cfg.email = g_prefs.getString("email", "");
  g_cfg.password = g_prefs.getString("apass", "");
  g_cfg.country = g_prefs.getString("cc", "US");
  homeInit(g_prefs.getString("name", homeDefaultName()));
  g_userId = g_prefs.getString("uid", "");
  g_prefs.end();
  loadSavedBulbs();
}

static void saveSettings() {
  g_prefs.begin("aidot", false);
  g_prefs.putString("ssid", g_cfg.wifiSsid);
  g_prefs.putString("wpass", g_cfg.wifiPass);
  g_prefs.putString("email", g_cfg.email);
  g_prefs.putString("apass", g_cfg.password);
  g_prefs.putString("cc", g_cfg.country);
  g_prefs.putString("name", g_boxName);
  g_prefs.end();
}

static void saveBulbs(const std::vector<BulbConfig>& bulbs) {  // all of them, disabled ones too
  JsonDocument d;
  JsonArray a = d.to<JsonArray>();
  for (const BulbConfig& c : bulbs) {
    JsonObject o = a.add<JsonObject>();
    o["i"] = c.id;
    o["n"] = c.name;
    o["m"] = c.modelId;
    o["k"] = c.aesKey;
    o["p"] = c.password;
    o["ip"] = c.ip;
    o["s"] = c.simpleVersion;
  }
  String s;
  serializeJson(d, s);
  g_prefs.begin("aidot", false);
  g_prefs.putString("uid", g_userId);
  g_prefs.putString("bulbs", s);
  g_prefs.end();
}

static void forgetBulbs() {
  bulbsDisconnectAll();
  g_bulbCount = g_offCount = 0;
  g_prefs.begin("aidot", false);
  g_prefs.remove("bulbs");
  g_prefs.remove("uid");
  g_prefs.end();
}

// ------------------------------------------------------------------ cloud sync

static bool syncFromCloud() {
  if (!g_cfg.email.length() || !g_cfg.password.length()) {
    g_status = "No AiDot account set up yet — open Settings.";
    return false;
  }
  CloudResult r = cloudFetchBulbs(g_cfg.country, g_cfg.email, g_cfg.password);
  if (!r.ok) {
    g_status = r.error;
    Serial.println("[cloud] " + r.error);
    return false;
  }
  bulbsDisconnectAll();
  g_userId = r.userId;
  g_bulbCount = g_offCount = 0;
  g_bulbListGen++;
  for (const BulbConfig& c : r.bulbs) addBulb(c);
  saveBulbs(r.bulbs);
  g_status = g_bulbCount + g_offCount ? "" : "Signed in, but this AiDot account has no lights.";
  Serial.printf("[cloud] %d light(s) saved\n", g_bulbCount + g_offCount);
  discoveryRestart();
  return true;
}

// ------------------------------------------------------------------ web pages

static void sendSetupPage() {
  String h = pageHead("AiDot Setup");
  h.reserve(9000);
  h += F("<h1>Settings</h1>");
  if (!g_portal) {
    if (g_server.hasArg("saved")) h += F("<div class=\"card\">Saved ✓</div>");
    h += F("<form method=\"post\" action=\"/setup/lights\">");
    addKnobBulbPicker(h);
    addDisabledPicker(h);
    h += F("<button type=\"submit\" style=\"width:100%;margin:-4px 0 12px\">Save lights</button></form>"
           "<script>g()</script>");
  }
  h += F("<form method=\"post\" action=\"/save\">");
  h += F("<label>Box name</label><input type=\"text\" name=\"name\" maxlength=\"20\" "
         "placeholder=\"e.g. Kim, Chris or Emily\" value=\"");
  h += htmlEscape(g_boxName);
  h += F("\"><p class=\"hint\">Its address becomes http://");
  h += g_hostname;
  h += F(".local (from the name). All boxes on the same Wi-Fi share one lights page.</p>");
  h += F("<label>Wi-Fi network</label><input type=\"text\" name=\"ssid\" list=\"nets\" required value=\"");
  h += htmlEscape(g_cfg.wifiSsid);
  h += F("\"><datalist id=\"nets\">");
  h += g_wifiChoices;
  h += F("</datalist><label>Wi-Fi password</label><input type=\"password\" name=\"wpass\" placeholder=\"");
  h += g_cfg.wifiPass.length() ? F("(unchanged)") : F("");
  h += F("\"><p class=\"hint\">2.4 GHz networks only — the ESP32 can't see 5 GHz.</p>");
#if HAS_ANTENNA_SWITCH
  antennaAddPicker(h);
#endif

  h += F("<p class=\"hint\" style=\"margin-top:18px\">Boxes signed in to the <b>same AiDot account</b> "
         "share their lights (e.g. Kim &amp; Chris). A box on a different account (e.g. Emily) gets its "
         "own section on the lights page.</p><label>AiDot app email</label><input type=\"email\" name=\"email\" required value=\"");
  h += htmlEscape(g_cfg.email);
  h += F("\"><label>AiDot app password</label><input type=\"password\" name=\"apass\" placeholder=\"");
  h += g_cfg.password.length() ? F("(unchanged)") : F("");
  h += F("\"><label>Country (same as in the AiDot app)</label><select name=\"cc\">");
  for (int i = 0; i < COUNTRY_COUNT; i++) {
    h += F("<option value=\"");
    h += COUNTRIES[i].code;
    h += g_cfg.country.equalsIgnoreCase(COUNTRIES[i].code) ? F("\" selected>") : F("\">");
    h += COUNTRIES[i].name;
    h += F("</option>");
  }
  h += F("</select><button class=\"primary\" type=\"submit\">Save &amp; connect</button></form>");
  if (!g_portal) {
    h += F("<form method=\"post\" action=\"/cloud\" style=\"margin-top:12px\"><div class=\"card\">"
           "<b>Remote access (from anywhere)</b><p class=\"hint\">Status: ");
    h += htmlEscape(cloudStatusText());
    h += F("</p><label>Broker address</label><input type=\"text\" name=\"host\" "
           "placeholder=\"abc123.s1.eu.hivemq.cloud or wss://mqtt.example.com/mqtt\" value=\"");
    h += htmlEscape(g_cloudHost);
    h += F("\"><label>Username</label><input type=\"text\" name=\"user\" autocomplete=\"off\" value=\"");
    h += htmlEscape(g_cloudUser);
    h += F("\"><label>Password</label><input type=\"password\" name=\"pass\" autocomplete=\"new-password\" "
           "placeholder=\"");
    h += g_cloudPass.length() ? F("(unchanged)") : F("");
    h += F("\">");
    if (homePeerCount()) {
      h += F("<label style=\"color:inherit\"><input type=\"checkbox\" name=\"copy\" value=\"1\" checked> "
             "Use the same on the other boxes too</label>");
    }
    h += F("<button type=\"submit\" style=\"width:100%;margin-top:12px\">Save remote access</button>"
           "<p class=\"hint\">Lets the dashboard at <a href=\"" CLOUD_DASHBOARD_URL "\">" CLOUD_DASHBOARD_URL
           "</a> control the lights from anywhere. Needs a free private MQTT broker (see the README). "
           "Leave the address empty to turn it off.</p></div></form>");
  }
  h += F("<footer>");
  if (!g_portal) h += F("<a class=\"btn\" href=\"/\">&larr; Back to lights</a>"
                        "<a class=\"btn\" href=\"/update\">Firmware update</a>");
  h += F("<form method=\"post\" action=\"/reset\" onsubmit=\"return confirm('Erase all settings?')\">"
         "<button class=\"danger\" type=\"submit\">Erase everything</button></form></footer>");
  h += F("</main></body></html>");
  g_server.send(200, "text/html", h);
}

static void sendJoinPage() {
  String h = pageHead("Connecting…");
  h += F("<h1>Connecting…</h1><div class=\"card\" id=\"s\">Joining <b>");
  h += htmlEscape(g_cfg.wifiSsid);
  h += F("</b>. Keep this page open (if your phone drops off the <b>ESP32</b> Wi-Fi, rejoin it).</div>"
         "<script>async function p(){try{const j=await (await fetch('/api/join')).json();"
         "const s=document.getElementById('s');"
         "if(j.state==2){s.innerHTML='<b>Connected!</b><br>Rejoin your normal Wi-Fi, then open<br>"
         "<a href=\"http://'+j.ip+'\">http://'+j.ip+'</a><br>or <a href=\"http://'+j.host+'.local\">http://'+j.host+'.local</a>"
         "<br><br>Bookmark it. The ESP32 restarts in a few seconds.';return}"
         "if(j.state==3){s.innerHTML='<b class=danger>Could not join that Wi-Fi.</b> Check the name/password "
         "(2.4 GHz only). <a href=\"/\">Try again</a>';return}}catch(e){}setTimeout(p,1000)}p()</script>");
  h += F("</main></body></html>");
  g_server.send(200, "text/html", h);
}

static void handleSave() {
  const String ssid = g_server.arg("ssid");
  const String wpass = g_server.arg("wpass");
  const String email = g_server.arg("email");
  const String apass = g_server.arg("apass");
  const String cc = g_server.arg("cc");
  String name = g_server.arg("name");
  name.trim();
  g_boxName = name.substring(0, 20);
  g_hostname = homeHostFromName(g_boxName);

  // A blank password field means "keep the saved one" unless the account changed.
  if (wpass.length() || ssid != g_cfg.wifiSsid) g_cfg.wifiPass = wpass;
  const bool accountChanged = !email.equalsIgnoreCase(g_cfg.email) || cc != g_cfg.country;
  if (apass.length() || accountChanged) g_cfg.password = apass;
  if (accountChanged || apass.length()) forgetBulbs();  // re-download on next boot
  g_cfg.wifiSsid = ssid;
  g_cfg.email = email;
  g_cfg.country = cc.length() ? cc : String("US");
  saveSettings();
#if HAS_ANTENNA_SWITCH
  if (g_server.arg("ant").length()) antennaSetMode(g_server.arg("ant").toInt());
#endif
  Serial.println("[setup] settings saved");

  if (g_portal) {
    // Try the new Wi-Fi while keeping the setup AP up, so we can show the user the IP.
    WiFi.disconnect(false);
#if HAS_ANTENNA_SWITCH
    // Automatic compares after the restart: scanning now would drop the phone off the setup network.
    if (g_antMode != ANT_AUTO) antennaUse(g_antMode == ANT_EXTERNAL);
#endif
    WiFi.begin(g_cfg.wifiSsid.c_str(), g_cfg.wifiPass.c_str());
    g_joinState = 1;
    g_joinStartMs = millis();
    g_portalIdleRebootAt = 0;
    sendJoinPage();
  } else {
    String h = pageHead("Saved");
    h += F("<h1>Saved</h1><div class=\"card\">Restarting… this page will reload in 15 seconds.</div>"
           "<script>setTimeout(()=>location='/',15000)</script></main></body></html>");
    g_server.send(200, "text/html", h);
    g_rebootAt = millis() + 1000;
  }
}

// Send the remote-access settings to the other boxes in the home.
static String formEncode(const String& v) {
  static const char* hex = "0123456789ABCDEF";
  String o;
  for (uint8_t c : v) {
    if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
      o += (char)c;
    } else {
      o += '%';
      o += hex[c >> 4];
      o += hex[c & 15];
    }
  }
  return o;
}

static int cloudCopyToPeers() {
  int ok = 0;
  const String body = "host=" + formEncode(g_cloudHost) + "&user=" + formEncode(g_cloudUser) +
                      "&pass=" + formEncode(g_cloudPass) + "&setpass=1";
  for (const Peer& p : g_peers) {
    if (!homePeerAlive(p)) continue;
    HTTPClient http;
    http.setTimeout(4000);
    if (!http.begin("http://" + p.ip.toString() + "/cloud")) continue;
    http.addHeader("Content-Type", "application/x-www-form-urlencoded");
    const int code = http.POST(body);
    if (code == 200 || code == 303) ok++;
    http.end();
    esp_task_wdt_reset();
  }
  return ok;
}

static void handleCloudSave() {
  String host = g_server.arg("host"), user = g_server.arg("user");
  host.trim();
  user.trim();
  const String pass = g_server.arg("pass");
  // A blank password keeps the saved one, unless the server changed (or it's sent from another box).
  if (pass.length() || g_server.hasArg("setpass") || host != g_cloudHost) g_cloudPass = pass;
  g_cloudHost = host;
  g_cloudUser = user;
  cloudSaveSettings();
  cloudStart();
  if (g_server.hasArg("copy")) cloudCopyToPeers();
  g_server.sendHeader("Location", "/setup?saved=1");
  g_server.send(303, "text/plain", "");
}

// Which AiDot account this box uses, as a short fingerprint (not the email), so the shared lights
// page can put boxes on the same account together.
static String accountTag() {
  if (!g_userId.length()) return "";
  uint32_t h = 2166136261u;  // FNV-1a
  for (char c : g_userId) h = (h ^ (uint8_t)c) * 16777619u;
  char b[9];
  snprintf(b, sizeof(b), "%08x", (unsigned)h);
  return b;
}

// Let the other boxes' pages (Kim's page showing Chris's lights, and back) use this box's API.
static void allowPeerPages() {
  const String o = g_server.header("Origin");
  if (o.length() && homeOriginAllowed(o)) {
    g_server.sendHeader("Access-Control-Allow-Origin", o);
    g_server.sendHeader("Vary", "Origin");
  }
}

// May a browser request that changes something come from this page? A web page on any other site
// could otherwise quietly post forms to the box while you're on the home Wi-Fi (erase settings,
// upload firmware...). Browsers always say where such a request comes from (the Origin header).
// No Origin = not from a web page (curl, scripts), which is fine. The setup network is exempt:
// phones open it under all sorts of captive-portal addresses, and no outside site is reachable there.
static bool requestFromOwnPages() {
  if (g_portal) return true;
  const String o = g_server.header("Origin");
  if (!o.length()) return true;
  if (!o.startsWith("http://")) return false;  // includes "null" (sandboxed / file pages)
  String host = o.substring(7);
  if (host.endsWith(":80")) host.remove(host.length() - 3);
  if (host == WiFi.localIP().toString() || host.equalsIgnoreCase(g_hostname + ".local")) return true;
  // The page was opened under a name the router gives the box (e.g. http://emily.lan/ or
  // http://emily/). Only home-network names count, never an internet domain.
  String self = g_server.hostHeader();
  if (self.endsWith(":80")) self.remove(self.length() - 3);
  if (host.equalsIgnoreCase(self)) {
    String h = host;
    h.toLowerCase();
    if (h.indexOf('.') < 0 || h.endsWith(".lan") || h.endsWith(".home") || h.endsWith(".home.arpa") ||
        h.endsWith(".internal") || h.endsWith(".localdomain"))
      return true;
  }
  return homeOriginAllowed(o);  // lights.local and the other boxes' pages
}

// This box's state: the lights page, the other boxes' pages and the remote dashboard all use it.
static void buildState(JsonDocument& d) {
  d["status"] = g_status;
  d["box"] = homeDisplayName();
  d["acct"] = accountTag();
  homePeersJson(d["peers"].to<JsonArray>());
  d["knob"] = knobTargetLabel();
  d["remote"] = (bool)HAS_ZIGBEE_REMOTE;
  JsonArray off = d["off"].to<JsonArray>();  // disabled here: this box's page hides them
  for (int i = 0; i < g_offCount; i++) off.add(g_offBulbs[i].id);
  JsonArray a = d["bulbs"].to<JsonArray>();
  for (int i = 0; i < g_bulbCount; i++) {
    const Bulb& b = g_bulbs[i];
    JsonObject o = a.add<JsonObject>();
    o["id"] = b.cfg.id;
    o["name"] = b.cfg.name;
    o["online"] = b.online;
    o["on"] = b.on;
    o["bri"] = max(1, b.dim);
  }
}

static void handleState() {
  allowPeerPages();
  JsonDocument d;
  buildState(d);
  String s;
  serializeJson(d, s);
  g_server.send(200, "application/json", s);
}

// Switch bulb `which` ("all" or its index). on/bri: -1 = leave. Returns bulbs reached, or -1 if
// there is no such bulb.
static int applySet(const String& which, int on, int bri) {
  int done = 0, tried = 0;
  for (int i = 0; i < g_bulbCount; i++) {
    if (which != "all" && which != String(i)) continue;
    tried++;
    if (bulbSet(g_bulbs[i], on, bri)) done++;
  }
  return tried ? done : -1;
}

// A command from the remote dashboard (see cloud.h).
static void handleCloudCommand(JsonDocument& d) {
  if (String(d["cmd"] | "") == "update") {
    Serial.println("[cloud] update requested");
    g_otaInstallNow = true;
    return;
  }
  const String which = d["i"].is<int>() ? String(d["i"].as<int>()) : String(d["i"] | "");
  const int on = d["on"].isNull() ? -1 : (d["on"].as<int>() ? 1 : 0);
  const int bri = d["bri"].isNull() ? -1 : constrain(d["bri"].as<int>(), 1, 100);
  if (which.length() && (on >= 0 || bri >= 0)) applySet(which, on, bri);
}

// POST /api/set?i=<index|all>&on=<0|1>&bri=<1-100>
static void handleSet() {
  allowPeerPages();
  const String which = g_server.arg("i");
  const int on = g_server.hasArg("on") ? (g_server.arg("on").toInt() ? 1 : 0) : -1;
  const int bri = g_server.hasArg("bri") ? constrain(g_server.arg("bri").toInt(), 1, 100) : -1;
  if (on < 0 && bri < 0) {
    g_server.send(400, "application/json", "{\"ok\":false,\"error\":\"need on or bri\"}");
    return;
  }
  const int done = applySet(which, on, bri);
  if (done < 0) {
    g_server.send(404, "application/json", "{\"ok\":false,\"error\":\"no such bulb\"}");
  } else if (!done) {
    g_server.send(409, "application/json", "{\"ok\":false,\"error\":\"offline\"}");
  } else {
    g_server.send(200, "application/json", "{\"ok\":true}");
  }
}

// ------------------------------------------------------------------ knob settings page

static void addBulbCheck(String& h, const String& name, const BulbConfig& c, bool checked) {
  h += F("<label style=\"color:inherit\"><input type=\"checkbox\" name=\"");
  h += name;
  h += F("\" value=\"");
  h += htmlEscape(c.id);
  h += checked ? F("\" checked> ") : F("\"> ");
  h += htmlEscape(c.name);
  h += F("</label>");
}

// One checkbox per light; `picked` is a comma-separated list of bulb ids.
static void addBulbChecks(String& h, const String& name, const String& picked) {
  for (int i = 0; i < g_bulbCount; i++) {
    addBulbCheck(h, name, g_bulbs[i].cfg, bulbListHas(picked, g_bulbs[i].cfg.id));
  }
  if (!g_bulbCount) h += F("<p class=\"hint\">No lights found yet.</p>");
}

static String readBulbChecks(const String& name) {
  String ids;
  for (int i = 0; i < g_server.args(); i++) {
    if (g_server.argName(i) != name) continue;
    if (ids.length()) ids += ",";
    ids += g_server.arg(i);
  }
  return ids;
}

// Checkboxes that only show while the dropdown `select` is on its "pick lights" choice.
static void addBulbPickBox(String& h, const String& select, const String& name, const String& picked, bool show) {
  h += F("<div id=\"b_");
  h += select;
  h += show ? F("\" style=\"padding-left:24px\">") : F("\" style=\"padding-left:24px\" hidden>");
  addBulbChecks(h, name, picked);
  h += F("</div>");
}
static const char PICK_ONCHANGE[] =
    " onchange=\"document.getElementById('b_'+this.name).hidden=!this.value.endsWith('pick')\"";

static void addActionSelect(String& h, const char* name, const char* label, const String& current,
                            const String& picked) {
  h += F("<label>");
  h += label;
  h += F("</label><select name=\"");
  h += name;
  h += F("\"");
  h += PICK_ONCHANGE;
  h += F(">");
  for (int i = 0; i < KNOB_ACTION_COUNT; i++) {
    h += F("<option value=\"");
    h += KNOB_ACTIONS[i].key;
    h += current == KNOB_ACTIONS[i].key ? F("\" selected>") : F("\">");
    h += KNOB_ACTIONS[i].label;
    h += F("</option>");
  }
  h += F("</select>");
  addBulbPickBox(h, name, String(name) + "p", picked, current == "togglepick");
}

static void addRange(String& h, const char* name, const char* label, int value, int lo, int hi,
                     const char* unit) {
  h += F("<label>");
  h += label;
  h += F(": <b><span id=\"v_");
  h += name;
  h += F("\">");
  h += value;
  h += F("</span>");
  h += unit;
  h += F("</b></label><input type=\"range\" name=\"");
  h += name;
  h += F("\" min=\"");
  h += lo;
  h += F("\" max=\"");
  h += hi;
  h += F("\" value=\"");
  h += value;
  h += F("\" oninput=\"document.getElementById('v_");
  h += name;
  h += F("').textContent=this.value\">");
}

// "Lights this box controls": shown on the Knob page and in Settings (same setting).
static void addKnobBulbPicker(String& h) {
  h += F("<div class=\"card\"><b>Lights this box controls</b>"
         "<label style=\"color:inherit\"><input type=\"radio\" name=\"grp\" value=\"all\" onchange=\"g()\"");
  if (g_knob.allBulbs) h += F(" checked");
  h += F("> <b>All lights on this account</b> &mdash; new ones join automatically</label>"
         "<label style=\"color:inherit\"><input type=\"radio\" name=\"grp\" value=\"pick\" onchange=\"g()\"");
  if (!g_knob.allBulbs) h += F(" checked");
  h += F("> <b>Only these lights:</b></label><div id=\"pick\" style=\"padding-left:24px\">");
  addBulbChecks(h, "t", g_knob.targets);
  h += F("</div><p class=\"hint\">The knob turns these on, off and dims them together.");
#if HAS_ZIGBEE_REMOTE
  h += F(" Remote buttons set to “Same bulbs as the knob” use them too; other buttons are set on the "
         "<a href=\"/remote\">Remote page</a>.");
#endif
  h += F(" Only lights on this box's AiDot account are listed.</p></div>"
         "<script>function g(){const a=document.querySelector('[name=grp][value=all]')"
         ".checked;document.querySelectorAll('#pick input').forEach(c=>c.disabled=a);"
         "document.getElementById('pick').style.opacity=a?.5:1}</script>");
}

// "Disabled lights" in Settings.
static void addDisabledPicker(String& h) {
  if (!(g_bulbCount + g_offCount)) return;
  h += F("<div class=\"card\"><b>Disabled lights</b><p class=\"hint\">Tick a light to shut it out of this "
         "box completely: the knob, the remote, this box's pages and “All on / off” can't touch it. "
         "Untick it to bring it back. The AiDot app and other boxes can still control it.</p>");
  for (int i = 0; i < g_bulbCount; i++) addBulbCheck(h, "off", g_bulbs[i].cfg, false);
  for (int i = 0; i < g_offCount; i++) addBulbCheck(h, "off", g_offBulbs[i], true);
  h += F("</div>");
}

static void saveDisabledBulbs(const String& ids) {
  if (ids == g_offIds) return;
#if HAS_ZIGBEE_REMOTE
  remotePinTargets();  // "bulb 2" must stay the same light when the list gets shorter
#endif
  g_prefs.begin("aidot", false);
  g_prefs.putString("off", ids);
  g_prefs.end();
  bulbsDisconnectAll();
  g_knobRestoreCount = 0;  // these point into the old list
  loadSavedBulbs();
  discoveryRestart();
  Serial.printf("[setup] %d light(s) in use, %d disabled\n", g_bulbCount, g_offCount);
}

// Read the picker's form fields into g_knob (caller saves).
static void readKnobBulbPicker() {
  g_knob.allBulbs = g_server.arg("grp") != "pick";
  // In "all" mode the boxes are disabled, so keep the old picks.
  if (!g_knob.allBulbs) g_knob.targets = readBulbChecks("t");
}

static void sendKnobPage() {
  String h = pageHead("Knob Settings");
  h.reserve(7000);
  h += F("<h1>Knob</h1>");
  if (g_server.hasArg("saved")) h += F("<div class=\"card\">Saved ✓</div>");
  h += F("<div class=\"card\"><b>Live:</b> controls <span id=\"kt\">…</span><br>"
         "Last input: <span id=\"ki\">…</span><br>Noise ignored: <span id=\"kr\">0</span> steps"
         "<p class=\"hint\">Turn or press the knob to test the wiring. Turning <b>clockwise</b> should "
         "show <b>+</b> (brighter); if it shows −, tick <b>Reverse direction</b> below. Pins: CLK=GPIO");
  h += KNOB_PIN_CLK;
  h += F(", DT=GPIO");
  h += KNOB_PIN_DT;
  h += F(", SW=GPIO");
  h += KNOB_PIN_SW;
  h += F("</p></div><form method=\"post\" action=\"/knob\">");

  addKnobBulbPicker(h);

  h += F("<div class=\"card\"><b>Turning</b>");
  addRange(h, "slow", "Step when turning slowly", g_knob.slowStep, 1, 20, "%");
  addRange(h, "fast", "Step when spinning fast", g_knob.fastStep, 1, 50, "%");
  h += F("<p class=\"hint\">Set both the same to turn off speed-based stepping.</p>"
         "<label style=\"color:inherit\"><input type=\"checkbox\" name=\"turnon\" value=\"1\"");
  if (g_knob.turnOn) h += F(" checked");
  h += F("> Turning up while off switches the light on</label>"
         "<label style=\"color:inherit\"><input type=\"checkbox\" name=\"rev\" value=\"1\"");
  if (g_knob.reverse) h += F(" checked");
  h += F("> Reverse direction</label><label>Encoder type</label><select name=\"spd\">"
         "<option value=\"4\"");
  if (g_knob.stepsPerDetent == 4) h += F(" selected");
  h += F(">Normal (KY-040 and most knobs)</option><option value=\"2\"");
  if (g_knob.stepsPerDetent == 2) h += F(" selected");
  h += F(">Half-step (if one click moves 2 steps)</option></select></div>");

  h += F("<div class=\"card\"><b>Button</b>");
  addActionSelect(h, "click", "Single click", g_knob.click, g_knob.clickPick);
  addActionSelect(h, "dbl", "Double click", g_knob.dbl, g_knob.dblPick);
  h += F("<p class=\"hint\">Leave double click on “Do nothing” so single clicks react instantly.</p>");
  addActionSelect(h, "hold", "Press &amp; hold", g_knob.hold, g_knob.holdPick);
  addRange(h, "holdms", "Hold time", g_knob.holdMs, 300, 2000, " ms");
  addRange(h, "guard", "Click guard", g_knob.guardMs, 0, 1000, " ms");
  h += F("<p class=\"hint\">After a click, extra presses this soon are ignored, so an accidental "
         "double tap doesn't toggle twice. Presses while you're turning the knob are ignored too.</p>");
  addRange(h, "night", "Night light level", g_knob.nightPct, 1, 50, "%");
  h += F("</div><button class=\"primary\" type=\"submit\">Save</button></form>"
         "<footer><a class=\"btn\" href=\"/\">&larr; Back to lights</a></footer>"
         "<script>async function k(){try{const j=await (await fetch('/api/knob')).json();"
         "document.getElementById('kt').textContent=j.target;"
         "document.getElementById('ki').textContent=j.last;"
         "document.getElementById('kr').textContent=j.rejected}catch(e){}}k();g();setInterval(k,500)</script>"
         "</main></body></html>");
  g_server.send(200, "text/html", h);
}

static void handleKnobSave() {
  readKnobBulbPicker();
  g_knob.slowStep = constrain(g_server.arg("slow").toInt(), 1, 20);
  g_knob.fastStep = constrain(g_server.arg("fast").toInt(), 1, 50);
  g_knob.turnOn = g_server.hasArg("turnon");
  g_knob.reverse = g_server.hasArg("rev");
  g_knob.stepsPerDetent = g_server.arg("spd") == "2" ? 2 : 4;
  g_knob.click = g_server.arg("click");
  g_knob.dbl = g_server.arg("dbl");
  g_knob.hold = g_server.arg("hold");
  if (g_bulbCount) {  // no lights listed = no boxes on the page, so keep the old picks
    g_knob.clickPick = readBulbChecks("clickp");
    g_knob.dblPick = readBulbChecks("dblp");
    g_knob.holdPick = readBulbChecks("holdp");
  }
  g_knob.holdMs = constrain(g_server.arg("holdms").toInt(), 300, 2000);
  g_knob.nightPct = constrain(g_server.arg("night").toInt(), 1, 50);
  g_knob.guardMs = constrain(g_server.arg("guard").toInt(), 0, 1000);
  g_knobFocus = -1;
  knobSaveSettings();
  g_server.sendHeader("Location", "/knob?saved=1");
  g_server.send(303, "text/plain", "");
}

static void handleKnobState() {
  JsonDocument d;
  d["target"] = knobTargetLabel();
  d["last"] = g_knobLastInput;
  d["count"] = (int32_t)g_knobDetents;
  d["rejected"] = (uint32_t)g_knobRejected;
  String s;
  serializeJson(d, s);
  g_server.send(200, "application/json", s);
}

// ------------------------------------------------------------------ firmware update page

static bool g_uploadOk = false;

static void sendUpdatePage() {
  String h = pageHead("Firmware Update");
  h.reserve(4000);
  h += F("<h1>Firmware update</h1><div class=\"card\">Running <b>");
  h += FW_VERSION;
  h += F("</b> (");
  h += FW_ENV;
  h += F(")<br>Latest on GitHub: <b>");
  h += g_otaLatest.length() ? htmlEscape(g_otaLatest) : String("?");
  h += F("</b><br><span class=\"hint\">");
  h += htmlEscape(g_otaStatus);
  h += F("</span><form method=\"post\" action=\"/update/check\"><button type=\"submit\" "
         "style=\"width:100%;margin-top:12px\">Check for updates</button></form>");
  if (otaUpdateAvailable()) {
    h += F("<form method=\"post\" action=\"/update/install\"><button class=\"primary\" type=\"submit\">"
           "Install ");
    h += htmlEscape(g_otaLatest);
    h += F(" now</button></form>");
  }
  h += F("</div>");
  if (homePeerCount()) {
    h += F("<div class=\"card\"><b>Boxes in this home</b><p>");
    h += htmlEscape(homeDisplayName());
    h += F(" (this one): ");
    h += FW_VERSION;
    for (const Peer& p : g_peers) {
      if (!homePeerAlive(p)) continue;
      h += F("<br><a href=\"http://");
      h += p.ip.toString();
      h += F("/update\">");
      h += htmlEscape(p.name);
      h += F("</a>: ");
      h += htmlEscape(p.ver);
    }
    h += F("</p><form method=\"post\" action=\"/update/all\"><button type=\"submit\" style=\"width:100%\">"
           "Update all boxes now</button></form><p class=\"hint\">Every box that has an update installs "
           "it right away, even if someone is using it.</p></div>");
  }
  h += F("<div class=\"card\"><form method=\"post\" action=\"/update/auto\">"
         "<label style=\"color:inherit\"><input type=\"checkbox\" name=\"auto\" value=\"1\" "
         "onchange=\"this.form.submit()\"");
  if (g_otaAuto) h += F(" checked");
  h += F("> Install updates automatically</label></form><p class=\"hint\">One box per home checks GitHub "
         "every 5 minutes and tells the others. Installs when the knob and remote haven't been used for "
         "a minute, then restarts (about 30 s; "
         "the lights stay as they are). If a new version fails to start, it goes back to the old one "
         "by itself.</p></div><div class=\"card\"><b>Upload a file</b><form method=\"post\" "
         "action=\"/update/upload\" enctype=\"multipart/form-data\" onsubmit=\"this.querySelector("
         "'button').textContent='Uploading… keep this page open'\"><input type=\"file\" name=\"fw\" "
         "accept=\".bin\" required style=\"margin-top:10px;width:100%\"><button class=\"primary\" "
         "type=\"submit\">Upload &amp; install</button></form><p class=\"hint\">Use <code>firmware-");
  h += FW_ENV;
  h += F(".bin</code> from a GitHub release, or <code>.pio/build/");
  h += FW_ENV;
  h += F("/firmware.bin</code> from PlatformIO.</p></div><footer><a class=\"btn\" href=\"/\">&larr; "
         "Back to lights</a><a class=\"btn\" href=\"/setup\">Settings</a></footer></main></body></html>");
  g_server.send(200, "text/html", h);
}

static void sendRestartingPage(const char* title, const char* text) {
  String h = pageHead(title);
  h += F("<h1>");
  h += title;
  h += F("</h1><div class=\"card\">");
  h += text;
  h += F("</div><script>setTimeout(()=>location='/update',60000)</script></main></body></html>");
  g_server.send(200, "text/html", h);
}

static void setupUpdateRoutes() {
  g_server.on("/update", HTTP_GET, sendUpdatePage);
  g_server.on("/api/ota", HTTP_GET, [] {
    JsonDocument d;
    d["box"] = homeDisplayName();
    d["version"] = FW_VERSION;
    d["board"] = FW_ENV;
    d["latest"] = g_otaLatest;
    d["update_available"] = otaUpdateAvailable();
    d["auto"] = g_otaAuto;
    d["status"] = g_otaStatus;
    d["uptime_s"] = millis() / 1000;
    d["free_heap"] = ESP.getFreeHeap();
    d["min_free_heap"] = ESP.getMinFreeHeap();  // lowest since boot
    d["wifi_rssi"] = WiFi.RSSI();
#if HAS_ANTENNA_SWITCH
    d["antenna"] = g_antExternal ? "external" : "built-in";
#endif
    d["cloud"] = cloudStatusText();
    d["checks_for_home"] = homeIsChecker();
    homePeersJson(d["peers"].to<JsonArray>());
    String out;
    serializeJson(d, out);
    g_server.send(200, "application/json", out);
  });
  g_server.on("/update/check", HTTP_POST, [] {
    // Pressing the button repeatedly only asks GitHub once every 10 s.
    if (!g_otaLastCheckMs || millis() - g_otaLastCheckMs > 10000) otaRunCheck();
    g_server.sendHeader("Location", "/update");
    g_server.send(303, "text/plain", "");
  });
  g_server.on("/update/install", HTTP_POST, [] {
    g_otaInstallNow = true;
    sendRestartingPage("Installing…", "Downloading and installing the update. The ESP32 restarts by "
                                      "itself; this page reloads in a minute.");
  });
  g_server.on("/update/all", HTTP_POST, [] {
    homeUpdateAll();
    sendRestartingPage("Updating all boxes…", "Every box in this home that has an update is installing it "
                                              "now and will restart. This page reloads in a minute.");
  });
  g_server.on("/update/auto", HTTP_POST, [] {
    g_otaAuto = g_server.hasArg("auto");
    otaSaveSettings();
    g_server.sendHeader("Location", "/update");
    g_server.send(303, "text/plain", "");
  });
  g_server.on(
      "/update/upload", HTTP_POST,
      [] {
        if (g_uploadOk) {
          sendRestartingPage("Installed", "Restarting with the new firmware. This page reloads in a minute.");
          g_rebootAt = millis() + 1000;
        } else {
          String msg = String("Install failed: ") + Update.errorString() +
                       ". Is it the right file for this board (firmware-" FW_ENV ".bin)?";
          String h = pageHead("Install failed");
          h += "<h1>Install failed</h1><div class=\"msg\">" + htmlEscape(msg) +
               "</div><footer><a class=\"btn\" href=\"/update\">Back</a></footer></main></body></html>";
          g_server.send(500, "text/html", h);
        }
      },
      [] {
        HTTPUpload& u = g_server.upload();
        if (u.status == UPLOAD_FILE_START) {
          g_uploadOk = false;
          // The file arrives before the request checks run, so check here: never install a file
          // sent by another website.
          if (!requestFromOwnPages()) {
            Serial.println("[ota] upload refused: sent from another website");
            return;
          }
          Serial.printf("[ota] upload %s\n", u.filename.c_str());
          Update.begin(UPDATE_SIZE_UNKNOWN);
        } else if (u.status == UPLOAD_FILE_WRITE) {
          esp_task_wdt_reset();
          if (Update.isRunning()) Update.write(u.buf, u.currentSize);
        } else if (u.status == UPLOAD_FILE_END) {
          g_uploadOk = Update.isRunning() && Update.end(true);
          Serial.printf("[ota] upload %s\n", g_uploadOk ? "installed" : Update.errorString());
        } else if (u.status == UPLOAD_FILE_ABORTED) {
          Update.abort();
        }
      });
}

// When the knob or remote was last used (0 = not since boot), so updates wait for a quiet moment.
static uint32_t lastUserInputMs() {
  uint32_t t = g_knobLastUseMs;
#if HAS_ZIGBEE_REMOTE
  if (g_remoteLastUseMs && (!t || (int32_t)(g_remoteLastUseMs - t) > 0)) t = g_remoteLastUseMs;
#endif
  return t;
}

// ------------------------------------------------------------------ remote settings page

#if HAS_ZIGBEE_REMOTE
void addRemoteTargetSelect(String& h, const String& name, const String& current) {
  h += F("<select name=\"");
  h += name;
  h += F("\"");
  h += PICK_ONCHANGE;
  h += F("><option value=\"all\"");
  if (current == "all") h += F(" selected");
  h += F(">All bulbs</option><option value=\"knob\"");
  if (current == "knob") h += F(" selected");
  h += F(">Same bulbs as the knob</option>");
  int cur[MAX_BULBS];
  const bool pick = current.isEmpty() || current.indexOf(',') >= 0;  // several lights (or none yet)
  const int match = (pick || current == "all" || current == "knob") ? -1
                    : (remoteTargets(current, cur) ? cur[0] : -1);
  h += pick ? F("<option value=\"pick\" selected>") : F("<option value=\"pick\">");
  h += F("Pick several lights…</option>");
  for (int i = 0; i < g_bulbCount; i++) {
    h += F("<option value=\"");
    h += htmlEscape(g_bulbs[i].cfg.id);
    h += i == match ? F("\" selected>") : F("\">");
    h += htmlEscape(g_bulbs[i].cfg.name);
    h += F("</option>");
  }
  if (match < 0 && !pick && current != "all" && current != "knob") {  // e.g. "bulb 2" before bulbs are synced
    h += F("<option value=\"");
    h += htmlEscape(current);
    h += F("\" selected>");
    h += htmlEscape(remoteTargetLabel(current));
    h += F("</option>");
  }
  h += F("</select>");
}

void sendRemotePage() {
  String h = pageHead("Remote Settings");
  h.reserve(12000);
  h += F("<h1>Remote</h1>");
  if (g_server.hasArg("saved")) h += F("<div class=\"card\">Saved ✓</div>");
  h += F("<div class=\"card\"><b>Live:</b> <span id=\"rs\">…</span><br>Last press: <span id=\"ri\">…"
         "</span><p class=\"hint\">Press a button on the remote to see which one it is.</p></div>");

  h += F("<div class=\"card\"><b>Paired remotes</b><div id=\"rl\">");
  if (!g_remoteDevCount) h += F("<p class=\"hint\">None yet.</p>");
  h += F("</div><form method=\"post\" action=\"/remote/pair\"><button class=\"primary\" type=\"submit\">"
         "Pair a remote</button></form><p class=\"hint\">Press <b>Pair a remote</b>, then on the remote "
         "<b>hold any button for about 10 seconds</b> until its light blinks quickly. Keep it near the "
         "ESP32. Pairing stays open for 3 minutes.</p></div>");

  h += F("<form method=\"post\" action=\"/remote\">");
  for (int b = 0; b < REMOTE_BUTTONS; b++) {
    h += F("<div class=\"card\"><b>");
    h += REMOTE_BUTTON_NAMES[b];
    h += F("</b>");
    for (int k = 0; k < REMOTE_PRESSES; k++) {
      const String id = String(b) + String(k);
      h += F("<label>");
      h += REMOTE_PRESS_NAMES[k];
      h += F("</label><div class=\"row\"><select name=\"a");
      h += id;
      h += F("\">");
      for (int i = 0; i < REMOTE_ACTION_COUNT; i++) {
        h += F("<option value=\"");
        h += REMOTE_ACTIONS[i].key;
        h += g_remote[b][k].action == REMOTE_ACTIONS[i].key ? F("\" selected>") : F("\">");
        h += REMOTE_ACTIONS[i].label;
        h += F("</option>");
      }
      h += F("</select>");
      addRemoteTargetSelect(h, "t" + id, g_remote[b][k].target);
      h += F("</div>");
      const String& target = g_remote[b][k].target;
      addBulbPickBox(h, "t" + id, "p" + id, target, target.isEmpty() || target.indexOf(',') >= 0);
    }
    h += F("</div>");
  }
  h += F("<button class=\"primary\" type=\"submit\">Save</button></form>"
         "<form method=\"post\" action=\"/remote/defaults\"><button type=\"submit\" "
         "style=\"width:100%;margin-top:10px\">Back to default buttons</button></form>"
         "<footer><a class=\"btn\" href=\"/\">&larr; Back to lights</a>"
         "<form method=\"post\" action=\"/remote/forget\" onsubmit=\"return confirm("
         "'Unpair every remote? They will need to be paired again.')\"><button class=\"danger\" "
         "type=\"submit\">Forget all remotes</button></form></footer>"
         "<script>async function r(){try{const j=await (await fetch('/api/remote')).json();"
         "document.getElementById('rs').textContent=j.status;"
         "document.getElementById('ri').textContent=j.last;"
         "if(j.remotes.length)document.getElementById('rl').replaceChildren(...j.remotes.map(x=>{"
         "const p=document.createElement('p');p.className='hint';"
         "p.textContent=(x.model||'Zigbee remote')+' · '+x.ieee+' · '+x.seen+(x.battery>=0?' · battery '+x.battery+'%':'');return p}))"
         "}catch(e){}}r();setInterval(r,1000)</script></main></body></html>");
  g_server.send(200, "text/html", h);
}

void redirectToRemote(const char* query) {
  g_server.sendHeader("Location", String("/remote") + query);
  g_server.send(303, "text/plain", "");
}

void handleRemoteSave() {
  for (int b = 0; b < REMOTE_BUTTONS; b++)
    for (int k = 0; k < REMOTE_PRESSES; k++) {
      const String id = String(b) + String(k);
      if (g_server.hasArg("a" + id)) g_remote[b][k].action = g_server.arg("a" + id);
      if (!g_server.hasArg("t" + id)) continue;
      const String target = g_server.arg("t" + id);
      if (target != "pick") g_remote[b][k].target = target;
      else if (g_bulbCount) g_remote[b][k].target = readBulbChecks("p" + id);
    }
  remoteSaveSettings();
  redirectToRemote("?saved=1");
}

void handleRemoteState() {
  JsonDocument d;
  const int left = zigbeePairingSecondsLeft();
  if (!g_zbUp) d["status"] = "Zigbee starting…";
  else if (left) d["status"] = "pairing open, " + String(left) + " s left: hold a remote button ~10 s";
  else d["status"] = "Zigbee running on channel " + String(g_zbChannel);
  d["pairing"] = left;
  d["last"] = g_remoteLastInput;
  JsonArray a = d["remotes"].to<JsonArray>();
  for (int i = 0; i < g_remoteDevCount; i++) {
    const RemoteDevice& r = g_remoteDevs[i];
    JsonObject o = a.add<JsonObject>();
    o["ieee"] = r.ieee;
    o["model"] = r.model;
    o["battery"] = r.battery;
    o["seen"] = r.lastSeenMs ? "used " + String((millis() - r.lastSeenMs) / 1000) + " s ago"
                             : String("not used since restart");
  }
  String s;
  serializeJson(d, s);
  g_server.send(200, "application/json", s);
}
#endif  // HAS_ZIGBEE_REMOTE

static void handleRefresh() {
  // Don't log in to AiDot again and again if the button is pressed repeatedly.
  static uint32_t lastMs = 0;
  bool ok = g_bulbCount > 0;
  if (!lastMs || millis() - lastMs > 30000) {
    lastMs = millis() | 1;
    ok = syncFromCloud();
  }
  JsonDocument d;
  d["ok"] = ok;
  d["status"] = g_status;
  d["count"] = g_bulbCount;
  String s;
  serializeJson(d, s);
  g_server.send(ok ? 200 : 502, "application/json", s);
}

static void handleJoin() {
  String s = "{\"state\":" + String(g_joinState) + ",\"ip\":\"" +
             (g_joinState == 2 ? WiFi.localIP().toString() : String("")) + "\",\"host\":\"" + g_hostname + "\"}";
  g_server.send(200, "application/json", s);
}

// Wipe Wi-Fi, AiDot login, bulbs and knob settings.
static void factoryReset() {
  g_prefs.begin("aidot", false);
  g_prefs.clear();
  g_prefs.end();
  g_prefs.begin("knob", false);
  g_prefs.clear();
  g_prefs.end();
  g_prefs.begin("ota", false);
  g_prefs.clear();
  g_prefs.end();
  g_prefs.begin("cloud", false);
  g_prefs.clear();
  g_prefs.end();
#if HAS_ANTENNA_SWITCH
  g_prefs.begin("antenna", false);
  g_prefs.clear();
  g_prefs.end();
#endif
#if HAS_ZIGBEE_REMOTE
  g_prefs.begin("remote", false);
  g_prefs.clear();
  g_prefs.end();
  zigbeeForgetAllOnReboot();
#endif
}

static void handleReset() {
  factoryReset();
  String h = pageHead("Erased");
  h += F("<h1>Erased</h1><div class=\"card\">Restarting into setup mode. Join the "
         "<b>ESP32</b> Wi-Fi to configure again.</div></main></body></html>");
  g_server.send(200, "text/html", h);
  g_rebootAt = millis() + 1000;
}

static void setupRoutes() {
  // Every request that changes something must come from the box's own pages (see above).
  g_server.addMiddleware([](WebServer& s, Middleware::Callback next) -> bool {
    if (s.method() != HTTP_GET && s.method() != HTTP_HEAD && s.method() != HTTP_OPTIONS && !requestFromOwnPages()) {
      Serial.printf("[web] refused %s from another website (%s)\n", s.uri().c_str(), s.header("Origin").c_str());
      s.send(403, "text/plain", "Refused: this request came from another website.");
      return true;
    }
    return next();
  });
  g_server.on("/style.css", HTTP_GET, [] {
    g_server.sendHeader("Cache-Control", "max-age=86400");
    g_server.send_P(200, "text/css", PAGE_STYLE);
  });
  g_server.on("/", HTTP_GET, [] {
    if (g_portal) sendSetupPage();
    else g_server.send_P(200, "text/html", PAGE_MAIN);
  });
  g_server.on("/setup", HTTP_GET, sendSetupPage);
  g_server.on("/save", HTTP_POST, handleSave);
  g_server.on("/cloud", HTTP_POST, handleCloudSave);
  g_server.on("/setup/lights", HTTP_POST, [] {
    readKnobBulbPicker();
    g_knobFocus = -1;
    knobSaveSettings();
    if (g_bulbCount + g_offCount) saveDisabledBulbs(readBulbChecks("off"));
    g_server.sendHeader("Location", "/setup?saved=1");
    g_server.send(303, "text/plain", "");
  });
  g_server.on("/reset", HTTP_POST, handleReset);
  g_server.on("/api/state", HTTP_GET, handleState);
  // POST only: a GET could be sent by any website (a hidden image link) without the cross-site check.
  g_server.on("/api/set", HTTP_POST, handleSet);
  g_server.on("/api/refresh", HTTP_POST, handleRefresh);
  g_server.on("/api/join", HTTP_GET, handleJoin);
  g_server.on("/knob", HTTP_GET, sendKnobPage);
  g_server.on("/knob", HTTP_POST, handleKnobSave);
  g_server.on("/api/knob", HTTP_GET, handleKnobState);
  setupUpdateRoutes();
#if HAS_ZIGBEE_REMOTE
  g_server.on("/remote", HTTP_GET, sendRemotePage);
  g_server.on("/remote", HTTP_POST, handleRemoteSave);
  g_server.on("/api/remote", HTTP_GET, handleRemoteState);
  g_server.on("/remote/pair", HTTP_POST, [] {
    zigbeeOpenPairing();
    redirectToRemote("");
  });
  g_server.on("/remote/defaults", HTTP_POST, [] {
    remoteDefaults();
    remoteSaveSettings();
    redirectToRemote("?saved=1");
  });
  g_server.on("/remote/forget", HTTP_POST, [] {
    remoteForgetDevices();
    zigbeeForgetAllOnReboot();
    String h = pageHead("Remotes forgotten");
    h += F("<h1>Remotes forgotten</h1><div class=\"card\">Restarting with a new Zigbee network. "
           "Pairing opens for 3 minutes. This page goes back in 15 seconds.</div>"
           "<script>setTimeout(()=>location='/remote',15000)</script></main></body></html>");
    g_server.send(200, "text/html", h);
    g_rebootAt = millis() + 1000;
  });
#endif
  g_server.onNotFound([] {
    if (g_portal) {  // captive portal: send every unknown URL to the setup page
      g_server.sendHeader("Location", "http://" + WiFi.softAPIP().toString() + "/");
      g_server.send(302, "text/plain", "");
    } else {
      g_server.send(404, "text/plain", "Not found");
    }
  });
}

// ------------------------------------------------------------------ Wi-Fi

#if HAS_ZIGBEE_REMOTE
// After Zigbee has been running, a restart that doesn't cut the power can leave the C6's radio deaf:
// Wi-Fi scans find nothing at all, and further restarts don't help. A moment of deep sleep switches
// the radio's power off, like unplugging the box. Done once per restart, in case there really is no
// Wi-Fi around.
static void wakeDeafRadio() {
  WiFi.setHostname(homeNetworkName().c_str());  // must be set before Wi-Fi starts
  WiFi.mode(WIFI_STA);
  const int n = WiFi.scanNetworks();
  WiFi.scanDelete();
  if (n > 0) return;
  if (esp_reset_reason() == ESP_RST_DEEPSLEEP) {
    Serial.println("[wifi] still no networks heard after switching the radio off and on");
    return;
  }
  Serial.println("[wifi] no networks heard - switching the radio off and on");
  Serial.flush();
  delay(100);
  esp_sleep_enable_timer_wakeup(1000000ULL);
  esp_deep_sleep_start();
}
#endif

static bool joinSavedWifi() {
  WiFi.begin(g_cfg.wifiSsid.c_str(), g_cfg.wifiPass.c_str());
  Serial.printf("[wifi] joining '%s'", g_cfg.wifiSsid.c_str());
  const uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 20000) {
    delay(250);
    Serial.print('.');
  }
  Serial.println();
  return WiFi.status() == WL_CONNECTED;
}

static bool connectWifi() {
  WiFi.setHostname(homeNetworkName().c_str());  // router device list: "Emilys-Box"
  WiFi.mode(WIFI_STA);
#if HAS_ZIGBEE_REMOTE
  // The C6 has one radio for Wi-Fi and Zigbee, and Zigbee only gets to listen while Wi-Fi isn't
  // using it (Espressif's RF coexistence guide). With Wi-Fi power saving off, Wi-Fi keeps the radio
  // and remote presses get lost, so keep the default power saving. Commands to the bulbs still go
  // out straight away; only replies wait for the router's next beacon (~0.1-0.3 s).
  WiFi.setSleep(true);
#else
  WiFi.setSleep(false);  // much snappier TCP to the bulbs
#endif
#if HAS_ANTENNA_SWITCH
  antennaChoose(g_cfg.wifiSsid);
  if (joinSavedWifi()) return true;
  // Try the other antenna, so "External" with nothing plugged in can't lock anyone out.
  Serial.println("[antenna] couldn't join, trying the other antenna");
  WiFi.disconnect(false);
  const bool chosen = g_antExternal;
  antennaUse(!chosen);
  if (joinSavedWifi()) return true;
  antennaUse(chosen);
  return false;
#else
  return joinSavedWifi();
#endif
}

static void startPortal(bool rebootIfIdle) {
  g_portal = true;
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(AP_SSID);
  delay(200);

  int n = WiFi.scanNetworks();
  g_wifiChoices = "";
  for (int i = 0; i < n; i++) {
    String ssid = WiFi.SSID(i);
    if (!ssid.length() || g_wifiChoices.indexOf("\"" + htmlEscape(ssid) + "\"") >= 0) continue;
    g_wifiChoices += "<option value=\"" + htmlEscape(ssid) + "\">";
  }
  WiFi.scanDelete();

  g_dns.start(53, "*", WiFi.softAPIP());
  if (rebootIfIdle) g_portalIdleRebootAt = millis() + 180000;
  Serial.printf("[setup] join Wi-Fi '%s' (no password) and open http://%s/\n", AP_SSID,
                WiFi.softAPIP().toString().c_str());
}

// ------------------------------------------------------------------ fail-safes

// Turn the board's own LEDs off. (The red power LED is wired straight to 3.3 V and can't be
// switched by software.)
static void boardLedsOff() {
#if defined(ARDUINO_XIAO_ESP32C6)
  pinMode(LED_BUILTIN, OUTPUT);  // XIAO's yellow LED is on when the pin is LOW
  digitalWrite(LED_BUILTIN, HIGH);
#elif defined(RGB_BUILTIN)
  rgbLedWrite(RGB_BUILTIN, 0, 0, 0);
#elif defined(LED_BUILTIN)
  pinMode(LED_BUILTIN, OUTPUT);
  digitalWrite(LED_BUILTIN, LOW);
#elif defined(CONFIG_IDF_TARGET_ESP32)
  pinMode(2, OUTPUT);  // blue LED on most ESP32 dev boards
  digitalWrite(2, LOW);
#endif
}

// Count crashes in a row. Returns true if we're stuck in a crash loop.
static bool checkCrashLoop() {
  esp_reset_reason_t why = esp_reset_reason();
  bool crash = why == ESP_RST_PANIC || why == ESP_RST_INT_WDT || why == ESP_RST_TASK_WDT ||
               why == ESP_RST_WDT || why == ESP_RST_BROWNOUT;
  if (g_crashMagic != 0xA1D07 || !crash) g_crashCount = 0;
  g_crashMagic = 0xA1D07;
  if (crash) {
    g_crashCount++;
    Serial.printf("[safe] restarted after a crash (reason %d), %u in a row\n", (int)why,
                  (unsigned)g_crashCount);
  }
  return g_crashCount >= CRASH_LOOP_LIMIT;
}

static void startWatchdog() {
  esp_task_wdt_config_t c = {};
  c.timeout_ms = WDT_TIMEOUT_MS;
  c.idle_core_mask = 0;
  c.trigger_panic = true;  // panic -> automatic reboot
  if (esp_task_wdt_reconfigure(&c) != ESP_OK) esp_task_wdt_init(&c);
  esp_task_wdt_add(NULL);  // watch the loop task
}

// Hold the board's BOOT button for 5 s at any time -> erase everything, restart in setup mode.
#if defined(CONFIG_IDF_TARGET_ESP32C3) || defined(CONFIG_IDF_TARGET_ESP32C6)
static const int BOOT_BTN = 9;
#else
static const int BOOT_BTN = 0;
#endif
static void bootButtonLoop() {
  static uint32_t downSince = 0;
  if (digitalRead(BOOT_BTN) == LOW) {
    if (!downSince) {
      downSince = millis() | 1;
      Serial.println("[safe] BOOT button held - keep holding 5 s to erase all settings");
    } else if (millis() - downSince > 5000) {
      Serial.println("[safe] erasing all settings and restarting into setup");
      factoryReset();
      delay(200);
      ESP.restart();
    }
  } else {
    downSince = 0;
  }
}

static void failsafeLoop() {
  const uint32_t now = millis();
  esp_task_wdt_reset();
  bootButtonLoop();

  // After 2 minutes of running fine, forget earlier crashes.
  if (g_crashCount && now > 120000) g_crashCount = 0;

  if (ESP.getFreeHeap() < MIN_FREE_HEAP) {
    Serial.println("[safe] memory almost full - restarting");
    delay(100);
    ESP.restart();
  }

  if (g_portal) return;

  // Wi-Fi dropped while running: keep retrying; if it stays down, reboot. If it's still
  // unreachable at boot, the ESP32 setup network comes up (and retries every 3 minutes).
  if (WiFi.status() != WL_CONNECTED) {
    if (!g_wifiDownSince) {
      g_wifiDownSince = now | 1;
      g_wifiRetryAt = now + 10000;
      Serial.println("[wifi] connection lost - retrying");
      bulbsDisconnectAll();
    } else if (now - g_wifiDownSince > WIFI_LOST_REBOOT_MS) {
      Serial.println("[wifi] still down after 2 min - restarting");
      delay(100);
      ESP.restart();
    } else if ((int32_t)(now - g_wifiRetryAt) >= 0) {
      g_wifiRetryAt = now + 15000;
      WiFi.reconnect();
    }
    return;
  }
  if (g_wifiDownSince) {
    Serial.printf("[wifi] back, IP %s\n", WiFi.localIP().toString().c_str());
    g_wifiDownSince = 0;
    discoveryRestart();
  }

  // No bulbs yet (e.g. the AiDot cloud was down at setup): retry, backing off to once an hour.
  if (g_bulbCount + g_offCount == 0 && g_cfg.email.length() && (!g_cloudRetryAt || (int32_t)(now - g_cloudRetryAt) >= 0)) {
    if (g_cloudRetryAt) {
      Serial.println("[cloud] retrying bulb download");
      syncFromCloud();
      g_cloudRetryGap = min<uint32_t>(g_cloudRetryGap * 2, 3600000);
    }
    g_cloudRetryAt = now + g_cloudRetryGap;
  }
}

// ------------------------------------------------------------------ main

void setup() {
  Serial.begin(115200);
  delay(200);
  boardLedsOff();
  Serial.println("\n=== ESP32 AiDot controller ===");
  pinMode(BOOT_BTN, INPUT_PULLUP);
  g_safeMode = checkCrashLoop();
  loadSettings();
#if HAS_ANTENNA_SWITCH
  antennaLoad();
#endif
  otaBegin(lastUserInputMs);
  if (!g_safeMode) knobBegin();
  WiFi.onEvent([](arduino_event_id_t, arduino_event_info_t info) {
    const uint8_t why = info.wifi_sta_disconnected.reason;
    Serial.printf("[wifi] not connected: %s (%u)\n", WiFi.disconnectReasonName((wifi_err_reason_t)why), why);
  }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
#if HAS_ZIGBEE_REMOTE
  wakeDeafRadio();
#endif

  if (g_safeMode) {
    Serial.println("[safe] crashed several times in a row - starting the setup network only");
    g_status = "The ESP32 kept crashing, so it started in safe mode.";
    startPortal(true);  // goes back to normal after 3 min if nobody connects
  } else if (!g_cfg.wifiSsid.length()) {
    startPortal(false);
  } else if (!connectWifi()) {
    Serial.println("[wifi] couldn't connect — starting setup portal (will retry in 3 min)");
    startPortal(true);
  } else {
    Serial.printf("[wifi] connected, IP %s  ->  http://%s  or  http://%s.local\n",
                  WiFi.localIP().toString().c_str(), WiFi.localIP().toString().c_str(), g_hostname.c_str());
    configTime(0, 0, "pool.ntp.org", "time.google.com");
    g_homeMdnsUp = MDNS.begin(g_hostname.c_str());
    if (g_homeMdnsUp) {
      MDNS.setInstanceName(homeFriendlyName().c_str());  // "Emily's Box" in Bonjour / device lists
      MDNS.addService("http", "tcp", 80);
    }
    if (g_bulbCount + g_offCount == 0 || !g_userId.length()) {
      syncFromCloud();
    } else {
      Serial.printf("[setup] %d saved light(s)\n", g_bulbCount);
    }
    discoveryRestart();
    cloudLoadSettings();
    cloudStart();
    g_otaBeforeInstall = cloudStop;
    g_otaAfterFailedInstall = cloudStart;
#if HAS_ZIGBEE_REMOTE
    remoteBegin();
#endif
  }

  setupRoutes();
  const char* wanted[] = {"Origin"};
  g_server.collectHeaders(wanted, 1);
  g_server.begin();
  startWatchdog();
}

void loop() {
  failsafeLoop();
  g_server.handleClient();
  otaLoop(!g_portal && WiFi.status() == WL_CONNECTED);

  if (g_portal) {
    g_dns.processNextRequest();
    if (g_joinState == 1) {
      if (WiFi.status() == WL_CONNECTED) {
        g_joinState = 2;
        Serial.printf("[setup] joined Wi-Fi, IP %s\n", WiFi.localIP().toString().c_str());
        g_rebootAt = millis() + 20000;  // give the page time to show the IP
      } else if (millis() - g_joinStartMs > 20000) {
        g_joinState = 3;
        WiFi.disconnect(false);
      }
    }
    if (g_portalIdleRebootAt && (int32_t)(millis() - g_portalIdleRebootAt) >= 0) {
      if (WiFi.softAPgetStationNum() == 0) ESP.restart();
      g_portalIdleRebootAt = millis() + 60000;
    }
    // After a power cut the router often comes back after the boxes. Keep trying the saved Wi-Fi
    // in the background (while nobody is on the setup network) and restart as soon as it works.
    static uint32_t retryAt = millis() + 30000;
    if (g_portalIdleRebootAt && !g_safeMode && g_joinState == 0 && g_cfg.wifiSsid.length()) {
      if (WiFi.status() == WL_CONNECTED) {
        Serial.println("[wifi] home Wi-Fi is back - restarting normally");
        delay(100);
        ESP.restart();
      }
      if ((int32_t)(millis() - retryAt) >= 0) {
        retryAt = millis() + 30000;
        if (WiFi.softAPgetStationNum() == 0) WiFi.begin(g_cfg.wifiSsid.c_str(), g_cfg.wifiPass.c_str());
      }
    }
  } else {
    bulbsLoop();
    discoveryLoop();
    knobLoop();
    if (WiFi.status() == WL_CONNECTED) homeLoop();
    cloudLoop(buildState, handleCloudCommand);
#if HAS_ZIGBEE_REMOTE
    remoteLoop();
#endif
  }

  if (g_rebootAt && (int32_t)(millis() - g_rebootAt) >= 0) {
    delay(100);
    ESP.restart();
  }
  delay(2);
}
