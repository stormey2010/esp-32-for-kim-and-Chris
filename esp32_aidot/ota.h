// Firmware updates (OTA).
//  - Automatic: every 5 minutes one box per home asks GitHub for the latest Release of this repo
//    (see home.h; the other boxes in the home are told by it, and check themselves every 6 hours
//    as a backup). If it is newer than the running firmware and has a .bin for this board, it is
//    installed once the knob and remote have been idle for a minute, then the box restarts.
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

static const uint32_t OTA_CHECK_EVERY_MS = 5UL * 60 * 1000;        // the box that checks for the home
static const uint32_t OTA_BACKUP_CHECK_MS = 6UL * 3600 * 1000;     // the other boxes
static const uint32_t OTA_RETRY_MS = 15UL * 60 * 1000;             // after a failed check
static const uint32_t OTA_FIRST_CHECK_MS = 60UL * 1000;            // after boot
static const uint32_t OTA_IDLE_MS = 60UL * 1000;                   // knob/remote unused this long
static const uint32_t OTA_BUSY_MS = 30UL * 1000;                   // don't even check while in use
static const uint32_t OTA_MARK_GOOD_MS = 60000;

static bool g_otaAuto = true;
// A release that was installed but didn't start (the bootloader went back to the old firmware) is
// remembered and never installed automatically again, so a broken release can't loop forever.
static String g_otaTrying;  // release being installed / on probation ("" = none)
static String g_otaBad;     // release that failed to start here
static String g_otaLatest;      // newest release tag seen on GitHub
static String g_otaLatestUrl;   // its .bin for this board ("" = none)
static String g_otaStatus = "not checked yet";
static uint32_t g_otaCheckAt = OTA_FIRST_CHECK_MS;  // a check asked for (0 = none)
static uint32_t g_otaLastCheckMs = 0;              // 0 = never
static bool g_otaLastCheckOk = false;
static bool (*g_otaIsChecker)() = nullptr;  // home.h: is this the box that checks for the home?
static void (*g_otaAnnounce)() = nullptr;   // home.h: tell the other boxes what we found
static bool g_otaInstallNow = false;  // set by the web page, run from loop()
static bool g_otaMarkedGood = false;
static uint32_t g_otaRetryAt = 0;  // after a failed automatic install, wait before trying again
static uint32_t (*g_otaLastUseMs)() = nullptr;  // when the knob/remote was last used
static void (*g_otaBeforeInstall)() = nullptr;   // free memory first (stops remote access)
static void (*g_otaAfterFailedInstall)() = nullptr;  // ...and bring it back if the install fails
static const uint32_t OTA_MIN_HEAP_BLOCK = 40000;  // a TLS connection needs about this much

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
  if (ESP.getMaxAllocHeap() < OTA_MIN_HEAP_BLOCK) {  // try again later rather than run out of memory
    g_otaStatus = "check skipped: memory busy, will retry";
    return false;
  }
  WiFiClientSecure tls;
  tls.useBuiltinCACertBundle();  // check GitHub's certificate (same CA list as remote access)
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
  if (code == 403 || code == 429) {  // GitHub's limit for this home's internet address
    g_otaStatus = "GitHub says too many checks from this internet address; will retry in 15 min";
    http.end();
    return false;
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
  // Read the whole reply first (about 9 KB). Parsing straight from the connection gave up whenever
  // the data paused for a second ("IncompleteInput"); getString() waits up to the 15 s timeout and
  // also copes with chunked replies.
  if (http.getSize() > 65536) {
    g_otaStatus = "GitHub reply too large";
    http.end();
    return false;
  }
  const String body = http.getString();
  http.end();
  JsonDocument d;
  DeserializationError err = deserializeJson(d, body, DeserializationOption::Filter(filter));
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
  else if (otaUpdateAvailable() && g_otaLatest == g_otaBad)
    g_otaStatus = g_otaLatest + " failed to start on this box, so it's skipped (Install now retries it)";
  else if (otaUpdateAvailable()) g_otaStatus = "update available: " + g_otaLatest;
  else g_otaStatus = "up to date";
  Serial.printf("[ota] running %s, latest %s: %s\n", FW_VERSION, g_otaLatest.c_str(), g_otaStatus.c_str());
  return true;
}

// Check now, and tell the other boxes if there's a release they may not know about yet.
static bool otaRunCheck() {
  const String before = g_otaLatest;
  g_otaLastCheckOk = otaCheck();
  g_otaLastCheckMs = millis() | 1;
  g_otaCheckAt = 0;
  if (g_otaLastCheckOk && g_otaLatest != before && g_otaAnnounce) g_otaAnnounce();
  return g_otaLastCheckOk;
}

// Another box in the home says `tag` is out. If that's news to us, check GitHub soon
// (each board needs its own file from the release).
static String g_otaPeerTag;  // last release a peer told us about that we went to look for
static void otaPeerKnowsRelease(const String& tag) {
  if (!tag.length() || !otaIsNewer(tag, g_otaLatest.length() ? g_otaLatest : String(FW_VERSION))) return;
  // Look once per tag. If GitHub doesn't show it (e.g. the release was deleted but another box
  // still remembers it), don't ask again on every hello: GitHub allows a home only 60 checks an hour.
  if (tag == g_otaPeerTag) return;
  g_otaPeerTag = tag;
  const uint32_t now = millis();
  uint32_t at = now;  // at most one check a minute, however many hellos arrive
  if (g_otaLastCheckMs && now - g_otaLastCheckMs < 60000) at = g_otaLastCheckMs + 60000;
  if (!g_otaCheckAt || (int32_t)(g_otaCheckAt - at) > 0) g_otaCheckAt = at | 1;
}

// Download and flash a firmware file. Restarts on success; returns only on failure.
static void otaInstallFile(const String& url);
static void otaInstall(const String& url) {
  Serial.printf("[ota] installing %s\n", url.c_str());
  if (g_otaBeforeInstall) g_otaBeforeInstall();
  otaInstallFile(url);
  if (g_otaAfterFailedInstall) g_otaAfterFailedInstall();  // only reached if it failed
}

static void otaInstallFile(const String& url) {
  g_otaStatus = "downloading " + g_otaLatest + "…";
  WiFiClientSecure tls;
  tls.useBuiltinCACertBundle();  // only firmware really served by GitHub gets installed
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
  {
    Preferences p;  // remember what we're trying, to spot a rollback at the next start
    p.begin("ota", false);
    p.putString("try", g_otaLatest);
    p.end();
  }
  Serial.println("[ota] installed, restarting");
  delay(200);
  ESP.restart();
}

static void otaBegin(uint32_t (*lastUseMs)()) {
  {
    Preferences p;
    p.begin("ota", false);
    g_otaTrying = p.getString("try", "");
    g_otaBad = p.getString("bad", "");
    if (g_otaTrying.length() && g_otaTrying != FW_VERSION) {  // it was installed but we're not running it
      g_otaBad = g_otaTrying;
      g_otaTrying = "";
      p.putString("bad", g_otaBad);
      p.remove("try");
      Serial.printf("[ota] %s didn't start, went back to %s; it won't be installed automatically\n",
                    g_otaBad.c_str(), FW_VERSION);
    }
    p.end();
  }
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
      Preferences p;
      p.begin("ota", false);
      p.remove("try");
      p.end();
      g_otaTrying = "";
      Serial.println("[ota] new firmware runs fine, keeping it");
    }
  }
  if (!online) return;
  if (g_otaInstallNow) {  // "Install now" / "Update all"
    g_otaInstallNow = false;
    if (!g_otaLatestUrl.length()) otaRunCheck();
    if (otaUpdateAvailable()) otaInstall(g_otaLatestUrl);
    else if (g_otaLastCheckOk) g_otaStatus = "already up to date";
    return;
  }
  const uint32_t last = g_otaLastUseMs ? g_otaLastUseMs() : 0;
  const bool checker = !g_otaIsChecker || g_otaIsChecker();
  const uint32_t every = !g_otaLastCheckOk ? OTA_RETRY_MS : checker ? OTA_CHECK_EVERY_MS : OTA_BACKUP_CHECK_MS;
  const bool due = (g_otaCheckAt && (int32_t)(now - g_otaCheckAt) >= 0) ||
                   (g_otaLastCheckMs && now - g_otaLastCheckMs >= every);
  // A GitHub check pauses the box for a second or two, so not while someone is turning the knob.
  if (due && (!last || now - last > OTA_BUSY_MS)) otaRunCheck();

  // Auto-install release builds only (a "dev" build was flashed by hand on purpose), and only
  // when nobody has touched the knob or remote for a minute.
  if (g_otaAuto && String(FW_VERSION) != "dev" && otaUpdateAvailable() && g_otaMarkedGood &&
      g_otaLatest != g_otaBad &&
      (!g_otaRetryAt || (int32_t)(now - g_otaRetryAt) >= 0)) {
    if (!last || now - last > OTA_IDLE_MS) {
      g_otaRetryAt = now + 3600000UL;  // only reached if the install fails
      otaInstall(g_otaLatestUrl);
    }
  }
}
