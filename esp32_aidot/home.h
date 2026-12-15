// "Home group": boxes on the same Wi-Fi find each other by themselves.
//  - Every 20 s each box broadcasts a small hello (UDP port 46667) with its name, address,
//    firmware version and the newest release it knows about. Nothing to set up.
//  - One box per home checks GitHub for updates (every 5 minutes): the one with the lowest ID that
//    is online. When it finds a new release it tells the others right away, and they install it too.
//    If that box goes offline, the next one takes over within about a minute.
//  - That same box also answers as http://lights.local, so one bookmark always reaches a box
//    that's running. Each box still only controls its own lights.
//  - When a box changes a light it tells the others ("bc" message with the bulb ids). A box on the
//    same AiDot account that's connected to that light then asks it for its new state, so its page,
//    knob and remote don't act on an old one (Kim's remote toggling Chris's light after Chris's knob
//    turned it off, say).
//  - Every box serves the same lights page: all boxes, grouped by AiDot account (e.g. Kim & Chris
//    share one account, Emily has her own).
#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <esp_mac.h>
#include <mdns.h>

#include "aidot_bulb.h"
#include "ota.h"

static const uint16_t HOME_PORT = 46667;
static const uint32_t HOME_HELLO_EVERY_MS = 20000;
static const uint32_t HOME_PEER_TIMEOUT_MS = 75000;  // ~3 missed hellos -> gone
static const int MAX_PEERS = 6;

struct Peer {
  String id, name, host, env, ver;
  IPAddress ip;
  uint32_t seenMs = 0;  // 0 = empty slot
};

static Peer g_peers[MAX_PEERS];
static String g_boxId;     // MAC address, 12 hex digits
static String g_boxName;   // set on the Settings page ("Kim", "Chris", "Emily"…)
static String g_hostname;  // from the name: "kim" -> http://kim.local
static WiFiUDP g_homeUdp;
static bool g_homeMdnsUp = false;  // set once MDNS.begin() worked
static bool g_lightsNameOwned = false;
static IPAddress g_lightsNameIp;
static uint32_t g_leadSinceMs = 0;
static const char* LIGHTS_HOSTNAME = "lights";
static void homeLightsName();
static bool g_homeUp = false;
static uint32_t g_homeHelloAt = 0;
static uint32_t g_homeChanged = 0;  // bulbs (bit per index) changed here, not yet told to the others
static uint32_t g_homeChangedSentMs = 0;

// The XIAO ESP32-C6 build is Kim's box; the others are named on the Settings page.
static String homeDefaultName() {
#if defined(ARDUINO_XIAO_ESP32C6)
  return "Kim";
#else
  return "";
#endif
}

// "Kim's Box" -> "kim-s-box". No name -> "aidot" (the old address, so bookmarks keep working).
static String homeHostFromName(const String& name) {
  String h;
  for (char c : name) {
    if (isalnum((unsigned char)c)) h += (char)tolower((unsigned char)c);
    else if (h.length() && h[h.length() - 1] != '-') h += '-';
  }
  while (h.endsWith("-")) h.remove(h.length() - 1);
  if (h.length() > 24) h = h.substring(0, 24);
  return h.length() ? h : String("aidot");
}

// How the box shows up in lists of devices. "Emily" -> "Emily's Box" (Apple / Bonjour device
// lists, which allow spaces) and "Emilys-Box" (the router's device list, which only allows letters,
// digits and hyphens). The web address stays http://emily.local.
static String homeFriendlyName() {
  String n = g_boxName;
  n.trim();
  if (!n.length()) return "AiDot Box";
  if (n.length() > 20) n = n.substring(0, 20);
  return n + (n.endsWith("s") || n.endsWith("S") ? "' Box" : "'s Box");
}
static String homeNetworkName() {
  String h;
  for (char c : homeFriendlyName()) {
    if (isalnum((unsigned char)c)) h += c;
    else if (c == ' ' && h.length() && h[h.length() - 1] != '-') h += '-';
  }
  return h.substring(0, 32);  // "Emilys-Box", "Chris-Box", "AiDot-Box"
}

static String homeDisplayName() {
  return g_boxName.length() ? g_boxName : "Box " + g_boxId.substring(8);
}

static void homeInit(const String& name) {
  uint8_t mac[6] = {0};
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  char b[13];
  snprintf(b, sizeof(b), "%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  g_boxId = b;
  g_boxName = name;
  g_hostname = homeHostFromName(name);
}

static bool homePeerAlive(const Peer& p) {
  return p.seenMs && millis() - p.seenMs < HOME_PEER_TIMEOUT_MS;
}

static int homePeerCount() {
  int n = 0;
  for (const Peer& p : g_peers)
    if (homePeerAlive(p)) n++;
  return n;
}

// The box that checks GitHub: the online one with the lowest ID.
static bool homeIsChecker() {
  for (const Peer& p : g_peers)
    if (homePeerAlive(p) && p.id < g_boxId) return false;
  return true;
}

static void homeSend(const char* type) {
  if (!g_homeUp) return;
  JsonDocument d;
  d["app"] = "aidot-knob";
  d["t"] = type;
  d["id"] = g_boxId;
  d["name"] = homeDisplayName();
  d["host"] = g_hostname;
  d["env"] = FW_ENV;
  d["ver"] = FW_VERSION;
  d["latest"] = g_otaLatest;
  String s;
  serializeJson(d, s);
  g_homeUdp.beginPacket(IPAddress(255, 255, 255, 255), HOME_PORT);
  g_homeUdp.write((const uint8_t*)s.c_str(), s.length());
  g_homeUdp.endPacket();
}

static void homeAnnounce() {  // e.g. the checker just found a new release
  g_homeHelloAt = millis();
}

// "Update all": every box with an update installs it now.
static void homeUpdateAll() {
  homeSend("go");
  g_otaInstallNow = true;
}

// May the page at this Origin read our API? Only the other boxes' own pages.
static bool homeOriginAllowed(const String& origin) {
  if (!origin.startsWith("http://")) return false;
  String host = origin.substring(7);
  if (host.endsWith(":80")) host.remove(host.length() - 3);
  if (host.equalsIgnoreCase(String(LIGHTS_HOSTNAME) + ".local")) return true;  // the shared page
  for (const Peer& p : g_peers) {
    if (!homePeerAlive(p)) continue;
    if (host == p.ip.toString() || host.equalsIgnoreCase(p.host + ".local")) return true;
  }
  return false;
}

static void homeBulbCommanded(const Bulb& b) {
  const int i = &b - g_bulbs;
  if (i >= 0 && i < 32) g_homeChanged |= 1u << i;
}

// Tell the other boxes which bulbs we just changed. At most ~3 messages a second while the knob spins.
static void homeSendChanged() {
  if (!g_homeChanged || !g_homeUp || millis() - g_homeChangedSentMs < 300) return;
  if (!homePeerCount()) {
    g_homeChanged = 0;
    return;
  }
  JsonDocument d;
  d["app"] = "aidot-knob";
  d["t"] = "bc";
  d["id"] = g_boxId;
  JsonArray a = d["b"].to<JsonArray>();
  for (int i = 0; i < g_bulbCount; i++)
    if (g_homeChanged >> i & 1) a.add(g_bulbs[i].cfg.id);
  g_homeChanged = 0;
  g_homeChangedSentMs = millis();
  String s;
  serializeJson(d, s);
  g_homeUdp.beginPacket(IPAddress(255, 255, 255, 255), HOME_PORT);
  g_homeUdp.write((const uint8_t*)s.c_str(), s.length());
  g_homeUdp.endPacket();
}

static void homeHandlePacket(const char* buf, IPAddress from) {
  JsonDocument d;
  if (deserializeJson(d, buf)) return;
  if (String(d["app"] | "") != "aidot-knob") return;
  const String id = d["id"] | "";
  if (id.length() != 12 || id == g_boxId) return;
  if (String(d["t"] | "") == "bc") {  // a box changed some lights (doesn't count as a hello)
    for (JsonVariantConst v : d["b"].as<JsonArrayConst>()) bulbPeerChanged(v.as<String>());
    return;
  }

  Peer* slot = nullptr;
  for (Peer& p : g_peers)
    if (p.seenMs && p.id == id) slot = &p;
  const bool isNew = !slot || !homePeerAlive(*slot);
  if (!slot) {  // a free slot, else the one heard from longest ago
    for (Peer& p : g_peers)
      if (!homePeerAlive(p)) {
        slot = &p;
        break;
      }
    if (!slot) {
      slot = &g_peers[0];
      for (Peer& p : g_peers)
        if ((int32_t)(p.seenMs - slot->seenMs) < 0) slot = &p;
    }
  }
  slot->id = id;
  slot->name = String(d["name"] | "").substring(0, 32);
  slot->host = String(d["host"] | "").substring(0, 32);
  slot->env = String(d["env"] | "").substring(0, 20);
  slot->ver = String(d["ver"] | "").substring(0, 20);
  slot->ip = from;
  slot->seenMs = millis() | 1;
  if (isNew) {
    Serial.printf("[home] found %s at %s (%s)\n", slot->name.c_str(), from.toString().c_str(),
                  slot->ver.c_str());
    g_homeHelloAt = millis() + 300 + (esp_random() % 700);  // introduce ourselves back
  }

  otaPeerKnowsRelease(String(d["latest"] | ""));
  if (String(d["t"] | "") == "go") {
    Serial.printf("[home] %s says: update now\n", slot->name.c_str());
    g_otaInstallNow = true;
  }
}

static void homeLoop() {
  if (!g_homeUp) {
    g_homeUp = g_homeUdp.begin(HOME_PORT);
    g_otaIsChecker = homeIsChecker;
    g_otaAnnounce = homeAnnounce;
    g_bulbOnCommand = homeBulbCommanded;
    g_homeHelloAt = millis();
    if (!g_homeUp) return;
  }
  char buf[512];
  for (int n = g_homeUdp.parsePacket(); n > 0; n = g_homeUdp.parsePacket()) {
    if (n >= (int)sizeof(buf)) {
      g_homeUdp.clear();
      continue;
    }
    const int len = g_homeUdp.read(buf, sizeof(buf) - 1);
    if (len <= 0) continue;
    buf[len] = 0;
    homeHandlePacket(buf, g_homeUdp.remoteIP());
  }
  homeSendChanged();
  if ((int32_t)(millis() - g_homeHelloAt) >= 0) {
    homeSend("hi");
    g_homeHelloAt = millis() + HOME_HELLO_EVERY_MS;
  }
  static uint32_t nameCheckMs = 0;
  if (millis() - nameCheckMs > 1000) {
    nameCheckMs = millis();
    homeLightsName();
  }
}

// http://lights.local -> the lead box (online box with the lowest ID). It waits 5 s after becoming
// the lead, so two boxes don't claim the name at once when one comes back.
static void homeLightsName() {
  const uint32_t now = millis();
  const bool lead = homeIsChecker();
  if (!lead) g_leadSinceMs = 0;
  else if (!g_leadSinceMs) g_leadSinceMs = now | 1;
  const bool want = lead && g_homeMdnsUp && g_hostname != LIGHTS_HOSTNAME && now - g_leadSinceMs > 5000;
  const IPAddress ip = WiFi.localIP();
  if (g_lightsNameOwned && (!want || ip != g_lightsNameIp)) {
    mdns_delegate_hostname_remove(LIGHTS_HOSTNAME);
    g_lightsNameOwned = false;
  }
  if (want && !g_lightsNameOwned) {
    mdns_ip_addr_t a = {};
    a.addr.type = ESP_IPADDR_TYPE_V4;
    a.addr.u_addr.ip4.addr = (uint32_t)ip;
    if (mdns_delegate_hostname_add(LIGHTS_HOSTNAME, &a) == ESP_OK) {
      g_lightsNameOwned = true;
      g_lightsNameIp = ip;
      Serial.println("[home] answering as http://lights.local");
    }
  }
}

// For /api/state and /api/ota.
static void homePeersJson(JsonArray a) {
  for (const Peer& p : g_peers) {
    if (!homePeerAlive(p)) continue;
    JsonObject o = a.add<JsonObject>();
    o["name"] = p.name;
    o["ip"] = p.ip.toString();
    o["host"] = p.host;
    o["board"] = p.env;
    o["version"] = p.ver;
  }
}
