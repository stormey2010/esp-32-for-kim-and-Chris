// Remote access from anywhere, through a private MQTT broker (e.g. a free HiveMQ Cloud cluster).
//  - The box keeps one outgoing, encrypted connection to the broker (port 8883, certificate checked
//    against the ESP32's built-in CA bundle). Nothing on the home router has to be opened.
//  - It publishes its state (retained) to   aidot/<box id>/state
//    and whether it's online (retained) to  aidot/<box id>/online   ("1" / "0", the "0" is the
//    broker's last-will message, so it flips by itself if the box loses power).
//  - It takes commands from                 aidot/<box id>/set      {"i":"all"|n,"on":0|1,"bri":1-100}
//                                                                   or {"cmd":"update"}
//  - The remote dashboard (docs/index.html, served by GitHub Pages) logs in to the same broker.
// The broker address and login are typed into the box's Settings page and stored only on the box.
// Leave the address empty to switch this off.
#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <esp_crt_bundle.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <mqtt_client.h>

#include "home.h"

#ifndef CLOUD_DASHBOARD_URL
#define CLOUD_DASHBOARD_URL "https://stormey2010.github.io/esp-32-for-kim-and-Chris/"
#endif
// Light on the ESP32: one TLS connection (~35-45 KB of RAM, only while remote access is set up),
// a keep-alive ping every 60 s, and a state message only when something changes (plus a refresh
// every 5 minutes). Commands arrive instantly over the open connection; nothing is polled.
static const uint32_t CLOUD_STATE_EVERY_MS = 5UL * 60 * 1000;  // republish even if nothing changed
static const uint32_t CLOUD_CHECK_EVERY_MS = 1000;            // look for changes this often

struct CloudMsg {
  char data[192];
};

static String g_cloudHost, g_cloudUser, g_cloudPass;
static esp_mqtt_client_handle_t g_mqtt = nullptr;
static QueueHandle_t g_cloudQ = nullptr;
static volatile bool g_cloudConnected = false;
static volatile bool g_cloudJustConnected = false;
static volatile int g_cloudError = 0;  // 0 none, 1 wrong login, 2 can't reach / TLS
static uint32_t g_cloudLastHash = 0;  // fingerprint of the last state sent (0 = none)
static String g_cloudStateTopic;
static uint32_t g_cloudLastPubMs = 0, g_cloudCheckMs = 0;
static String g_cloudSetTopic;  // kept alive for the MQTT task

static String cloudTopic(const char* leaf) {
  return "aidot/" + g_boxId + "/" + leaf;
}

static void cloudLoadSettings() {
  Preferences p;
  p.begin("cloud", true);
  g_cloudHost = p.getString("host", "");
  g_cloudUser = p.getString("user", "");
  g_cloudPass = p.getString("pass", "");
  p.end();
}

static void cloudSaveSettings() {
  Preferences p;
  p.begin("cloud", false);
  p.putString("host", g_cloudHost);
  p.putString("user", g_cloudUser);
  p.putString("pass", g_cloudPass);
  p.end();
}

static bool cloudEnabled() {
  return g_cloudHost.length() > 0;
}

static String cloudStatusText() {
  if (!cloudEnabled()) return "Off";
  if (g_cloudConnected) return "Connected ✓";
  if (g_cloudError == 1) return "Wrong username or password";
  if (g_cloudError == 2) return "Can't reach the server (check the address)";
  return "Connecting…";
}

// Runs in the MQTT client's own task: only flags and the queue are touched here.
static void cloudEvent(void*, esp_event_base_t, int32_t id, void* data) {
  esp_mqtt_event_handle_t e = (esp_mqtt_event_handle_t)data;
  switch ((esp_mqtt_event_id_t)id) {
    case MQTT_EVENT_CONNECTED:
      g_cloudConnected = true;
      g_cloudError = 0;
      g_cloudJustConnected = true;
      break;
    case MQTT_EVENT_DISCONNECTED:
      g_cloudConnected = false;
      break;
    case MQTT_EVENT_DATA:
      if (e->data_len > 0 && e->data_len < (int)sizeof(CloudMsg::data) && e->total_data_len == e->data_len &&
          e->topic_len == (int)g_cloudSetTopic.length() &&
          !memcmp(e->topic, g_cloudSetTopic.c_str(), e->topic_len)) {
        CloudMsg m;
        memcpy(m.data, e->data, e->data_len);
        m.data[e->data_len] = 0;
        xQueueSend(g_cloudQ, &m, 0);
      }
      break;
    case MQTT_EVENT_ERROR:
      if (e->error_handle && e->error_handle->error_type == MQTT_ERROR_TYPE_CONNECTION_REFUSED &&
          (e->error_handle->connect_return_code == MQTT_CONNECTION_REFUSE_BAD_USERNAME ||
           e->error_handle->connect_return_code == MQTT_CONNECTION_REFUSE_NOT_AUTHORIZED)) {
        g_cloudError = 1;
      } else {
        g_cloudError = 2;
      }
      break;
    default:
      break;
  }
}

static void cloudStop() {
  if (!g_mqtt) return;
  esp_mqtt_client_stop(g_mqtt);
  esp_mqtt_client_destroy(g_mqtt);
  g_mqtt = nullptr;
  g_cloudConnected = false;
  g_cloudError = 0;
}

// (Re)connect with the saved settings. Call once Wi-Fi is up.
static void cloudStart() {
  cloudStop();
  if (!cloudEnabled()) return;
  if (!g_cloudQ) g_cloudQ = xQueueCreate(6, sizeof(CloudMsg));
  g_cloudSetTopic = cloudTopic("set");
  g_cloudStateTopic = cloudTopic("state");

  // "abc.s1.eu.hivemq.cloud" -> mqtts://abc.s1.eu.hivemq.cloud:8883. A full address such as
  // wss://mqtt.example.com/mqtt (MQTT over secure WebSockets, e.g. behind a Cloudflare tunnel) or
  // mqtts://host:8883 is used as-is.
  String uri = g_cloudHost;
  if (uri.indexOf("://") < 0) uri = "mqtts://" + uri + (uri.indexOf(':') < 0 ? ":8883" : "");
  const String will = cloudTopic("online");
  const String clientId = "aidot-" + g_boxId;

  esp_mqtt_client_config_t c = {};
  c.broker.address.uri = uri.c_str();
  c.broker.verification.crt_bundle_attach = esp_crt_bundle_attach;
  c.credentials.username = g_cloudUser.c_str();
  c.credentials.client_id = clientId.c_str();
  c.credentials.authentication.password = g_cloudPass.c_str();
  c.session.keepalive = 60;
  c.session.last_will.topic = will.c_str();
  c.session.last_will.msg = "0";
  c.session.last_will.msg_len = 1;
  c.session.last_will.qos = 1;
  c.session.last_will.retain = 1;
  c.network.reconnect_timeout_ms = 15000;
  c.buffer.size = 2048;
  c.task.priority = 1;  // same as the main loop, so a TLS handshake doesn't freeze the knob
  c.task.stack_size = 6144;
  g_mqtt = esp_mqtt_client_init(&c);  // copies the strings
  if (!g_mqtt) {
    g_cloudError = 2;
    return;
  }
  esp_mqtt_client_register_event(g_mqtt, MQTT_EVENT_ANY, cloudEvent, nullptr);
  esp_mqtt_client_start(g_mqtt);
  g_cloudLastHash = 0;
  Serial.printf("[cloud] connecting to %s\n", uri.c_str());
}

// buildState fills in this box's state; handle runs a command from the dashboard.
static void cloudLoop(void (*buildState)(JsonDocument&), void (*handle)(JsonDocument&)) {
  if (!g_mqtt) return;
  if (g_cloudJustConnected) {
    g_cloudJustConnected = false;
    Serial.println("[cloud] connected");
    esp_mqtt_client_subscribe(g_mqtt, g_cloudSetTopic.c_str(), 0);
    esp_mqtt_client_enqueue(g_mqtt, cloudTopic("online").c_str(), "1", 1, 1, 1, true);
    g_cloudLastHash = 0;
  }
  CloudMsg m;
  while (g_cloudQ && xQueueReceive(g_cloudQ, &m, 0) == pdTRUE) {
    JsonDocument d;
    if (!deserializeJson(d, m.data)) handle(d);
    g_cloudCheckMs = 0;  // report the result soon
  }
  const uint32_t now = millis();
  if (!g_cloudConnected || (g_cloudCheckMs && now - g_cloudCheckMs < CLOUD_CHECK_EVERY_MS)) return;
  g_cloudCheckMs = now | 1;
  JsonDocument d;
  buildState(d);
  String s;
  serializeJson(d, s);
  uint32_t h = 2166136261u;  // FNV-1a: compare a fingerprint instead of keeping a copy
  for (size_t i = 0; i < s.length(); i++) h = (h ^ (uint8_t)s[i]) * 16777619u;
  h |= 1;
  if (h == g_cloudLastHash && now - g_cloudLastPubMs < CLOUD_STATE_EVERY_MS) return;
  if (esp_mqtt_client_enqueue(g_mqtt, g_cloudStateTopic.c_str(), s.c_str(), s.length(), 0, 1, true) >= 0) {
    g_cloudLastHash = h;
    g_cloudLastPubMs = now;
  }
}
