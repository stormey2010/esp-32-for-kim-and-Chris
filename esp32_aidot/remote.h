// Zigbee scene remote (MOES / Tuya TS0043): what each button does.
// 3 buttons x (single press, double press, hold) = 9 slots. Each slot = an action + which bulbs.
// Defaults: top button toggles every bulb (on at 100% / off), middle button bulb 1, bottom bulb 2.
#pragma once

#include "zigbee_remote.h"

#if HAS_ZIGBEE_REMOTE

#include <ArduinoJson.h>
#include <Preferences.h>

#include "aidot_bulb.h"
#include "knob.h"

static const int REMOTE_BUTTONS = 3;
static const int REMOTE_PRESSES = 3;  // ZB_SINGLE, ZB_DOUBLE, ZB_HOLD
static const char* REMOTE_BUTTON_NAMES[REMOTE_BUTTONS] = {"Button 1 (top)", "Button 2 (middle)",
                                                          "Button 3 (bottom)"};
static const char* REMOTE_PRESS_NAMES[REMOTE_PRESSES] = {"Single press", "Double press", "Hold"};
static const int REMOTE_MAX_DEVICES = 8;

struct RemoteAction {
  const char* key;
  const char* label;
};
static const RemoteAction REMOTE_ACTIONS[] = {
    {"none", "Do nothing"},
    {"toggle100", "Toggle: on at 100% / off"},
    {"toggle", "Toggle on / off (keep brightness)"},
    {"full", "Full brightness (100%)"},
    {"night", "Night light (level from Knob page)"},
    {"up", "Brighter (+20%)"},
    {"down", "Dimmer (-20%)"},
    {"on", "Turn on"},
    {"off", "Turn off"},
};
static const int REMOTE_ACTION_COUNT = sizeof(REMOTE_ACTIONS) / sizeof(REMOTE_ACTIONS[0]);

// target: "all" | "knob" (same bulbs as the knob) | "@N" (Nth bulb in the list) |
// one or more bulb ids, comma-separated
struct RemoteSlot {
  String action = "none";
  String target = "all";
};
static RemoteSlot g_remote[REMOTE_BUTTONS][REMOTE_PRESSES];

struct RemoteDevice {
  String ieee, model;
  uint16_t shortAddr = 0;
  uint32_t lastSeenMs = 0;
  int8_t battery = -1;  // percent, -1 = not reported yet (not saved)
};
static RemoteDevice g_remoteDevs[REMOTE_MAX_DEVICES];
static int g_remoteDevCount = 0;
static String g_remoteLastInput = "nothing yet";
static uint32_t g_remoteLastUseMs = 0;

static void remoteDefaults() {
  for (auto& b : g_remote)
    for (auto& s : b) s = RemoteSlot();
  g_remote[0][ZB_SINGLE] = {"toggle100", "all"};
  g_remote[1][ZB_SINGLE] = {"toggle100", "@0"};
  g_remote[2][ZB_SINGLE] = {"toggle100", "@1"};
}

static void remoteLoadSettings() {
  remoteDefaults();
  Preferences p;
  p.begin("remote", true);
  for (int b = 0; b < REMOTE_BUTTONS; b++)
    for (int k = 0; k < REMOTE_PRESSES; k++) {
      char key[4] = {'a', char('0' + b), char('0' + k), 0};
      g_remote[b][k].action = p.getString(key, g_remote[b][k].action);
      key[0] = 't';
      g_remote[b][k].target = p.getString(key, g_remote[b][k].target);
    }
  String devs = p.getString("devs", "");
  p.end();
  g_remoteDevCount = 0;
  JsonDocument d;
  if (devs.length() && !deserializeJson(d, devs)) {
    for (JsonObjectConst o : d.as<JsonArrayConst>()) {
      if (g_remoteDevCount >= REMOTE_MAX_DEVICES) break;
      RemoteDevice& r = g_remoteDevs[g_remoteDevCount++];
      r.ieee = o["i"] | "";
      r.model = o["m"] | "";
      r.shortAddr = o["s"] | 0;
    }
  }
}

static void remoteSaveSettings() {
  Preferences p;
  p.begin("remote", false);
  for (int b = 0; b < REMOTE_BUTTONS; b++)
    for (int k = 0; k < REMOTE_PRESSES; k++) {
      char key[4] = {'a', char('0' + b), char('0' + k), 0};
      p.putString(key, g_remote[b][k].action);
      key[0] = 't';
      p.putString(key, g_remote[b][k].target);
    }
  p.end();
}

static void remoteSaveDevices() {
  JsonDocument d;
  JsonArray a = d.to<JsonArray>();
  for (int i = 0; i < g_remoteDevCount; i++) {
    JsonObject o = a.add<JsonObject>();
    o["i"] = g_remoteDevs[i].ieee;
    o["m"] = g_remoteDevs[i].model;
    o["s"] = g_remoteDevs[i].shortAddr;
  }
  String s;
  serializeJson(d, s);
  Preferences p;
  p.begin("remote", false);
  p.putString("devs", s);
  p.end();
}

static void remoteForgetDevices() {
  g_remoteDevCount = 0;
  Preferences p;
  p.begin("remote", false);
  p.remove("devs");
  p.end();
}

static RemoteDevice* remoteFindDevice(const String& ieee, uint16_t shortAddr, bool create) {
  for (int i = 0; i < g_remoteDevCount; i++)
    if (g_remoteDevs[i].ieee == ieee) return &g_remoteDevs[i];
  if (ieee == "0000000000000000") {  // address not known yet: match by short address
    for (int i = 0; i < g_remoteDevCount; i++)
      if (g_remoteDevs[i].shortAddr == shortAddr) return &g_remoteDevs[i];
  }
  if (!create || g_remoteDevCount >= REMOTE_MAX_DEVICES) return nullptr;
  RemoteDevice& r = g_remoteDevs[g_remoteDevCount++];
  r = RemoteDevice();
  r.ieee = ieee;
  return &r;
}

// Bulbs a slot's target points to.
static int remoteTargets(const String& target, int* out) {
  int n = 0;
  if (target == "all") {
    for (int i = 0; i < g_bulbCount; i++) out[n++] = i;
  } else if (target == "knob") {
    n = knobTargets(out);
  } else if (target.startsWith("@")) {
    const int i = target.substring(1).toInt();
    if (i >= 0 && i < g_bulbCount) out[n++] = i;
  } else {
    for (int i = 0; i < g_bulbCount; i++)
      if (bulbListHas(target, g_bulbs[i].cfg.id)) out[n++] = i;
  }
  return n;
}

// Turn "Nth bulb" targets into the light they mean right now.
static void remotePinTargets() {
  int t[MAX_BULBS];
  bool changed = false;
  for (auto& b : g_remote)
    for (auto& s : b) {
      if (!s.target.startsWith("@") || !remoteTargets(s.target, t)) continue;
      s.target = g_bulbs[t[0]].cfg.id;
      changed = true;
    }
  if (changed) remoteSaveSettings();
}

static String remoteTargetLabel(const String& target) {
  if (target == "all") return "all bulbs";
  if (target == "knob") return "the knob's bulbs";
  int t[MAX_BULBS];
  const int n = remoteTargets(target, t);
  if (n) {
    String s;
    for (int i = 0; i < n; i++) s += (i ? ", " : "") + g_bulbs[t[i]].cfg.name;
    return s;
  }
  if (target.isEmpty()) return "no bulbs picked";
  if (target.startsWith("@")) return "bulb " + String(target.substring(1).toInt() + 1) + " (not found)";
  return "a light that's disabled or gone";
}

static void remoteRunAction(const String& action, const int* t, int n) {
  const int level = knobCurrentLevel(t, n);  // 0 = all off
  if (action == "toggle100") {
    for (int i = 0; i < n; i++) bulbSet(g_bulbs[t[i]], level ? 0 : 1, level ? -1 : 100);
  } else if (action == "toggle") {
    for (int i = 0; i < n; i++) bulbSet(g_bulbs[t[i]], level ? 0 : 1, -1);
  } else if (action == "full") {
    for (int i = 0; i < n; i++) bulbSet(g_bulbs[t[i]], 1, 100);
  } else if (action == "night") {
    for (int i = 0; i < n; i++) bulbSet(g_bulbs[t[i]], 1, g_knob.nightPct);
  } else if (action == "on" || action == "off") {
    for (int i = 0; i < n; i++) bulbSet(g_bulbs[t[i]], action == "on" ? 1 : 0, -1);
  } else if (action == "up" || action == "down") {
    if (action == "down" && !level) return;
    const int next = constrain(level + (action == "up" ? 20 : -20), 1, 100);
    for (int i = 0; i < n; i++) bulbSet(g_bulbs[t[i]], 1, next);
  }
}

static void remoteBegin() {
  remoteLoadSettings();
  zigbeeBegin(g_remoteDevCount == 0);  // nothing paired yet: open pairing for 3 min at start
}

static void remoteLoop() {
  ZbEvent e;
  while (g_zbQueue && xQueueReceive(g_zbQueue, &e, 0) == pdTRUE) {
    const String ieee = zbIeeeToString(e.ieee);
    if (e.type == ZB_EV_JOINED) {
      RemoteDevice* r = remoteFindDevice(ieee, e.shortAddr, true);
      if (r) {
        r->shortAddr = e.shortAddr;
        r->lastSeenMs = millis();
        remoteSaveDevices();
      }
      g_remoteLastInput = "remote paired / reconnected";
    } else if (e.type == ZB_EV_INFO) {
      RemoteDevice* r = remoteFindDevice(ieee, e.shortAddr, true);
      if (r) {
        String m = e.text;
        m.replace("|", " ");
        m.trim();
        if (m != r->model) {
          r->model = m;
          remoteSaveDevices();
        }
        Serial.printf("[remote] %s is a %s\n", ieee.c_str(), m.c_str());
      }
    } else if (e.type == ZB_EV_BATTERY) {
      RemoteDevice* r = remoteFindDevice(ieee, e.shortAddr, false);
      if (r) r->battery = e.press;
    } else if (e.type == ZB_EV_LEFT) {
      for (int i = 0; i < g_remoteDevCount; i++) {
        if (g_remoteDevs[i].ieee != ieee) continue;
        g_remoteDevs[i] = g_remoteDevs[--g_remoteDevCount];
        remoteSaveDevices();
        break;
      }
    } else if (e.type == ZB_EV_PRESS) {
      RemoteDevice* r = remoteFindDevice(ieee, e.shortAddr, true);
      if (r) {
        r->lastSeenMs = millis();
        if (r->shortAddr != e.shortAddr) {
          r->shortAddr = e.shortAddr;
          remoteSaveDevices();
        }
      }
      if (e.button < 1 || e.button > REMOTE_BUTTONS || e.press >= REMOTE_PRESSES) {
        g_remoteLastInput = "button " + String(e.button) + " (not used)";
        continue;
      }
      g_remoteLastUseMs = millis();
      const RemoteSlot& s = g_remote[e.button - 1][e.press];
      g_remoteLastInput = String(REMOTE_BUTTON_NAMES[e.button - 1]) + ", " +
                          REMOTE_PRESS_NAMES[e.press] + " → " + s.action + " (" +
                          remoteTargetLabel(s.target) + ")";
      Serial.println("[remote] " + g_remoteLastInput);
      int t[MAX_BULBS];
      const int n = remoteTargets(s.target, t);
      remoteRunAction(s.action, t, n);
    }
  }
}

#endif  // HAS_ZIGBEE_REMOTE
