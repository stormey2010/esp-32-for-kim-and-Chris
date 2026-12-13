// Redundancy between the boxes on one Wi-Fi.
//
//  1. Every box keeps a copy of the other accounts' bulb lists (ids, names and the keys needed to
//     talk to the bulbs), saved in its own flash. Kim & Chris share an AiDot account, so they
//     already have the same bulbs; Emily's box keeps a copy of theirs, and they of hers.
//     Copies are fetched over the LAN (GET /api/share, answered only to the other boxes) whenever
//     a box announces a changed bulb list, and survive power cuts.
//  2. Takeover: when no box of an account has been heard from for 90 s, one of the remaining boxes
//     (the one with the lowest ID, same as the update checker) connects to those bulbs itself, so
//     they stay controllable from its lights page and the remote dashboard. It hands them back as
//     soon as a box of that account is online again. After a power cut boxes wait 2 minutes, so a
//     slow-booting box isn't taken over needlessly.
//  3. http://lights.local always points at a box that's up (the same lowest-ID box), so one
//     bookmark works whichever boxes are running.
#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <WebServer.h>
#include <esp_task_wdt.h>
#include <mdns.h>

#include "aidot_bulb.h"
#include "home.h"

static const int MAX_SHARED = 3;                       // other accounts remembered
static const uint32_t TAKEOVER_AFTER_MS = 90000;       // account's boxes silent this long
static const uint32_t TAKEOVER_MIN_UPTIME_MS = 120000; // let everyone boot after a power cut
static const uint32_t LIGHTS_NAME_SETTLE_MS = 5000;    // be the lead box this long before claiming
static const char* SHARED_HOSTNAME = "lights";

struct SharedAcct {
  String acct;   // account fingerprint
  String uid;    // AiDot user id (the bulbs want it at login)
  String names;  // "Emily", or "Kim & Chris"
  String boxes;  // ids of the boxes that use this account, comma separated
  String bv;     // bulb-list version we have
  String bulbs;  // JSON array, same format as the box's own saved list
  uint32_t ownerSeenMs = 0;  // last hello from a box on this account (0 = not since boot)
  bool active = false;       // we're running its bulbs right now
  int first = 0, count = 0;  // its slice of g_standby while active
};

static SharedAcct g_shared[MAX_SHARED];
static int g_sharedCount = 0;
static String g_shareFetchFrom;  // peer id whose list we want to (re)fetch
static uint32_t g_shareFetchAfter = 0;
static uint32_t g_shareTickMs = 0, g_leaderSinceMs = 0;
static bool g_lightsNameOwned = false, g_mdnsUp = false;
static IPAddress g_lightsNameIp;
static WebServer* g_shareServer = nullptr;
static uint32_t (*g_shareLastUseMs)() = nullptr;

static uint32_t fnv1a(const String& s, uint32_t h = 2166136261u) {
  for (char c : s) h = (h ^ (uint8_t)c) * 16777619u;
  return h;
}

static String hex8(uint32_t v) {
  char b[9];
  snprintf(b, sizeof(b), "%08x", (unsigned)v);
  return b;
}

// Which AiDot account a box uses, as a short fingerprint (not the email or user id).
static String acctTagOf(const String& uid) {
  return uid.length() ? hex8(fnv1a(uid)) : String("");
}
static String accountTag() {
  return acctTagOf(g_userId);
}

static void shareBulbsJson(JsonArray a) {  // this box's own bulbs, with keys
  for (int i = 0; i < g_bulbCount; i++) {
    const BulbConfig& c = g_bulbs[i].cfg;
    JsonObject o = a.add<JsonObject>();
    o["i"] = c.id;
    o["n"] = c.name;
    o["m"] = c.modelId;
    o["k"] = c.aesKey;
    o["p"] = c.password;
    o["ip"] = g_bulbs[i].hasIp ? g_bulbs[i].ip.toString() : c.ip;
    o["s"] = c.simpleVersion;
  }
}

// Call whenever this box's bulb list or account changes.
static void shareRefreshMine() {
  uint32_t h = fnv1a(g_userId);
  for (int i = 0; i < g_bulbCount; i++) {
    const BulbConfig& c = g_bulbs[i].cfg;
    h = fnv1a(c.id + "|" + c.name + "|" + c.modelId + "|" + c.aesKey + "|" + c.password + "|", h);
  }
  g_homeAcct = g_bulbCount ? accountTag() : String("");
  g_homeBv = g_bulbCount ? hex8(h) : String("");
}

// ---------------------------------------------------------------- storage

static void shareSave() {
  Preferences p;
  p.begin("share", false);
  p.putUChar("n", g_sharedCount);
  for (int i = 0; i < g_sharedCount; i++) {
    const SharedAcct& x = g_shared[i];
    JsonDocument d;
    d["acct"] = x.acct;
    d["uid"] = x.uid;
    d["names"] = x.names;
    d["boxes"] = x.boxes;
    d["bv"] = x.bv;
    d["bulbs"] = serialized(x.bulbs);
    String s;
    serializeJson(d, s);
    p.putString(("s" + String(i)).c_str(), s);
  }
  for (int i = g_sharedCount; i < MAX_SHARED; i++) p.remove(("s" + String(i)).c_str());
  p.end();
}

static void shareLoad() {
  Preferences p;
  p.begin("share", true);
  const int n = min<int>(p.getUChar("n", 0), MAX_SHARED);
  g_sharedCount = 0;
  for (int i = 0; i < n; i++) {
    JsonDocument d;
    if (deserializeJson(d, p.getString(("s" + String(i)).c_str(), ""))) continue;
    SharedAcct& x = g_shared[g_sharedCount++];
    x = SharedAcct();
    x.acct = d["acct"] | "";
    x.uid = d["uid"] | "";
    x.names = d["names"] | "";
    x.boxes = d["boxes"] | "";
    x.bv = d["bv"] | "";
    serializeJson(d["bulbs"], x.bulbs);
  }
  p.end();
  Serial.printf("[share] %d other account(s) on file\n", g_sharedCount);
}

static int shareFind(const String& acct) {
  for (int i = 0; i < g_sharedCount; i++)
    if (g_shared[i].acct == acct) return i;
  return -1;
}

static bool listHas(const String& list, const String& item) {
  return ("," + list + ",").indexOf("," + item + ",") >= 0;
}

static String listRemove(const String& list, const String& item) {
  String l = "," + list + ",";
  l.replace("," + item + ",", ",");
  if (l.length() <= 2) return "";
  return l.substring(1, l.length() - 1);
}

// ---------------------------------------------------------------- standby bulbs

static void shareRebuildStandby() {
  for (int i = 0; i < g_standbyCount; i++) g_standby[i].sock.stop();
  g_standbyCount = 0;
  for (int k = 0; k < g_sharedCount; k++) {
    SharedAcct& x = g_shared[k];
    x.first = g_standbyCount;
    x.count = 0;
    if (!x.active) continue;
    JsonDocument d;
    if (deserializeJson(d, x.bulbs)) continue;
    for (JsonObjectConst o : d.as<JsonArrayConst>()) {
      if (g_standbyCount >= MAX_BULBS) break;
      BulbConfig c;
      c.id = o["i"] | "";
      c.name = o["n"] | "";
      c.modelId = o["m"] | "";
      c.aesKey = o["k"] | "";
      c.password = o["p"] | "";
      c.ip = o["ip"] | "";
      c.simpleVersion = o["s"] | false;
      c.uid = x.uid;
      bulbInit(g_standby[g_standbyCount++], c);
      x.count++;
    }
  }
  discoveryRestart();
}

// For /api/state: the accounts this box is standing in for, with bulb indices "s<n>".
static void shareStateJson(JsonArray a) {
  for (int k = 0; k < g_sharedCount; k++) {
    const SharedAcct& x = g_shared[k];
    if (!x.active) continue;
    JsonObject g = a.add<JsonObject>();
    g["acct"] = x.acct;
    g["name"] = x.names;
    JsonArray bs = g["bulbs"].to<JsonArray>();
    for (int i = x.first; i < x.first + x.count; i++) {
      const Bulb& b = g_standby[i];
      JsonObject o = bs.add<JsonObject>();
      o["i"] = "s" + String(i);
      o["id"] = b.cfg.id;
      o["name"] = b.cfg.name;
      o["online"] = b.online;
      o["on"] = b.on;
      o["bri"] = max(1, b.dim);
    }
  }
}

// ---------------------------------------------------------------- sharing with the other boxes

static bool shareFromPeer() {
  const IPAddress ip = g_shareServer->client().remoteIP();
  for (const Peer& p : g_peers)
    if (homePeerAlive(p) && p.ip == ip) return true;
  return false;
}

// GET /api/share: this box's bulb list with keys. Only for the other boxes.
static void handleShare() {
  if (!shareFromPeer()) {
    g_shareServer->send(403, "application/json", "{\"ok\":false}");
    return;
  }
  JsonDocument d;
  d["acct"] = g_homeAcct;
  d["uid"] = g_userId;
  d["name"] = homeDisplayName();
  d["bv"] = g_homeBv;
  shareBulbsJson(d["bulbs"].to<JsonArray>());
  String s;
  serializeJson(d, s);
  g_shareServer->send(200, "application/json", s);
}

// A hello from another box (called from homeLoop).
static void shareOnPeer(const Peer& p) {
  bool dirty = false;
  // A box that moved to another account no longer stands for the old one.
  for (int k = g_sharedCount - 1; k >= 0; k--) {
    SharedAcct& x = g_shared[k];
    if (x.acct == p.acct || !listHas(x.boxes, p.id)) continue;
    x.boxes = listRemove(x.boxes, p.id);
    dirty = true;
    if (!x.boxes.length()) {
      Serial.printf("[share] forgetting %s's lights (no box uses that account any more)\n", x.names.c_str());
      const bool wasActive = x.active;
      for (int j = k; j < g_sharedCount - 1; j++) g_shared[j] = g_shared[j + 1];
      g_sharedCount--;
      if (wasActive) shareRebuildStandby();
    }
  }
  if (p.acct.length() && p.acct != g_homeAcct) {
    const int k = shareFind(p.acct);
    if (k >= 0) {
      SharedAcct& x = g_shared[k];
      x.ownerSeenMs = millis() | 1;
      if (!listHas(x.boxes, p.id)) {
        x.boxes += (x.boxes.length() ? "," : "") + p.id;
        dirty = true;
      }
      if (x.names.indexOf(p.name) < 0 && x.names.length() + p.name.length() < 40) {
        x.names += " & " + p.name;
        dirty = true;
      }
    }
    if ((k < 0 || g_shared[k].bv != p.bv) && !g_shareFetchFrom.length()) g_shareFetchFrom = p.id;
  }
  if (dirty) shareSave();
}

static void shareFetch(const String& peerId) {
  const Peer* p = nullptr;
  for (const Peer& q : g_peers)
    if (homePeerAlive(q) && q.id == peerId) p = &q;
  if (!p) return;
  HTTPClient http;
  http.setTimeout(3000);
  if (!http.begin("http://" + p->ip.toString() + "/api/share")) return;
  const int code = http.GET();
  JsonDocument d;
  const bool ok = code == 200 && !deserializeJson(d, http.getStream());
  http.end();
  esp_task_wdt_reset();
  const String acct = d["acct"] | "";
  if (!ok || acct != p->acct || !acct.length() || acct == g_homeAcct || !d["bulbs"].is<JsonArray>()) {
    Serial.printf("[share] couldn't get %s's light list (HTTP %d)\n", p->name.c_str(), code);
    return;
  }
  int k = shareFind(acct);
  if (k < 0) {
    if (g_sharedCount < MAX_SHARED) {
      k = g_sharedCount++;
    } else {  // replace the one not heard from longest
      k = 0;
      for (int i = 1; i < g_sharedCount; i++)
        if ((int32_t)(g_shared[i].ownerSeenMs - g_shared[k].ownerSeenMs) < 0) k = i;
    }
    g_shared[k] = SharedAcct();
    g_shared[k].acct = acct;
    g_shared[k].names = p->name;
    g_shared[k].boxes = p->id;
    g_shared[k].ownerSeenMs = millis() | 1;
  }
  SharedAcct& x = g_shared[k];
  x.uid = d["uid"] | "";
  x.bv = d["bv"] | "";
  x.bulbs = "";
  serializeJson(d["bulbs"], x.bulbs);
  shareSave();
  Serial.printf("[share] saved a copy of %s's %d light(s)\n", x.names.c_str(), (int)d["bulbs"].size());
  if (x.active) shareRebuildStandby();
}

// ---------------------------------------------------------------- lights.local

static void shareLightsName(bool want) {
  if (!g_mdnsUp || g_hostname == SHARED_HOSTNAME) want = false;
  const IPAddress ip = WiFi.localIP();
  if (g_lightsNameOwned && (!want || ip != g_lightsNameIp)) {
    mdns_delegate_hostname_remove(SHARED_HOSTNAME);
    g_lightsNameOwned = false;
  }
  if (want && !g_lightsNameOwned) {
    mdns_ip_addr_t a = {};
    a.addr.type = ESP_IPADDR_TYPE_V4;
    a.addr.u_addr.ip4.addr = (uint32_t)ip;
    a.next = nullptr;
    if (mdns_delegate_hostname_add(SHARED_HOSTNAME, &a) == ESP_OK) {
      g_lightsNameOwned = true;
      g_lightsNameIp = ip;
      Serial.println("[share] answering as http://lights.local");
    }
  }
}

// ---------------------------------------------------------------- main loop

static void shareBegin(WebServer& server, uint32_t (*lastUseMs)()) {
  g_shareServer = &server;
  g_shareLastUseMs = lastUseMs;
  g_homeOnPeer = shareOnPeer;
  shareLoad();
  shareRefreshMine();
  server.on("/api/share", HTTP_GET, handleShare);
}

static void shareLoop(bool online) {
  const uint32_t now = millis();
  if (now - g_shareTickMs < 1000) return;
  g_shareTickMs = now;

  const bool lead = online && homeIsChecker();
  if (!lead) g_leaderSinceMs = 0;
  else if (!g_leaderSinceMs) g_leaderSinceMs = now | 1;
  shareLightsName(lead && now - g_leaderSinceMs > LIGHTS_NAME_SETTLE_MS);

  // Fetch a changed bulb list, but not while someone is using the knob (it takes a moment).
  const uint32_t last = g_shareLastUseMs ? g_shareLastUseMs() : 0;
  if (online && g_shareFetchFrom.length() && (int32_t)(now - g_shareFetchAfter) >= 0 &&
      (!last || now - last > 10000)) {
    const String id = g_shareFetchFrom;
    g_shareFetchFrom = "";
    g_shareFetchAfter = now + 30000;  // at most one fetch every 30 s
    shareFetch(id);
  }

  bool changed = false;
  for (int k = 0; k < g_sharedCount; k++) {
    SharedAcct& x = g_shared[k];
    bool want = false;
    if (x.acct != g_homeAcct) {
      bool ownerUp = false;
      for (const Peer& p : g_peers)
        if (homePeerAlive(p) && p.acct == x.acct) ownerUp = true;
      if (ownerUp) x.ownerSeenMs = now | 1;
      want = !ownerUp && lead && now > TAKEOVER_MIN_UPTIME_MS &&
             (!x.ownerSeenMs || now - x.ownerSeenMs > TAKEOVER_AFTER_MS);
    }
    if (want != x.active) {
      x.active = want;
      changed = true;
      Serial.printf("[share] %s %s's lights\n", want ? "taking over" : "handing back", x.names.c_str());
    }
  }
  if (changed) shareRebuildStandby();
}
