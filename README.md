# ESP32 AiDot Light Controller (Kim & Chris)

**One codebase, two versions:**

| Version | Board | PlatformIO env | What it does |
|---|---|---|---|
| **Classic** | ESP32 dev board (ESP32-WROOM) | `esp32dev` | Exactly the same as [esp32-for-emily](https://github.com/stormey2010/esp32-for-emily): web page + rotary knob. |
| **Zigbee remote** | [Seeed XIAO ESP32C6](https://wiki.seeedstudio.com/xiao_esp32c6_getting_started/) | `xiao-esp32c6` | Everything above, **plus** the [MOES 3-button Zigbee scene remote](https://moeshouse.com/products/moes-zigbee-wireless-scene-switch-3-gang-9-actions-magnetic-remote) (Tuya TS0043). No hub, no Home Assistant: the C6 talks Zigbee to the remote directly. |

A tiny standalone ESP32 firmware that controls **AiDot** Wi-Fi bulbs (on/off + brightness) from a simple web page. It's a stripped-down C++ port of Home Assistant's [`aidot` integration](https://github.com/home-assistant/core/tree/dev/homeassistant/components/aidot) and the [`python-aidot`](https://pypi.org/project/python-aidot/) library it uses. You don't need Home Assistant.

- **Setup:** join the ESP32's Wi-Fi, then type in your Wi-Fi details and your AiDot app login.
- **Control:** use the web page on your home network: on/off, a brightness slider per bulb, and All on / All off.
- **Knob:** an optional rotary encoder (KY-040 style). Turn it for brightness (slow turns make fine steps, fast spins make big jumps), click it to toggle, and set what a double click or hold does.
- **Zigbee remote (C6 version):** 3 buttons × single / double / hold = 9 actions, set on the **Remote** page. Out of the box: **top** button = all bulbs on at 100% / off, **middle** = bulb 1 on at 100% / off, **bottom** = bulb 2 on at 100% / off.
- **Local:** the AiDot cloud is used once to download each bulb's key. After that the ESP32 talks to the bulbs directly over your LAN, encrypted, so it keeps working even if the AiDot cloud is down.

Colour, colour temperature and effects are left out on purpose to keep it simple.

### Linkind Matter A19 bulbs

The Matter versions of the Linkind A19 work the same way as the older Wi-Fi-only ones. A few things to know:

- **They still need Wi-Fi.** Linkind/AiDot Matter bulbs use *Matter over Wi-Fi*, not Thread, so they join your 2.4 GHz Wi-Fi either way. Matter wouldn't remove the need for Wi-Fi.
- **Add them in the AiDot app** (you can still share them to Google / Apple / Alexa with Matter afterwards). The ESP32 gets each bulb's key from your AiDot account. A bulb that was only ever set up through Google Home or Apple Home with a Matter code isn't in the AiDot account, so the ESP32 can't see it.
- The ESP32 controls them with AiDot's local LAN protocol, the same as the AiDot app does on your Wi-Fi. If a Matter bulb ever shows **Offline** while the others work, open an issue with the serial monitor output.

---

## 1. Flash it

**VS Code + PlatformIO** (recommended)
1. Install the *PlatformIO IDE* extension.
2. Open this folder, plug in the ESP32, and click **→ Upload** in the bottom status bar.
   - Default board is `esp32dev` (the classic version).
   - **XIAO ESP32C6 (Zigbee remote version):** pick the **`env:xiao-esp32c6`** environment (bottom status bar, or the PlatformIO sidebar), then Upload. The first build downloads the ESP32-C6 toolchain, which takes a few minutes. If the upload doesn't start, hold the XIAO's **B** (BOOT) button while plugging in USB, then upload again.
3. **Serial Monitor** (plug icon, 115200 baud) shows what's happening, including the IP address.

**Arduino IDE**
1. Install the *esp32* board package **3.x** (Boards Manager) and the **ArduinoJson** library (v7).
2. Open `esp32_aidot/esp32_aidot.ino`, pick your board, then Upload.
3. **XIAO ESP32C6:** board **XIAO_ESP32C6**, then in the *Tools* menu set **Zigbee mode → "Zigbee ZCZR (coordinator/router)"**. The firmware is too big for the IDE's built-in Zigbee partition schemes, so copy `partitions_zigbee.csv` into the `esp32_aidot` folder and rename it to **`partitions.csv`** (the IDE then uses it automatically). The remote code only switches on when Zigbee mode is ZCZR. PlatformIO is easier: it does all of this for you.

## 2. Wire the rotary knob (optional)

Your knob has 5 pins: **CLK, DT, SW, +, GND**. Connect them like this:

| Knob pin | ESP32 dev board (ESP32-WROOM "esp32dev") | **Seeed XIAO ESP32C6** | other S3 / C3 boards |
|---|---|---|---|
| **CLK** | **GPIO 32** (labelled `D32` / `32`) | **D0** (GPIO 0) | GPIO 4 |
| **DT** | **GPIO 33** (`D33` / `33`) | **D1** (GPIO 1) | GPIO 5 |
| **SW** (push button) | **GPIO 25** (`D25` / `25`) | **D2** (GPIO 2) | GPIO 6 |
| **+** | **3V3** (3.3 V pin) | **3V3** | 3V3 |
| **GND** | **GND** | **GND** | GND |

```
  Knob            ESP32 dev board
  ─────           ───────────────
  CLK  ─────────  GPIO 32
  DT   ─────────  GPIO 33
  SW   ─────────  GPIO 25
  +    ─────────  3V3      ← 3.3 V, NOT 5V/VIN
  GND  ─────────  GND
```

```
  Knob            XIAO ESP32C6 (USB-C at the top)
  ─────           ───────────────────────────────
  CLK  ─────────  D0   (left side, 1st pin)
  DT   ─────────  D1   (left side, 2nd pin)
  SW   ─────────  D2   (left side, 3rd pin)
  +    ─────────  3V3  (right side, 3rd pin)
  GND  ─────────  GND  (right side, 2nd pin)
```

- Connect **+ to 3V3, not 5V or VIN**. The knob's pull-up resistors connect to `+`, so 5 V there would put 5 V on the ESP32's pins.
- These pins were picked because they're safe on every common dev board: they aren't boot or flash pins, and they have internal pull-ups.
- **Different pins:** edit `KNOB_DEFAULT_CLK` / `DT` / `SW` at the top of `esp32_aidot/knob.h`. Or, in PlatformIO, add `build_flags = -DKNOB_PIN_CLK=26 -DKNOB_PIN_DT=27 -DKNOB_PIN_SW=14` to `platformio.ini`. On the classic ESP32, avoid GPIO 0, 2, 5, 12, 15 and 6–11 (boot and flash pins). Avoid 34–39 for SW, because those pins have no pull-ups.
- **Test the wiring:** `tools/knob_test` is a small test program. Flash it with `python -m platformio run -d tools/knob_test -t upload` (XIAO: add `-e xiao-esp32c6`), open the serial monitor (`python -m platformio device monitor -b 115200`), and it walks you through turning, clicking and holding, printing the brightness % as you go. Re-flash the main firmware afterwards; your settings are kept.
- **Check the wiring:** open the **Knob** page (below). Its *Live* box shows each turn and click as it happens. If turning right makes the light dimmer, tick **Reverse direction**.

## 3. Set it up (first boot)

1. On your phone or PC, join the Wi-Fi network **`ESP32`** (no password).
2. A setup page should pop up. If it doesn't, browse to **`http://192.168.4.1/`**.
3. Fill in:
   - your home **Wi-Fi name and password** (must be **2.4 GHz**; the ESP32 can't use 5 GHz)
   - your **AiDot app email and password**
   - your **country** (the same one you chose in the AiDot app)
4. Press **Save & connect**. The page shows the ESP32's new IP address. Write it down or bookmark it.

## 4. Use it

Reconnect your phone or PC to your normal Wi-Fi and open:

```
http://<ESP32's IP>/
```

For example `http://192.168.1.57/`. It's plain HTTP on **port 80**, so you don't add a port number. To find the IP, look at the setup page after saving, the serial monitor, or your router's device list. `http://aidot.local/` also works on most PCs and iPhones.

> Tip: give the ESP32 a fixed IP (a "DHCP reservation") in your router so the address never changes.

- **Knob** (`http://<ESP32's IP>/knob`): the knob's settings page:
  - **Bulbs this knob controls:** choose **All my bulbs** (the default group, which includes any new bulbs automatically) or **Only these bulbs**, then tick the ones you want. The chosen bulbs act as one group: they turn on, off and dim together.
  - **Step when turning slowly / spinning fast:** for example, 2% per click when turning slowly, up to 10% per click when spinning fast. The step grows smoothly with speed. Set both the same to get fixed steps.
  - **Single click / double click / press & hold:** choose an action for each: toggle, full brightness, night light (a dim level you set), switch knob to next bulb, all lights on, all lights off, or do nothing. Defaults: click = toggle, hold = full brightness, double click = do nothing. With double click off, single clicks react instantly; with it on, the ESP32 waits about 0.3 s for a second click.
  - **Click guard** (default 250 ms): after a click fires, any extra press within this time is ignored, so an accidental double tap or a bouncy switch never toggles twice. Presses while you are turning the knob are ignored too. Every press also has to be held steady for 30 ms to count, which filters out switch bounce.
  - **Switch knob to next bulb:** each use moves the knob to the next ticked bulb on its own, then back to all of them. The selected bulb blinks so you can see which one it is. After 30 s without use, it goes back to controlling all ticked bulbs.
- **Re-sync bulbs from AiDot**: press this after adding or removing bulbs in the AiDot app.
- **Settings**: change your Wi-Fi or AiDot login, or **Erase everything**, which wipes all settings and goes back to the `ESP32` setup Wi-Fi.

## 5. Pair the Zigbee remote (XIAO ESP32C6 version)

The C6 runs its own small Zigbee network for the remote, so you don't need a hub, a Zigbee stick or Home Assistant.

1. Open **`http://<ESP32's IP>/remote`**, or press **Remote** at the bottom of the lights page.
2. Press **Pair a remote**. Pairing stays open for 3 minutes. (On the very first start it opens by itself.)
3. On the remote, **hold any button for about 10 seconds** until its LED blinks quickly, then let go. Keep the remote within a couple of metres of the ESP32 while pairing.
4. Within a few seconds the remote shows under **Paired remotes** (for example `_TZ3000_gbm10jnj TS0043`). Press a button: the **Live** box shows which button and which kind of press it got.

**What the buttons do** (change anything on the Remote page):

| Button | Single press (default) | Double press | Hold |
|---|---|---|---|
| **1 (top)** | All bulbs: on at 100% / off | do nothing | do nothing |
| **2 (middle)** | Bulb 1: on at 100% / off | do nothing | do nothing |
| **3 (bottom)** | Bulb 2: on at 100% / off | do nothing | do nothing |

"Bulb 1" and "Bulb 2" are the first two bulbs on the lights page. On the Remote page you can pick the exact bulb for each press instead, or *All bulbs*, or *Same bulbs as the knob*. The actions you can choose are: toggle on at 100% / off, toggle keeping the brightness, full brightness, night light, brighter +20%, dimmer −20%, on, off, or do nothing. **Back to default buttons** restores the table above.

- If the Live box shows your buttons in a different order (for example the top button says "Button 3"), just set the actions to match.
- The remote decides by itself whether a press is a single or a double press, so double presses can feel a little slower. A **hold** is reported when you let go.
- More than one remote can be paired (up to 8). They all use the same button settings.
- **Forget all remotes** (Remote page) starts a new Zigbee network, so every remote has to pair again. **Erase everything** in Settings and the BOOT-button reset do this too.
- Range: like any Zigbee device, it works best within ~10 m with few walls in between. The XIAO has a U.FL connector if you ever need an external antenna.

### If something goes wrong (it fixes itself)

| Problem | What the ESP32 does |
|---|---|
| Can't join your Wi-Fi at boot (router down, password changed) | Brings the **`ESP32`** setup network back so you can fix it. If nobody connects, it retries your Wi-Fi every 3 minutes. |
| Wi-Fi drops while running | Retries every 15 s. If it's still down after 2 minutes, it restarts, which brings the `ESP32` setup network up (see above). |
| The program freezes | A watchdog restarts it after 90 s. |
| It crashes | It restarts automatically. After 3 crashes in a row it starts in **safe mode**: just the `ESP32` setup network, so you can change settings. |
| Memory runs low | It restarts. |
| AiDot cloud unreachable during setup | It keeps retrying the bulb download, every 5 minutes at first and backing off to once an hour. |
| A bulb goes offline | It reconnects automatically. |
| You want to start over | Hold the board's **BOOT** button for 5 seconds, or press **Erase everything** in Settings. Wi-Fi, login, bulbs and knob settings are all wiped and it restarts in setup mode. |

The board's blue LED is kept off. The red power LED is hard-wired, so it can't be turned off in software.

### HTTP API (for scripts, buttons, other automations)

| Request | Does |
|---|---|
| `GET /api/state` | JSON list of bulbs: `name`, `online`, `on`, `bri` (1–100) |
| `GET/POST /api/set?i=0&on=1` | bulb 0 on (`on=0` = off) |
| `GET/POST /api/set?i=0&bri=40` | bulb 0 to 40 % (also turns it on) |
| `GET/POST /api/set?i=all&on=0` | every bulb off |
| `POST /api/refresh` | re-download the bulb list from the AiDot cloud |
| `GET /api/knob` | what the knob currently controls, and its last input |
| `GET /api/remote` | (C6 version) Zigbee status, paired remotes, and the last button press |

`i` is the bulb's position in the list, starting at 0.

---

## How it works

| Step | Protocol (same as python-aidot 0.3.59) |
|---|---|
| Cloud login | `POST https://prod-{us,eu,jp}-api.arnoo.com/v35/users/loginWithFreeVerification`, with the password RSA-PKCS#1 v1.5-encrypted using AiDot's public key |
| Bulb list | `GET /houses`, then `GET /devices?houseId=…`. Keeps lights that have an `aesKey`. The list is saved in flash. |
| Find bulbs | AES-256-ECB JSON `devDiscoveryReq` broadcast to UDP port 6666. Bulbs reply with their device ID. |
| Control | TCP port 10000. Frame = `0x1EED`, int16 type, int32 length, then AES-128-ECB(JSON). `loginReq` first, then `setDevAttrReq {"OnOff":0/1,"Dimming":1–100}`. Pings every 30 s; reconnects automatically. |

**Zigbee remote (C6 version)**: a stripped-down port of what Home Assistant's ZHA and [zha-quirks](https://github.com/zigpy/zha-device-handlers) (`zhaquirks/tuya/ts0043.py`, `TuyaSmartRemoteOnOffCluster`) do for this remote:

| Step | Protocol |
|---|---|
| Network | The C6 is the Zigbee **coordinator** (Espressif Zigbee SDK / ZBOSS). It uses channel 15, 20 or 25, between Wi-Fi channels 1/6/11. Wi-Fi and Zigbee share the radio through ESP-IDF coexistence. |
| Join | When a remote joins, it gets the Tuya "magic spell": a Basic-cluster read of attributes `0x0004, 0x0000, 0x0001, 0x0005, 0x0007, 0xFFFE`. Then On/Off attribute `0x8004` is set to `1` (event mode). |
| Press | Tuya command `0xFD` on the On/Off cluster (`0x0006`). The source endpoint is the button (1–3), and payload byte 0 is `0` single, `1` double, `2` hold. The ESP32 replies with a ZCL Default Response so the remote doesn't resend, and drops frames that repeat the same sequence number. Standard On/Off/Toggle commands (remotes in "command" mode) count as a single press. |

Files in `esp32_aidot/`:

| File | Contents |
|---|---|
| `esp32_aidot.ino` | Wi-Fi, setup portal, settings storage, web server and API |
| `aidot_bulb.h` | LAN discovery and the TCP connection to each bulb |
| `knob.h` | Rotary encoder: interrupt decoder, button click/double/hold, speed-based steps, knob settings |
| `zigbee_remote.h` | (C6 only) Zigbee coordinator, Tuya remote setup, and button-press decoding |
| `remote.h` | (C6 only) Remote button → action/bulb settings, and the list of paired remotes |
| `aidot_cloud.h` | AiDot cloud login and bulb list |
| `aidot_crypto.h` | Self-contained AES-ECB and RSA-encrypt, so it builds on every ESP32 Arduino core (2.x–4.x) |
| `web_pages.h` | The web UI |
| `countries.h` | Country → cloud region table, generated from python-aidot |

`tools/test_crypto.py` builds the crypto code on a PC and checks it against python-aidot and the Python `cryptography` package: `pip install ziglang cryptography`, then `python tools/test_crypto.py`.

## Notes and limitations

- **Zigbee remote:** written from the ZHA/zha-quirks protocol and compiled against the Espressif Zigbee SDK. It hasn't been tested against a physical TS0043 yet. If a press doesn't show up in the Live box, the serial monitor shows `[zigbee]` lines for joins and presses. Battery remotes sleep between presses, so if one stops responding after a very long idle period, pair it again.

- Up to 12 bulbs. Only bulbs in houses you **own** in the AiDot app are listed (same as Home Assistant).
- Your Wi-Fi and AiDot passwords are stored in the ESP32's flash so that "Re-sync" works. The control page has no login, so anyone on your Wi-Fi can switch your lights (same as the AiDot app on the LAN).
- HTTPS to the AiDot cloud doesn't verify the server certificate, to avoid bundling a CA store. The password is RSA-encrypted inside that connection anyway.
- The protocol was ported from python-aidot 0.3.59. The firmware compiles for ESP32, S3 and C3, and the crypto is tested against the Python library, but it hasn't been tested against every bulb model yet. If a bulb shows **Offline**, check the serial monitor output.

## Credits

Based on the Home Assistant `aidot` integration (Apache-2.0), `python-aidot` (MIT), and, for the Zigbee remote, ZHA / `zha-quirks` (Apache-2.0). Not affiliated with AiDot.
