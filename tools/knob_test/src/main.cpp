// Knob test: the real knob code from the main firmware, driving a pretend light in the terminal.
// Flash it, open the serial monitor (115200), turn and press the knob.
//
// It includes esp32_aidot/knob.h itself, so the decoding, step sizes, noise filters, click /
// double-click / hold timing and the saved Knob page settings (reverse, steps, actions...) are
// exactly what the real box uses. Only the bulb is fake: no Wi-Fi, no lights are touched.
// Your saved settings are NOT erased; re-flash the main firmware afterwards.
#include <Arduino.h>
// Listed here so PlatformIO finds the libraries knob.h (and the bulb code it includes) uses.
#include <ArduinoJson.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiUdp.h>

#include "../../../esp32_aidot/knob.h"

// ---- The pretend light (same rules as knobRunAction / knobLoop in knob.h) -------------
static bool g_on = true;
static int g_dim = 50;
static int g_level = 50;  // what the knob is driving (0 = off), like g_knobLevel
static uint32_t g_lastTurnMs = 0;

static void show(const String& what) {
  char bar[21];
  const int n = g_on ? (g_dim + 4) / 5 : 0;
  for (int i = 0; i < 20; i++) bar[i] = i < n ? '#' : '.';
  bar[20] = 0;
  if (g_on) Serial.printf("  %-34s light [%s] %3d%%\n", what.c_str(), bar, g_dim);
  else Serial.printf("  %-34s light [%s]  OFF\n", what.c_str(), bar);
}

static void runAction(const String& action, const char* input) {
  const String label = String(input) + " -> " + action;
  if (action == "toggle") {
    g_on = !g_on;
  } else if (action == "full") {
    g_on = true;
    g_dim = 100;
  } else if (action == "night") {
    g_on = true;
    g_dim = g_knob.nightPct;
  } else if (action == "allon" || action == "alloff") {
    g_on = action == "allon";
  } else if (action == "next") {
    Serial.printf("  %-34s (only one pretend light, nothing to switch)\n", label.c_str());
    return;
  } else if (action == "none") {
    Serial.printf("  %-34s (set to do nothing)\n", label.c_str());
    return;
  }
  g_level = g_on ? max(1, g_dim) : 0;
  show(label);
}

// ---- Wiring hints -----------------------------------------------------------------
static uint32_t g_edges = 0;
static uint8_t g_lastPins = 0xFF;

void setup() {
  Serial.begin(115200);
  delay(1500);  // give the USB serial a moment so the header isn't lost
  knobBegin();  // real firmware: loads Knob page settings, ISR, button task

  Serial.println("\n\n=============== KNOB TEST (real knob code, pretend light) ===============");
  Serial.printf("Pins: CLK=GPIO%d  DT=GPIO%d  SW=GPIO%d  + = 3V3  GND = GND\n", KNOB_PIN_CLK,
                KNOB_PIN_DT, KNOB_PIN_SW);
  const int c = digitalRead(KNOB_PIN_CLK), d = digitalRead(KNOB_PIN_DT), s = digitalRead(KNOB_PIN_SW);
  Serial.printf("Pins at rest: CLK=%s DT=%s SW=%s\n", c ? "HIGH" : "LOW", d ? "HIGH" : "LOW",
                s ? "HIGH (not pressed)" : "LOW (pressed?)");
  if (!c && !d) Serial.println("  ! CLK and DT are both LOW: check + goes to 3V3 and GND to GND.");
  if (!s) Serial.println("  ! SW reads pressed without touching it: check the SW wire / GND.");
  Serial.printf("Settings (from the Knob page, or defaults): slow %d%%, fast %d%%, reverse %s,\n",
                g_knob.slowStep, g_knob.fastStep, g_knob.reverse ? "ON" : "off");
  Serial.printf("  click = %s, double = %s, hold = %s (%d ms), night = %d%%\n", g_knob.click.c_str(),
                g_knob.dbl.c_str(), g_knob.hold.c_str(), g_knob.holdMs, g_knob.nightPct);
  Serial.println("Turn RIGHT (clockwise) = brighter. Slow = fine steps, fast spin = big steps.");
  Serial.println("Press = click action, press and hold = hold action.");
  show("start");
}

void loop() {
  const uint32_t now = millis();

  // Raw pin activity, only for the "is anything wired?" hint.
  const uint8_t pins = (digitalRead(KNOB_PIN_CLK) << 1) | digitalRead(KNOB_PIN_DT);
  if (pins != g_lastPins) {
    if (g_lastPins != 0xFF) g_edges++;
    g_lastPins = pins;
  }

  // Button events from the real button task.
  KnobEvent e;
  while (g_knobQueue && xQueueReceive(g_knobQueue, &e, 0) == pdTRUE) {
    if (e == KNOB_CLICK) runAction(g_knob.click, "[button] click");
    else if (e == KNOB_DOUBLE) runAction(g_knob.dbl, "[button] double click");
    else runAction(g_knob.hold, "[button] hold");
  }

  // Turns from the real encoder interrupt.
  int32_t delta;
  uint32_t rejected;
  portENTER_CRITICAL(&g_knobMux);
  delta = g_knobPendingPct;
  g_knobPendingPct = 0;
  rejected = g_knobRejected;
  portEXIT_CRITICAL(&g_knobMux);
  static uint32_t shownRejected = 0;
  if (rejected != shownRejected) {
    Serial.printf("  (ignored %u jiggle step(s) while pressing / bouncing, like the real box)\n",
                  (unsigned)(rejected - shownRejected));
    shownRejected = rejected;
  }
  if (delta) {
    if (now - g_lastTurnMs > 1000) g_level = g_on ? max(1, g_dim) : 0;
    g_lastTurnMs = now;
    String what = String(delta > 0 ? "RIGHT -> +" : "<- LEFT  ") + String(delta) + "%";
    if (g_level == 0) {
      if (g_knob.turnOn && delta > 0) g_level = constrain(delta, 1, 100);
    } else {
      g_level = constrain(g_level + (int)delta, 1, 100);
    }
    if (g_level) {
      g_on = true;
      g_dim = g_level;
      show(what);
    } else {
      show(what + " (light off, ignored)");
    }
  }

  // Hints if nothing happens in the first 20 s.
  static bool hinted = false;
  static bool anyInput = false;
  anyInput |= delta != 0 || g_edges > 4;
  if (!hinted && !anyInput && now > 20000) {
    hinted = true;
    Serial.printf("  ? Nothing from the knob yet. Check CLK->GPIO%d, DT->GPIO%d, SW->GPIO%d, + ->3V3, "
                  "GND->GND.\n",
                  KNOB_PIN_CLK, KNOB_PIN_DT, KNOB_PIN_SW);
  }
  delay(5);
}
