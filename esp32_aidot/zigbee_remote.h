// Zigbee receiver for Tuya / MOES wireless scene remotes (TS0043 3-button; TS0041/42/44 work too).
// ---------------------------------------------------------------------------------------------
// Only built on chips with a Zigbee radio (ESP32-C6 / H2 / C5) when Zigbee mode ZCZR is selected
// (PlatformIO env "xiao-esp32c6", or Arduino IDE: Tools > Zigbee mode > "Zigbee ZCZR").
//
// This is a stripped-down C++ port of just the parts of Home Assistant's ZHA integration and
// zha-quirks (zhaquirks/tuya/ts0043.py + TuyaSmartRemoteOnOffCluster) the remote needs:
//
//   1. The ESP32 runs its own small Zigbee network as the coordinator (no hub needed).
//      "Pair remote" opens it for joining. The network is saved in flash (zb_storage).
//   2. When a remote joins it gets the "Tuya magic spell": a read of Basic-cluster attributes
//      0x0004, 0x0000, 0x0001, 0x0005, 0x0007, 0xFFFE (zha-quirks BaseEnchantedDevice). We
//      also write On/Off attribute 0x8004 = 1 ("event" mode), like Zigbee2MQTT does.
//   3. A button press arrives as Tuya command 0xFD on the On/Off cluster (0x0006):
//        source endpoint = button number (1, 2, 3)   payload[0] = 0 single, 1 double, 2 hold
//      We answer with a ZCL Default Response so the remote doesn't resend, and drop repeats
//      with the same sequence number (same as TuyaSmartRemoteOnOffCluster.handle_cluster_request).
//
// We talk to the Zigbee SDK directly (not the Arduino "Zigbee" library) so we can see raw frames.
// Everything here runs in the Zigbee task. Presses are passed to the main loop through a queue.
#pragma once

#include <Arduino.h>

#if defined(ZIGBEE_MODE_ZCZR) && defined(CONFIG_ZB_ENABLED) && defined(CONFIG_SOC_IEEE802154_SUPPORTED)
#define HAS_ZIGBEE_REMOTE 1
#else
#define HAS_ZIGBEE_REMOTE 0
#endif

#if HAS_ZIGBEE_REMOTE

#include <Preferences.h>
#include <esp_coexist.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#include "aps/esp_zigbee_aps.h"
#include "esp_zigbee_core.h"
#include "ha/esp_zigbee_ha_standard.h"
#include "nwk/esp_zigbee_nwk.h"
#include "zdo/esp_zigbee_zdo_common.h"

static const uint8_t ZB_LOCAL_EP = 1;
static const uint16_t ZB_PROFILE_HA = 0x0104;
static const uint16_t ZB_CLUSTER_BASIC = 0x0000;
static const uint16_t ZB_CLUSTER_POWER = 0x0001;
static const uint16_t ZB_CLUSTER_ONOFF = 0x0006;
static const uint8_t TUYA_CMD_PRESS = 0xFD;  // TuyaSmartRemoteOnOffCluster "press_type"
// Zigbee channels 15, 20 and 25 sit between Wi-Fi channels 1, 6 and 11. The coordinator picks
// the quietest of them when it first creates the network.
static const uint32_t ZB_CHANNEL_MASK = (1UL << 15) | (1UL << 20) | (1UL << 25);
static const uint8_t ZB_PAIR_SECONDS = 180;

enum ZbEventType : uint8_t { ZB_EV_PRESS = 1, ZB_EV_JOINED, ZB_EV_LEFT, ZB_EV_INFO, ZB_EV_BATTERY };
enum ZbPress : uint8_t { ZB_SINGLE = 0, ZB_DOUBLE = 1, ZB_HOLD = 2 };

struct ZbEvent {
  uint8_t type;
  uint8_t button;  // 1..4 (= endpoint)
  uint8_t press;   // ZbPress; ZB_EV_BATTERY: percent 0..100
  uint16_t shortAddr;
  uint8_t ieee[8];
  char text[48];  // ZB_EV_INFO: "manufacturer|model"
};

static QueueHandle_t g_zbQueue = nullptr;
static volatile bool g_zbUp = false;
static volatile uint8_t g_zbChannel = 0;
static volatile uint16_t g_zbPanId = 0;
static volatile uint32_t g_zbJoinUntilMs = 0;  // network open for pairing until this millis()
static bool g_zbOpenOnStart = false;
static uint8_t g_zbTsn = 1;

static void zbPost(const ZbEvent& e) {
  if (g_zbQueue) xQueueSend(g_zbQueue, &e, 0);
}

static void zbIeeeFromShort(uint16_t shortAddr, uint8_t* ieee) {
  memset(ieee, 0, 8);
  esp_zb_ieee_address_by_short(shortAddr, ieee);
}

static String zbIeeeToString(const uint8_t* ieee) {
  char b[17];
  snprintf(b, sizeof(b), "%02x%02x%02x%02x%02x%02x%02x%02x", ieee[7], ieee[6], ieee[5], ieee[4],
           ieee[3], ieee[2], ieee[1], ieee[0]);
  return b;
}

// Send a raw ZCL frame (Zigbee task only, or hold esp_zb_lock).
static void zbSendZcl(uint16_t dst, uint8_t dstEp, uint16_t cluster, uint8_t* zcl, uint8_t len) {
  esp_zb_apsde_data_req_t r = {};
  r.dst_addr_mode = ESP_ZB_APS_ADDR_MODE_16_ENDP_PRESENT;
  r.dst_addr.addr_short = dst;
  r.dst_endpoint = dstEp;
  r.profile_id = ZB_PROFILE_HA;
  r.cluster_id = cluster;
  r.src_endpoint = ZB_LOCAL_EP;
  r.asdu_length = len;
  r.asdu = zcl;
  r.tx_options = ESP_ZB_APSDE_TX_OPT_ACK_TX;
  r.radius = 0;  // stack default
  esp_err_t err = esp_zb_aps_data_request(&r);
  if (err != ESP_OK) Serial.printf("[zigbee] send to 0x%04x failed: %s\n", dst, esp_err_to_name(err));
}

// What ZHA does when a Tuya remote joins (see header comment).
static void zbConfigureRemote(uint16_t shortAddr) {
  uint8_t spell[] = {0x00, g_zbTsn++, 0x00,  // global, client->server, Read Attributes
                     0x04, 0x00, 0x00, 0x00, 0x01, 0x00, 0x05, 0x00, 0x07, 0x00, 0xFE, 0xFF};
  zbSendZcl(shortAddr, 1, ZB_CLUSTER_BASIC, spell, sizeof(spell));
  uint8_t mode[] = {0x00, g_zbTsn++, 0x02,  // Write Attributes
                    0x04, 0x80, 0x30, 0x01};  // 0x8004 (switch_mode), enum8, 1 = Event
  zbSendZcl(shortAddr, 1, ZB_CLUSTER_ONOFF, mode, sizeof(mode));
  Serial.printf("[zigbee] sent Tuya setup to 0x%04x\n", shortAddr);
}

static void zbSendDefaultResponse(const esp_zb_apsde_data_ind_t& ind, uint8_t fc, uint16_t manuf,
                                  uint8_t tsn, uint8_t cmd) {
  uint8_t f[8];
  uint8_t n = 0;
  const bool hasManuf = fc & 0x04;
  // global frame, opposite direction to the request, no default response to the response
  f[n++] = 0x10 | (hasManuf ? 0x04 : 0x00) | ((fc & 0x08) ? 0x00 : 0x08);
  if (hasManuf) {
    f[n++] = manuf & 0xFF;
    f[n++] = manuf >> 8;
  }
  f[n++] = tsn;
  f[n++] = 0x0B;  // Default Response
  f[n++] = cmd;
  f[n++] = 0x00;  // SUCCESS
  zbSendZcl(ind.src_short_addr, ind.src_endpoint, ind.cluster_id, f, n);
}

// Read Attributes Response from the Basic cluster: grab manufacturer name and model for the UI.
static void zbParseBasicReadResponse(const esp_zb_apsde_data_ind_t& ind, const uint8_t* p, int len) {
  String manuf, model;
  int i = 0;
  while (i + 3 <= len) {
    const uint16_t attr = p[i] | (p[i + 1] << 8);
    const uint8_t status = p[i + 2];
    i += 3;
    if (status != 0) continue;
    if (i >= len) break;
    const uint8_t type = p[i++];
    if (type == 0x42) {  // character string
      if (i >= len) break;
      const uint8_t slen = p[i++];
      if (i + slen > len) break;
      String s;
      for (int k = 0; k < slen; k++) s += (char)p[i + k];
      i += slen;
      if (attr == 0x0004) manuf = s;
      if (attr == 0x0005) model = s;
    } else if (type == 0x20 || type == 0x30 || type == 0x18 || type == 0x08 || type == 0x10) {
      i += 1;  // uint8 / enum8 / bitmap8 / data8 / bool
    } else if (type == 0x21 || type == 0x31 || type == 0x19 || type == 0x09) {
      i += 2;
    } else {
      break;  // a type we don't need: stop parsing
    }
  }
  if (!manuf.length() && !model.length()) return;
  ZbEvent e = {};
  e.type = ZB_EV_INFO;
  e.shortAddr = ind.src_short_addr;
  zbIeeeFromShort(ind.src_short_addr, e.ieee);
  snprintf(e.text, sizeof(e.text), "%s|%s", manuf.c_str(), model.c_str());
  zbPost(e);
}

// Battery: the remote reports Power Configuration attributes 0x0020 (voltage, 100 mV) and
// 0x0021 (percent x2) on its own now and then; that's all Home Assistant/ZHA uses (its
// TuyaNoBindPowerConfigurationCluster never binds or sets up reporting, to save the battery).
// We also ask once per remote per boot, right after a press while it's awake.
static void zbParseBattery(const esp_zb_apsde_data_ind_t& ind, const uint8_t* p, int len, bool isReport) {
  int i = 0;
  while (i + 3 <= len) {
    const uint16_t attr = p[i] | (p[i + 1] << 8);
    i += 2;
    if (!isReport && p[i++] != 0) continue;  // read response: status, skip failures
    if (i + 2 > len) break;
    const uint8_t type = p[i++];
    if (type != 0x20) break;  // both attributes are uint8
    const uint8_t v = p[i++];
    if (attr == 0x0021 && v <= 200) {
      ZbEvent e = {};
      e.type = ZB_EV_BATTERY;
      e.press = (v + 1) / 2;
      e.shortAddr = ind.src_short_addr;
      zbIeeeFromShort(ind.src_short_addr, e.ieee);
      zbPost(e);
    }
  }
}

static void zbAskBattery(uint16_t shortAddr) {
  static uint16_t asked[4] = {0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF};
  static uint8_t next = 0;
  for (uint16_t a : asked)
    if (a == shortAddr) return;
  asked[next++ % 4] = shortAddr;
  uint8_t rd[] = {0x00, g_zbTsn++, 0x00, 0x21, 0x00};  // Read Attributes 0x0021
  zbSendZcl(shortAddr, 1, ZB_CLUSTER_POWER, rd, sizeof(rd));
}

// Every incoming APS data frame passes through here first. Return true = we handled it.
static bool zbApsIndication(esp_zb_apsde_data_ind_t ind) {
  if (ind.status != 0 || ind.profile_id != ZB_PROFILE_HA || ind.asdu_length < 3) return false;
  const uint8_t* a = ind.asdu;
  const int len = ind.asdu_length;
  const uint8_t fc = a[0];
  int i = 1;
  uint16_t manuf = 0;
  if (fc & 0x04) {
    if (len < 5) return false;
    manuf = a[1] | (a[2] << 8);
    i = 3;
  }
  const uint8_t tsn = a[i];
  const uint8_t cmd = a[i + 1];
  const uint8_t* payload = a + i + 2;
  const int plen = len - i - 2;
  const bool clusterCmd = (fc & 0x03) == 0x01;

  if (ind.cluster_id == ZB_CLUSTER_BASIC && !clusterCmd && cmd == 0x01) {
    zbParseBasicReadResponse(ind, payload, plen);
    return false;  // let the stack see it too
  }
  if (ind.cluster_id == ZB_CLUSTER_POWER && !clusterCmd && (cmd == 0x01 || cmd == 0x0A)) {
    zbParseBattery(ind, payload, plen, cmd == 0x0A);
    return false;  // the stack sends the default response
  }
  if (ind.cluster_id != ZB_CLUSTER_ONOFF || !clusterCmd) return false;

  int press = -1;
  if (cmd == TUYA_CMD_PRESS && plen >= 1) press = payload[0];      // event mode: 0/1/2
  else if (cmd <= 0x02) press = ZB_SINGLE;                         // command mode: off/on/toggle
  if (press < 0 || press > 2) return false;

  if (!(fc & 0x10)) zbSendDefaultResponse(ind, fc, manuf, tsn, cmd);

  // Drop resends of the same frame (same device, button and sequence number).
  static uint16_t lastAddr = 0xFFFF;
  static uint8_t lastEp = 0, lastTsn = 0;
  static uint32_t lastMs = 0;
  const uint32_t now = millis();
  if (ind.src_short_addr == lastAddr && ind.src_endpoint == lastEp && tsn == lastTsn &&
      now - lastMs < 5000) {
    return true;
  }
  lastAddr = ind.src_short_addr;
  lastEp = ind.src_endpoint;
  lastTsn = tsn;
  lastMs = now;

  ZbEvent e = {};
  e.type = ZB_EV_PRESS;
  e.button = ind.src_endpoint;
  e.press = press;
  e.shortAddr = ind.src_short_addr;
  zbIeeeFromShort(ind.src_short_addr, e.ieee);
  zbPost(e);
  zbAskBattery(ind.src_short_addr);
  return true;
}

static void zbNetworkUp() {
  g_zbUp = true;
  g_zbChannel = esp_zb_get_current_channel();
  g_zbPanId = esp_zb_get_pan_id();
  Serial.printf("[zigbee] network up: channel %u, PAN 0x%04x\n", g_zbChannel, g_zbPanId);
}

static void zbCommission(uint8_t mode) {
  esp_zb_bdb_start_top_level_commissioning(mode);
}

extern "C" void esp_zb_app_signal_handler(esp_zb_app_signal_t* s) {
  uint32_t* p = s->p_app_signal;
  const esp_err_t err = s->esp_err_status;
  switch ((esp_zb_app_signal_type_t)*p) {
    case ESP_ZB_ZDO_SIGNAL_SKIP_STARTUP:
      zbCommission(ESP_ZB_BDB_MODE_INITIALIZATION);
      break;
    case ESP_ZB_BDB_SIGNAL_DEVICE_FIRST_START:
    case ESP_ZB_BDB_SIGNAL_DEVICE_REBOOT:
      if (err != ESP_OK) {
        Serial.printf("[zigbee] start failed (%s), retrying\n", esp_err_to_name(err));
        esp_zb_scheduler_alarm(zbCommission, ESP_ZB_BDB_MODE_INITIALIZATION, 1000);
      } else if (esp_zb_bdb_is_factory_new()) {
        Serial.println("[zigbee] creating a new Zigbee network");
        zbCommission(ESP_ZB_BDB_MODE_NETWORK_FORMATION);
      } else {
        zbNetworkUp();
        if (g_zbOpenOnStart) esp_zb_bdb_open_network(ZB_PAIR_SECONDS);
      }
      break;
    case ESP_ZB_BDB_SIGNAL_FORMATION:
      if (err == ESP_OK) {
        zbNetworkUp();
        if (g_zbOpenOnStart) esp_zb_bdb_open_network(ZB_PAIR_SECONDS);
      } else {
        Serial.printf("[zigbee] network creation failed (%s), retrying\n", esp_err_to_name(err));
        esp_zb_scheduler_alarm(zbCommission, ESP_ZB_BDB_MODE_NETWORK_FORMATION, 1000);
      }
      break;
    case ESP_ZB_NWK_SIGNAL_PERMIT_JOIN_STATUS:
      if (err == ESP_OK) {
        const uint8_t secs = *(uint8_t*)esp_zb_app_signal_get_params(p);
        g_zbJoinUntilMs = secs ? (millis() + secs * 1000UL) | 1 : 0;
        Serial.printf(secs ? "[zigbee] pairing open for %u s\n" : "[zigbee] pairing closed\n", secs);
      }
      break;
    case ESP_ZB_ZDO_SIGNAL_DEVICE_ANNCE: {
      auto* a = (esp_zb_zdo_signal_device_annce_params_t*)esp_zb_app_signal_get_params(p);
      Serial.printf("[zigbee] device joined: 0x%04x %s\n", a->device_short_addr,
                    zbIeeeToString(a->ieee_addr).c_str());
      zbConfigureRemote(a->device_short_addr);
      ZbEvent e = {};
      e.type = ZB_EV_JOINED;
      e.shortAddr = a->device_short_addr;
      memcpy(e.ieee, a->ieee_addr, 8);
      zbPost(e);
      break;
    }
    case ESP_ZB_ZDO_SIGNAL_LEAVE_INDICATION: {
      auto* l = (esp_zb_zdo_signal_leave_indication_params_t*)esp_zb_app_signal_get_params(p);
      if (l->rejoin) break;
      ZbEvent e = {};
      e.type = ZB_EV_LEFT;
      e.shortAddr = l->short_addr;
      memcpy(e.ieee, l->device_addr, 8);
      zbPost(e);
      break;
    }
    default:
      break;
  }
}

static void zbTask(void*) {
  esp_zb_start(false);
  esp_zb_stack_main_loop();
  vTaskDelete(nullptr);
}

// Call once Wi-Fi is up. openForPairing: open the network for 3 min at start (no remote yet).
static void zigbeeBegin(bool openForPairing) {
  bool wipe;
  {
    Preferences p;
    p.begin("zb", false);
    wipe = p.getBool("wipe", false);
    if (wipe) p.remove("wipe");
    p.end();
  }
  g_zbOpenOnStart = openForPairing || wipe;
  g_zbQueue = xQueueCreate(16, sizeof(ZbEvent));

  esp_coex_wifi_i154_enable();  // share the 2.4 GHz radio between Wi-Fi and Zigbee

  esp_zb_platform_config_t pc = {};
  pc.radio_config.radio_mode = ZB_RADIO_MODE_NATIVE;
  pc.host_config.host_connection_mode = ZB_HOST_CONNECTION_MODE_NONE;
  ESP_ERROR_CHECK(esp_zb_platform_config(&pc));

  esp_zb_cfg_t cfg = {};
  cfg.esp_zb_role = ESP_ZB_DEVICE_TYPE_COORDINATOR;
  cfg.install_code_policy = false;
  cfg.nwk_cfg.zczr_cfg.max_children = 16;
  esp_zb_init(&cfg);

  // One endpoint that looks like a plain on/off switch controller.
  esp_zb_on_off_switch_cfg_t sw = ESP_ZB_DEFAULT_ON_OFF_SWITCH_CONFIG();
  esp_zb_device_register(esp_zb_on_off_switch_ep_create(ZB_LOCAL_EP, &sw));
  esp_zb_set_primary_network_channel_set(ZB_CHANNEL_MASK);
  esp_zb_aps_data_indication_handler_register(zbApsIndication);
  if (wipe) {
    Serial.println("[zigbee] forgetting all remotes (new Zigbee network)");
    esp_zb_nvram_erase_at_start(true);
  }
  xTaskCreate(zbTask, "zigbee", 8192, nullptr, 5, nullptr);
}

static void zigbeeOpenPairing() {
  if (!g_zbUp) return;
  esp_zb_lock_acquire(portMAX_DELAY);
  esp_zb_bdb_open_network(ZB_PAIR_SECONDS);
  esp_zb_lock_release();
  g_zbJoinUntilMs = (millis() + ZB_PAIR_SECONDS * 1000UL) | 1;
}

// Wipe the Zigbee network on the next boot (all remotes have to pair again).
static void zigbeeForgetAllOnReboot() {
  Preferences p;
  p.begin("zb", false);
  p.putBool("wipe", true);
  p.end();
}

static int zigbeePairingSecondsLeft() {
  const uint32_t until = g_zbJoinUntilMs;
  if (!until || (int32_t)(until - millis()) <= 0) return 0;
  return (until - millis()) / 1000;
}

#endif  // HAS_ZIGBEE_REMOTE
