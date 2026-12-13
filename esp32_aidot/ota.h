// Firmware updates (OTA).
//  - Automatic: once a day the ESP32 asks GitHub for the latest Release of this repo. If it is
//    newer than the running firmware and has a .bin for this board, it installs it once the knob
//    and remote have been idle for 5 minutes, then restarts.
//  - Manual: the Update page can check/install now, or take a .bin uploaded from the browser.
//  - Safety: a new firmware has to run for 60 s before it is marked good. If it crashes or
//    restarts before that, the bootloader goes back to the previous firmware by itself.
// Releases are built by .github/workflows/release.yml when a tag like v1.2.0 is pushed.
#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <Update.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_ota_ops.h>
#if __has_include(<esp_random.h>)
#include <esp_random.h>
#endif
#include <esp_task_wdt.h>

#ifndef FW_VERSION
#define FW_VERSION "dev"  // local builds; release builds get the tag, e.g. "v1.2.0"
#endif
#ifndef FW_REPO
#define FW_REPO "stormey2010/esp-32-for-kim-and-Chris"
#endif
// Which release file this board installs: firmware-<FW_ENV>.bin
#ifndef FW_ENV
#if defined(ARDUINO_XIAO_ESP32C6)
#define FW_ENV "xiao-esp32c6"
#elif defined(CONFIG_IDF_TARGET_ESP32S3)
#define FW_ENV "esp32-s3"
#elif defined(CONFIG_IDF_TARGET_ESP32C3)
#define FW_ENV "esp32-c3"
#else
#define FW_ENV "esp32dev"
#endif
#endif

static const uint32_t OTA_CHECK_EVERY_MS = 24UL * 3600 * 1000;
static const uint32_t OTA_FIRST_CHECK_MS = 2UL * 60 * 1000;  // after boot
static const uint32_t OTA_IDLE_MS = 5UL * 60 * 1000;         // knob/remote unused this long
static const uint32_t OTA_MARK_GOOD_MS = 60000;

static bool g_otaAuto = true;
static String g_otaLatest;      // newest release tag seen on GitHub
static String g_otaLatestUrl;   // its .bin for this board ("" = none)
static String g_otaStatus = "not checked yet";
static uint32_t g_otaNextCheckMs = OTA_FIRST_CHECK_MS;
static bool g_otaInstallNow = false;  // set by the web page, run from loop()
static bool g_otaMarkedGood = false;
static uint32_t g_otaRetryAt = 0;  // after a failed automatic install, wait before trying again
static uint32_t (*g_otaLastUseMs)() = nullptr;  // when the knob/remote was last used

// Keep a freshly installed firmware "on probation" until otaLoop() marks it good.
extern "C" bool verifyRollbackLater() {
  return true;
}

static void otaLoadSettings() {
  Preferences p;
  p.begin("ota", true);
  g_otaAuto = p.getBool("auto", true);
  p.end();
}

static void otaSaveSettings() {
  Preferences p;
  p.begin("ota", false);
  p.putBool("auto", g_otaAuto);
  p.end();
}

// "v1.10.2" > "v1.9.0". Anything that isn't a version (e.g. "dev") counts as 0.0.0.
static bool otaIsNewer(const String& a, const String& b) {
  int va[3] = {0, 0, 0}, vb[3] = {0, 0, 0};
  sscanf(a.c_str() + (a.startsWith("v") ? 1 : 0), "%d.%d.%d", &va[0], &va[1], &va[2]);
  sscanf(b.c_str() + (b.startsWith("v") ? 1 : 0), "%d.%d.%d", &vb[0], &vb[1], &vb[2]);
  for (int i = 0; i < 3; i++)
    if (va[i] != vb[i]) return va[i] > vb[i];
  return false;
}

static bool otaUpdateAvailable() {
  return g_otaLatestUrl.length() && (String(FW_VERSION) == "dev" || otaIsNewer(g_otaLatest, FW_VERSION));
}

// Ask GitHub for the latest release. Returns true if the check worked.
static bool otaCheck() {
  if (WiFi.status() != WL_CONNECTED) return false;
  WiFiClientSecure tls;
  tls.setInsecure();  // no CA store on the ESP32 (same as the AiDot cloud login)
  HTTPClient http;
  http.setTimeout(15000);
  if (!http.begin(tls, "https://api.github.com/repos/" FW_REPO "/releases/latest")) return false;
  http.setUserAgent("esp32-aidot-ota");
  http.addHeader("Accept", "application/vnd.github+json");
  const int code = http.GET();
  if (code == 404) {
    g_otaStatus = "no releases published yet";
    http.end();
    return true;
  }
  if (code != 200) {
    g_otaStatus = "GitHub check failed (HTTP " + String(code) + ")";
    http.end();
    return false;
  }
  JsonDocument filter;
  filter["tag_name"] = true;
  filter["assets"][0]["name"] = true;
  filter["assets"][0]["browser_download_url"] = true;
  JsonDocument d;
  DeserializationError err = deserializeJson(d, http.getStream(), DeserializationOption::Filter(filter));
  http.end();
  if (err) {
    g_otaStatus = String("GitHub reply unreadable: ") + err.c_str();
    return false;
  }
  g_otaLatest = d["tag_name"] | "";
  g_otaLatestUrl = "";
  for (JsonObjectConst a : d["assets"].as<JsonArrayConst>()) {
    if (String(a["name"] | "") == "firmware-" FW_ENV ".bin") g_otaLatestUrl = a["browser_download_url"] | "";
  }
  if (!g_otaLatestUrl.length()) g_otaStatus = "latest release " + g_otaLatest + " has no file for this board";
  else if (otaUpdateAvailable()) g_otaStatus = "update available: " + g_otaLatest;
  else g_otaStatus = "up to date";
  Serial.printf("[ota] running %s, latest %s: %s\n", FW_VERSION, g_otaLatest.c_str(), g_otaStatus.c_str());
  return true;
}

// Download and flash a firmware file. Restarts on success; returns only on failure.
static void otaInstall(const String& url) {
  Serial.printf("[ota] installing %s\n", url.c_str());
  g_otaStatus = "downloading " + g_otaLatest + "…";
  WiFiClientSecure tls;
  tls.setInsecure();
  HTTPClient http;
  http.setTimeout(20000);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);  // GitHub redirects to its file CDN
  if (!http.begin(tls, url)) {
    g_otaStatus = "download failed";
    return;
  }
  http.setUserAgent("esp32-aidot-ota");
  const int code = http.GET();
  const int len = http.getSize();
  if (code != 200 || len <= 0) {
    g_otaStatus = "download failed (HTTP " + String(code) + ")";
    http.end();
    return;
  }
  if (!Update.begin(len)) {
    g_otaStatus = String("can't install: ") + Update.errorString();
    http.end();
    return;
  }
  WiFiClient* s = http.getStreamPtr();
  uint8_t buf[2048];
  int done = 0;
  uint32_t lastData = millis();
  while (done < len && millis() - lastData < 20000) {
    esp_task_wdt_reset();
    const int avail = s->available();
    if (avail <= 0) {
      if (!http.connected()) break;
      delay(5);
      continue;
    }
    const int n = s->readBytes(buf, min(avail, (int)sizeof(buf)));
    if (n <= 0) continue;
    if (Update.write(buf, n) != (size_t)n) break;
    done += n;
    lastData = millis();
  }
  http.end();
  if (done != len || !Update.end(true)) {
    g_otaStatus = String("install failed: ") + (done != len ? "download cut off" : Update.errorString());
    Update.abort();
    Serial.println("[ota] " + g_otaStatus);
    return;
  }
  Serial.println("[ota] installed, restarting");
  delay(200);
  ESP.restart();
}

static void otaBegin(uint32_t (*lastUseMs)()) {
  g_otaLastUseMs = lastUseMs;
  otaLoadSettings();
  Serial.printf("[ota] firmware %s (%s)\n", FW_VERSION, FW_ENV);
}

static void otaLoop(bool online) {
  const uint32_t now = millis();
  if (!g_otaMarkedGood && now > OTA_MARK_GOOD_MS) {
    g_otaMarkedGood = true;
    esp_ota_img_states_t st;
    if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &st) == ESP_OK &&
        st == ESP_OTA_IMG_PENDING_VERIFY) {
      esp_ota_mark_app_valid_cancel_rollback();
      Serial.println("[ota] new firmware runs fine, keeping it");
    }
  }
  if (!online) return;
  if (g_otaInstallNow) {
    g_otaInstallNow = false;
    if (g_otaLatestUrl.length() || otaCheck()) {
      if (g_otaLatestUrl.length()) otaInstall(g_otaLatestUrl);
    }
    return;
  }
  if ((int32_t)(now - g_otaNextCheckMs) >= 0) {
    // Daily, with a little jitter so several ESP32s don't all ask at once.
    g_otaNextCheckMs = now + (otaCheck() ? OTA_CHECK_EVERY_MS : 3600000UL) + (esp_random() % 600000);
  }
  // Auto-install release builds only (a "dev" build was flashed by hand on purpose), and only
  // when nobody has touched the knob or remote for a while.
  if (g_otaAuto && String(FW_VERSION) != "dev" && otaUpdateAvailable() && g_otaMarkedGood &&
      (int32_t)(now - g_otaRetryAt) >= 0) {
    const uint32_t last = g_otaLastUseMs ? g_otaLastUseMs() : 0;
    if (!last || now - last > OTA_IDLE_MS) {
      g_otaRetryAt = now + 3600000UL;  // only reached if the install fails
      otaInstall(g_otaLatestUrl);
    }
  }
}
