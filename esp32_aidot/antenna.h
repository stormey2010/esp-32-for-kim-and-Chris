// Antenna choice (Seeed XIAO ESP32C6 only): the built-in antenna, or one clipped on the U.FL socket.
//
// The board can't sense whether something is plugged into the socket. So "Automatic" listens for the
// home Wi-Fi through each antenna at every start and uses the external one only if it's clearly
// stronger (an empty socket is roughly 15 dB weaker than the built-in antenna).
// Zigbee uses the same radio, so the choice applies to the remote too.
#pragma once

#include <Arduino.h>

#if defined(ARDUINO_XIAO_ESP32C6)
#define HAS_ANTENNA_SWITCH 1
#else
#define HAS_ANTENNA_SWITCH 0
#endif

#if HAS_ANTENNA_SWITCH

#include <Preferences.h>
#include <WiFi.h>

enum AntennaMode : uint8_t { ANT_AUTO = 0, ANT_BUILTIN = 1, ANT_EXTERNAL = 2 };

static const int ANT_NOT_HEARD = -127;
static const int ANT_MARGIN_DB = 5;  // external must beat built-in by this much
static const int ANT_CLEAR_DB = 10;  // a gap this big needs no second look

static uint8_t g_antMode = ANT_AUTO;
static bool g_antExternal = false;      // in use now
static bool g_antLastExternal = false;  // what Automatic picked last (used if the Wi-Fi isn't heard)
static int g_antRssi[2] = {ANT_NOT_HEARD, ANT_NOT_HEARD};  // [built-in, external], last comparison

static void antennaUse(bool external) {
  g_antExternal = external;
  pinMode(WIFI_ENABLE, OUTPUT);
  digitalWrite(WIFI_ENABLE, LOW);  // power the antenna switch
  pinMode(WIFI_ANT_CONFIG, OUTPUT);
  digitalWrite(WIFI_ANT_CONFIG, external ? HIGH : LOW);
  delay(20);
}

static void antennaLoad() {
  Preferences p;
  if (p.begin("antenna", true)) {
    g_antMode = p.getUChar("mode", ANT_AUTO);
    g_antLastExternal = p.getBool("last", false);
    p.end();
  }
  if (g_antMode > ANT_EXTERNAL) g_antMode = ANT_AUTO;
  antennaUse(g_antMode == ANT_EXTERNAL || (g_antMode == ANT_AUTO && g_antLastExternal));
}

static void antennaSetMode(uint8_t mode) {
  if (mode > ANT_EXTERNAL || mode == g_antMode) return;
  g_antMode = mode;
  Preferences p;
  p.begin("antenna", false);
  p.putUChar("mode", mode);
  p.end();
}

// Strongest signal of `ssid` through one antenna.
static int antennaListen(bool external, const String& ssid) {
  antennaUse(external);
  int best = ANT_NOT_HEARD;
  const int n = WiFi.scanNetworks();
  for (int i = 0; i < n; i++) {
    if (WiFi.SSID(i) == ssid) best = max<int>(best, WiFi.RSSI(i));
  }
  WiFi.scanDelete();
  Serial.printf("[antenna] %s: %d networks, home Wi-Fi %d dBm\n", external ? "external" : "built-in", n, best);
  return best;
}

// Call before joining Wi-Fi (station mode on, not connected).
static void antennaChoose(const String& ssid) {
  if (g_antMode != ANT_AUTO) {
    antennaUse(g_antMode == ANT_EXTERNAL);
  } else {
    g_antRssi[0] = g_antRssi[1] = ANT_NOT_HEARD;
    for (int round = 0; round < 2; round++) {
      g_antRssi[0] = max(g_antRssi[0], antennaListen(false, ssid));
      g_antRssi[1] = max(g_antRssi[1], antennaListen(true, ssid));
      if (abs(g_antRssi[1] - g_antRssi[0]) >= ANT_CLEAR_DB) break;
    }
    const bool heard = max(g_antRssi[0], g_antRssi[1]) > ANT_NOT_HEARD;
    const bool external = heard ? g_antRssi[1] >= g_antRssi[0] + ANT_MARGIN_DB : g_antLastExternal;
    antennaUse(external);
    if (external != g_antLastExternal) {
      g_antLastExternal = external;
      Preferences p;
      p.begin("antenna", false);
      p.putBool("last", external);
      p.end();
    }
  }
  Serial.printf("[antenna] using %s (%s)\n", g_antExternal ? "external" : "built-in",
                g_antMode == ANT_AUTO ? "automatic" : "chosen in Settings");
}

static String antennaStatusText() {
  String s = g_antExternal ? F("Using the external antenna") : F("Using the built-in antenna");
  if (WiFi.status() == WL_CONNECTED) s += ", Wi-Fi signal " + String(WiFi.RSSI()) + " dBm";
  if (g_antMode == ANT_AUTO && max(g_antRssi[0], g_antRssi[1]) > ANT_NOT_HEARD) {
    s += F(". Last comparison: built-in ");
    s += g_antRssi[0] > ANT_NOT_HEARD ? String(g_antRssi[0]) + " dBm" : String("no signal");
    s += F(", external ");
    s += g_antRssi[1] > ANT_NOT_HEARD ? String(g_antRssi[1]) + " dBm" : String("no signal");
  }
  return s + ".";
}

static void antennaAddPicker(String& h) {
  static const char* const names[] = {"Automatic (use the stronger one)", "Built-in", "External (U.FL socket)"};
  h += F("<label>Antenna</label><select name=\"ant\">");
  for (int i = 0; i < 3; i++) {
    h += "<option value=\"" + String(i) + (i == g_antMode ? "\" selected>" : "\">") + names[i] + "</option>";
  }
  h += F("</select><p class=\"hint\">");
  h += antennaStatusText();
  h += F(" Unplug the box before clipping an antenna on. Automatic compares them at every start.</p>");
}

#endif  // HAS_ANTENNA_SWITCH
