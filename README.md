# ESP32 AiDot Light Controller (Kim & Chris)

A small box with a **knob** (and, on the C6 version, a **wireless 3-button remote**) that controls **Linkind / AiDot** smart bulbs: on/off and brightness. It also has a simple web page you can open on any phone or PC in the house. It doesn't need Home Assistant, a hub, or the AiDot cloud for day-to-day use.

**One codebase, two versions:**

| Version | Board | PlatformIO env | What it does |
|---|---|---|---|
| **Classic** | ESP32 dev board (ESP32-WROOM) | `esp32dev` | Web page + rotary knob. This is the firmware for **Emily's** and **Chris's** boxes. It replaces [esp32-for-emily](https://github.com/stormey2010/esp32-for-emily): same features, plus updates over Wi-Fi. |
| **Zigbee remote** | [Seeed XIAO ESP32C6](https://wiki.seeedstudio.com/xiao_esp32c6_getting_started/) | `xiao-esp32c6` | **Kim's** box. Everything above, **plus** the [MOES 3-button Zigbee scene remote](https://moeshouse.com/products/moes-zigbee-wireless-scene-switch-3-gang-9-actions-magnetic-remote) (Tuya TS0043). The C6 talks Zigbee to the remote directly, so no hub is needed. |

**Which box runs what**

| Box | AiDot account | Board | Firmware (PlatformIO env) | Release file | Box name (Settings) | Address |
|---|---|---|---|---|---|---|
| Kim | Kim & Chris's (shared) | Seeed XIAO ESP32C6 + MOES remote | `xiao-esp32c6` | `firmware-xiao-esp32c6.bin` | `Kim` (automatic) | `http://kim.local` |
| Chris | Kim & Chris's (shared) | ESP32 dev board (ESP32-WROOM) | `esp32dev` | `firmware-esp32dev.bin` | type `Chris` | `http://chris.local` |
| Emily | Emily's own | ESP32 dev board (ESP32-WROOM) | `esp32dev` | `firmware-esp32dev.bin` | type `Emily` | `http://emily.local` |

## Quick reference

### Dashboard addresses

Open any of these in a browser on the home Wi-Fi. **Every box shows the same dashboard** (all lights from all three boxes, in two sections: **Kim & Chris** and **Emily**), so use whichever one you like.

**Easiest: http://lights.local** always opens whichever box is running, so one bookmark keeps working even if a box is unplugged. Or open a specific box:

| Box | Dashboard (lights) | Knob settings | Remote settings | Settings | Firmware update |
|---|---|---|---|---|---|
| Kim | **http://kim.local** | http://kim.local/knob | http://kim.local/remote | http://kim.local/setup | http://kim.local/update |
| Chris | **http://chris.local** | http://chris.local/knob | (no remote) | http://chris.local/setup | http://chris.local/update |
| Emily | **http://emily.local** | http://emily.local/knob | (no remote) | http://emily.local/setup | http://emily.local/update |

- The `.local` names come from each box's **Box name** in Settings (`Kim` is automatic; type `Chris` and `Emily` on theirs). A box with no name is at `http://aidot.local`.
- `.local` works on iPhones, iPads, Macs and Windows PCs. **On Android**, or if a `.local` address won't load, use the IP address instead, for example `http://192.168.1.57`. To find it, open any box that does load and tap the other box's button at the top of the dashboard (those buttons use IP addresses), or look in your router's device list (the boxes are listed as `Kims-Box`, `Chris-Box` and `Emilys-Box`; on Macs and iPhones, as *Kim's Box*, *Chris' Box*, *Emily's Box*). Give each box a fixed IP in the router ("DHCP reservation") so bookmarks never break.
- These `.local` / IP addresses only work on the home Wi-Fi. **From anywhere else, use the remote dashboard: https://stormey2010.github.io/esp-32-for-kim-and-Chris/** (needs the one-time setup below).
- Very first setup (or after **Erase everything**): the box makes its own open Wi-Fi called `ESP32`; join it and go to **http://192.168.4.1**. See [section 5](#5-first-time-setup).

### Simulator

**https://stormey2010.github.io/esp-32-for-kim-and-Chris/simulator.html** is an interactive model of all three boxes, the bulbs, the remote, the router and your server. Turn and press the knobs, press remote buttons, change settings, and break things (power cuts, router or internet outages, crashes, broken updates, flaky bulbs, swapped knob wires) to see what the firmware does. It uses the same rules and timers as the code, and runs up to 60× faster.

### Remote access from anywhere (one-time setup, about 10 minutes)

The boxes can't be opened directly from outside the house (the router blocks that, which keeps them safe). Instead, each box keeps a private, encrypted connection open to a free **MQTT broker** (a small message relay in the cloud), and the remote dashboard talks to the boxes through it. Nothing on the router needs changing, and it's free.

**1. Make a free broker (HiveMQ Cloud):**
1. Go to **https://console.hivemq.cloud** and sign up (free; no card needed for the "Serverless" plan).
2. Create a cluster: pick **Serverless (Free)**. Wait until it says *Running*.
3. Open the cluster → **Access Management** (or *Credentials*) → **Add credentials**: make up a username (e.g. `lights`) and a long password, with permission **Publish and Subscribe**. Save. Write the password down; you'll type it twice.
4. On the cluster's **Overview** page, copy the **URL / hostname**. It looks like `abc123def456.s1.eu.hivemq.cloud`.

**2. Tell the boxes** (once, at home): open any box's Settings, e.g. http://kim.local/setup → **Remote access (from anywhere)**:
- **Broker address:** the hostname from step 4 (just the name, no `https://`).
- **Username / Password:** from step 3.
- Keep **Use the same on the other boxes too** ticked, so Chris's and Emily's boxes get it as well. Press **Save remote access**.
- After a few seconds, reload Settings: **Status** should say **Connected ✓** (on each box). *Wrong username or password* or *Can't reach the server* means a typo in step 2.

**3. Open the dashboard on your phone:** **https://stormey2010.github.io/esp-32-for-kim-and-Chris/** → type the same broker address, username and password → **Connect**. It remembers them on that phone. Tip: use your browser's **Add to Home Screen** to get an app-like icon.

The remote dashboard looks like the home one: every box (green dot = online), the **Kim & Chris** and **Emily** lights, on/off, brightness, All on / All off, plus **Update all boxes** (installs the newest release now). If a box is unplugged or the house's internet is down, it shows as offline with its last known state.

Notes:
- The dashboard page itself is public (it's just a login form, with no lights or passwords in it). Without your broker password nobody can see or control anything. Use a long password, and don't share the dashboard login with anyone you wouldn't give the house Wi-Fi to.
- The broker login is stored only on the boxes and in your phone's browser, never in this repo. To change it, repeat step 2 (and **Sign out** / sign in on the dashboard). To turn remote access off, empty the **Broker address** and save.
- Any MQTT broker with TLS works the same way, including your own (next section). In a box, a bare hostname means `mqtts://<host>:8883`; a full address such as `wss://mqtt.example.com/mqtt` is used as-is. The dashboard turns a bare hostname into `wss://<host>:8884/mqtt` and also accepts a full `wss://` address.
- **Sign-in link for phones:** `https://stormey2010.github.io/esp-32-for-kim-and-Chris/#c=<base64 of {"host":"…","user":"…","pass":"…"}>` saves the login and connects in one tap. The part after `#` stays on the phone (browsers never send it to the web server) and is removed from the address bar straight away. Don't post such a link anywhere public.

### Running your own broker instead of HiveMQ

Any always-on computer with Docker can host it. This is the setup used for Kim, Chris and Emily (Mosquitto behind a Cloudflare tunnel, so no router ports are opened):

`mosquitto.conf`
```
persistence true
persistence_location /mosquitto/data/
listener 9001
protocol websockets
allow_anonymous false
password_file /mosquitto/config/passwd
acl_file /mosquitto/config/acl
max_connections 100
max_packet_size 4096
max_keepalive 120
```

`acl`: two logins with only what each needs. The boxes' login can't send commands, and the phone's login can't fake a box.
```
user box
topic write aidot/+/state
topic write aidot/+/online
topic read aidot/+/set

user phone
topic read aidot/+/state
topic read aidot/+/online
topic write aidot/+/set
```

- Make the passwords with `mosquitto_passwd -b passwd box '<long random password>'` (and the same for `phone`).
- **One login for everything** (what's used here): a user with `topic readwrite aidot/+/+` in the `acl` works on the boxes and on the dashboard. Simpler, but anyone who learns it could also pretend to be a box, so make it long.
- **Rate limiting:** Mosquitto can't slow down password guessing, and behind a tunnel it can't even see who's connecting. So the tunnel points at a small nginx gate (`nginx:1.27-alpine`, about 2 MB of RAM) that forwards to Mosquitto. It keys on Cloudflare's `CF-Connecting-IP` header and allows each internet address 10 connection attempts a minute (bursts of 15), at most 12 open connections, and 120 attempts a minute from everyone together. Anything over gets HTTP 429, and anything that isn't a WebSocket gets 404. Normal use stays far below that: each box opens one connection and keeps it, retrying every 15 s after an outage. Example config: `limit_req_zone $visitor zone=per_visitor:2m rate=10r/m;` with `limit_req zone=per_visitor burst=15 nodelay;` and `limit_conn open_per_visitor 12;` in the `location`, where `$visitor` maps from `$http_cf_connecting_ip`.
- Run `eclipse-mosquitto:2` with the config folder mounted read-only and a data folder for retained messages. Lock the container down (`read_only`, `cap_drop: [ALL]`, `no-new-privileges`, a small `mem_limit`).
- Point an HTTPS tunnel or reverse proxy at the gate (or straight at port 9001 without one): Cloudflare Tunnel, Caddy…
- On the boxes, the broker address is `wss://<your hostname>/mqtt` with the **box** login. On the dashboard, use the same address with the **phone** login.

**What it costs the ESP32:** nothing while the broker address is empty. When it's set: one TLS connection (about 35–45 KB of RAM; both chips have plenty), a keep-alive ping every 60 s, and a small message only when a light changes (plus one every 5 minutes). Commands arrive instantly over that open connection, so nothing is polled. The connection runs in its own task at the same priority as the knob loop, and it's closed during a firmware install to free memory. `GET /api/ota` reports `free_heap`, `min_free_heap` (lowest since boot) and the remote-access status.

### If a box goes offline, or the power goes out

Each box is independent: it keeps its own saved copy of everything it needs (Wi-Fi, AiDot login, its bulbs and their keys, knob and remote settings, remote-access login) and keeps its own lights working by itself. It doesn't need the internet, the AiDot cloud, your server or the other boxes.

- **A box goes offline:** only that box's knob (and remote) stop. The other boxes and their lights carry on. Lights on the Kim & Chris account still work from whichever of those two boxes is up, because both are signed in to it. When the box comes back, it rejoins by itself.
- **http://lights.local** always opens a box that's running, so one bookmark keeps working. Remote access and update checks also keep going as long as any box is up.
- **After a power cut:** each box starts by itself. If the router isn't back yet, the box keeps retrying your Wi-Fi in the background (every 30 seconds) and carries on as soon as it can connect.
- **Internet down, Wi-Fi up:** everything at home keeps working. Only the remote dashboard and updates wait for the internet.
- **Your server or the remote broker down:** everything at home keeps working. The boxes reconnect by themselves when it's back.

### Who controls what

- Kim's and Chris's boxes are signed in to the **same AiDot account** (their shared lights). Emily's box is signed in to **hers**. The AiDot login is in each box's Settings.
- Each box's knob (and Kim's remote) controls **lights from its own account only**. Pick which ones in **Settings → Lights this box controls** → **Save lights** (the same setting is on the Knob page). Kim's remote buttons are set at http://kim.local/remote.

### Updating over the air (no USB cable)

Every box needs **one USB flash** first ([section 4](#4-flash-the-firmware)). After that, never again:

**A. From anywhere, even away from home (the normal way): publish a GitHub Release.**
1. Push your code changes to `main`.
2. Make a new, higher version tag. Either:
   - on a computer: `git tag v1.0.1 && git push origin v1.0.1`, or
   - on github.com (works on a phone): this repo → **Actions** → **Release firmware** → **Run workflow** → type the version, e.g. `v1.0.1` → **Run workflow**.
3. GitHub builds the firmware for every board (about 3 minutes) and publishes it as a Release.
4. One of the boxes checks GitHub every 5 minutes. When it sees the new version it tells the other two right away, and each one downloads the file for its own board. Each installs once its knob/remote hasn't been touched for 1 minute, restarts (about 30 seconds; the lights stay as they are) and is done. **Total: about 5–10 minutes after the build finishes.**

**B. At home, right now:** open any box's **Firmware update** page (e.g. http://kim.local/update):
- **Check for updates**, then **Install … now** updates that one box immediately.
- **Update all boxes now** makes all three install the newest release immediately, even if someone is using a knob.

**C. At home, with your own build (no release):** on the Firmware update page, **Upload a file** and pick the `.bin` (`firmware.bin` from PlatformIO, or `firmware-<board>.bin` from a release). Kim's box takes the `xiao-esp32c6` file; Chris's and Emily's take the `esp32dev` file. A wrong file is refused and nothing changes. The same from a terminal: `curl -F "fw=@.pio/build/esp32dev/firmware.bin" http://chris.local/update/upload`.

**Check it worked:** the Firmware update page (or http://kim.local/api/ota) shows the running version on each box, and **Boxes in this home** lists all three versions. If a new version ever fails to start, the box goes back to the previous one by itself within a minute.

Automatic installs can be switched off per box on its Firmware update page. Boxes running a `dev` build (flashed over USB from your own computer) don't auto-update until you install a release on them once (B or C). Full details: [section 9](#9-firmware-updates); terminal commands for scripts/agents: [section 12](#12-command-line-guide-for-scripts-and-ai-agents).

> **Moving Emily's box over from esp32-for-emily:** flash `esp32dev` over USB **once** (section 4 or 12). Her Wi-Fi, AiDot login, bulbs and knob settings are kept, because the settings format and flash layout are the same. Then set her Box name to `Emily` in Settings. From then on it updates itself.

**Contents**
1. [Shopping list](#1-shopping-list)
2. [Before you start](#2-before-you-start)
3. [Wiring](#3-wiring)
4. [Flash the firmware](#4-flash-the-firmware)
5. [First-time setup](#5-first-time-setup)
6. [Pair the remote (C6 version)](#6-pair-the-remote-c6-version)
7. [Everyday use (cheat sheet)](#7-everyday-use-cheat-sheet)
8. [Web pages and settings](#8-web-pages-and-settings)
9. [Firmware updates](#9-firmware-updates)
10. [Troubleshooting](#10-troubleshooting)
11. [Technical details](#11-technical-details)
12. [Command-line guide (for scripts and AI agents)](#12-command-line-guide-for-scripts-and-ai-agents)

---

## 1. Shopping list

| Part | Classic version | C6 + remote version | Notes |
|---|---|---|---|
| Board | ESP32 dev board, ESP32-WROOM-32 (30- or 38-pin "ESP32 DevKit") | **Seeed Studio XIAO ESP32C6** | The XIAO comes with its pin headers **loose** (they need soldering). Buy the **"Pre-Soldered"** option if you don't want to solder. |
| Knob | KY-040 rotary encoder module (5 pins: CLK, DT, SW, +, GND) | same | Usually sold in packs. Any 5-pin "KY-040" works. |
| Wires | 5 × female-to-female Dupont jumper wires | same | If the board has no pins soldered, solder the wires on directly. |
| USB cable | Micro-USB or USB-C (depends on the board) | USB-C | It must be a **data** cable. Many cheap "charging only" cables won't work for flashing. |
| Power | Any USB phone charger (5 V, 1 A or more) | same | After setup the box only needs power, not a computer. |
| Remote | – | MOES Zigbee Wireless Scene Switch, 3-gang (TS0043) | Runs on a coin battery and comes with one installed. |
| Bulbs | Linkind / AiDot Wi-Fi bulbs (A19 Wi-Fi or A19 **Matter**) | same | Up to 12 bulbs. |
| Optional | A small plastic box / 3D-printed case and a knob cap | same | Avoid metal boxes; they block Wi-Fi and Zigbee. |

## 2. Before you start

Have these ready:

- [ ] **All bulbs set up in the AiDot app** and working there. This matters for the Matter bulbs too: add them in the **AiDot app**. You can share them to Google / Apple / Alexa afterwards. A bulb that was only ever added through Google Home or Apple Home with its Matter code isn't in the AiDot account, so the ESP32 can't find it.
- [ ] Your **AiDot app email and password**, and the **country** you picked in the AiDot app.
- [ ] Your home **Wi-Fi name and password**. It must be a **2.4 GHz** network (the ESP32 can't use 5 GHz). Most routers broadcast both under one name, which is fine.
- [ ] A computer (Windows, Mac or Linux) for the first flash. After that, updates happen over Wi-Fi.

> **About the Matter bulbs:** Linkind's Matter A19 bulbs use *Matter over Wi-Fi*, so they're on your Wi-Fi like the older ones. The ESP32 controls both kinds the same way, over your home network, using AiDot's local protocol. The AiDot cloud is only used once, to fetch each bulb's key.

## 3. Wiring

The knob has 5 pins, labelled **CLK, DT, SW, +, GND** (some boards say **VCC** instead of **+**). You only need 5 wires: **3 signal wires and 2 power wires**.

> ⚠️ **Connect `+` to the 3V3 (3.3 V) pin, never to 5V or VIN.** The knob's resistors pull its pins up to whatever `+` is connected to, and 5 V on these pins can damage the ESP32.

> ⚠️ Wire everything **with the USB unplugged.** Double-check, then plug in.

### C6 + remote version: Seeed XIAO ESP32C6

Hold the XIAO with the **USB-C port at the top** and the metal shield (the side with the label) facing you. The pin labels are tiny, so go by position using the layout below.

```
                 ┌───[ USB-C ]───┐
   knob CLK ──── │ D0         5V │
   knob DT  ──── │ D1        GND │ ──── knob GND
   knob SW  ──── │ D2        3V3 │ ──── knob +
                 │ D3        D10 │
                 │ D4         D9 │
                 │ D5         D8 │
                 │ D6         D7 │
                 └───────────────┘
                (front, USB at top)
```

| Knob pin | XIAO pin | Where |
|---|---|---|
| **CLK** | **D0** | left side, 1st pin from the top |
| **DT** | **D1** | left side, 2nd pin |
| **SW** | **D2** | left side, 3rd pin |
| **+** | **3V3** | right side, 3rd pin |
| **GND** | **GND** | right side, 2nd pin |

- Leave **5V** (right side, top pin) empty.
- The two small buttons on the XIAO are **B** = BOOT and **R** = RESET.
- The XIAO's antenna is built in. Don't wrap the board in foil or put it in a metal box. If the range is poor, unplug the box and clip a 2.4 GHz U.FL antenna on. **Settings → Antenna** is on **Automatic**: at every start the box compares both antennas and uses the external one if it's clearly stronger. You can also force **Built-in** or **External**; if that one can't join the Wi-Fi, the box tries the other. The choice covers Wi-Fi and the Zigbee remote.

### Classic version: ESP32 dev board (ESP32-WROOM)

| Knob pin | ESP32 pin | Label on most boards |
|---|---|---|
| **CLK** | **GPIO 32** | `D32` or `32` or `P32` |
| **DT** | **GPIO 33** | `D33` or `33` |
| **SW** | **GPIO 25** | `D25` or `25` |
| **+** | **3V3** | `3V3` or `3.3V` |
| **GND** | **GND** | `GND` (any of them) |

```
  Knob            ESP32 dev board
  ─────           ───────────────
  CLK  ─────────  GPIO 32
  DT   ─────────  GPIO 33
  SW   ─────────  GPIO 25
  +    ─────────  3V3      ← 3.3 V, NOT 5V/VIN
  GND  ─────────  GND
```

On almost every ESP32 dev board, **32, 33 and 25 sit next to each other** on one side, in that order. On the 38-pin boards, 3V3 is on that same side at the end. **Go by the labels printed next to the pins**, because boards differ.

### Other boards / different pins

- ESP32-S3 / ESP32-C3 dev boards: CLK = GPIO 4, DT = GPIO 5, SW = GPIO 6, + = 3V3, GND = GND.
- To use other pins, edit `KNOB_DEFAULT_CLK` / `DT` / `SW` at the top of `esp32_aidot/knob.h`. Or, in PlatformIO, add `build_flags = -DKNOB_PIN_CLK=26 -DKNOB_PIN_DT=27 -DKNOB_PIN_SW=14` to that board's section of `platformio.ini`.
  - Classic ESP32: avoid GPIO 0, 2, 5, 12, 15 and 6–11 (boot and flash pins). Avoid 34–39 for SW, because those pins have no pull-up.
  - XIAO ESP32C6: avoid GPIO 3 and 14, which control the antenna.

### Test the wiring

There are two ways:

1. **Easiest:** after setup (section 5), open the **Knob** page. Its **Live** box shows every turn and click as it happens. Turning **clockwise** should show **+** (brighter). If it shows −, tick **Reverse direction** and Save.
2. **Before setup:** `tools/knob_test` runs the box's real knob code (same step sizes, noise filters, click/hold timing and saved Knob page settings) but drives a pretend light in the serial monitor instead of real bulbs. No Wi-Fi, no lights touched. It prints a brightness bar for every turn and click, and hints if nothing is wired.
   - Flash it: `pio run -d tools/knob_test -t upload` (XIAO: `pio run -d tools/knob_test -e xiao-esp32c6 -t upload`).
   - Watch it: `pio device monitor -b 115200`.
   - Re-flash the main firmware afterwards. Your settings are kept.

## 4. Flash the firmware

You only do this once over USB. After that, updates install over Wi-Fi.

### Option A: VS Code + PlatformIO (recommended)

1. Install [**VS Code**](https://code.visualstudio.com/), then the **PlatformIO IDE** extension (Extensions panel, search "PlatformIO"). Restart VS Code when it asks.
2. Download this repo: the green **Code** button → **Download ZIP**. Unzip it, then in VS Code use **File → Open Folder** and pick the unzipped folder.
3. Pick the version: click the environment name in the **bottom status bar** (it says `env:esp32dev` by default), then choose:
   - **`env:esp32dev`** for the classic ESP32 board, or
   - **`env:xiao-esp32c6`** for the XIAO ESP32C6.
4. Plug the board into the computer with the USB cable.
5. Click **→ (Upload)** in the bottom status bar. The first build downloads the tools and takes a few minutes. Later builds take seconds.
6. Click the **plug icon (Serial Monitor)** to watch it start up. It prints the IP address once it's on Wi-Fi.

**If the upload fails** ("No serial port", "Failed to connect"):
- Try a different USB cable (it must be a data cable) or a different USB port.
- **XIAO:** unplug it, **hold the B button**, plug it back in, release B, then click Upload again.
- **Classic ESP32:** hold the **BOOT** button while the upload says "Connecting…".
- Windows, classic ESP32 only: you may need the USB driver for the chip next to the USB port. That's **CP210x** ([Silicon Labs](https://www.silabs.com/developer-tools/usb-to-uart-bridge-vcp-drivers)) or **CH340** ([WCH](https://www.wch-ic.com/downloads/CH341SER_EXE.html)). The XIAO doesn't need a driver.

### Option B: Arduino IDE

1. In the Boards Manager, install **esp32 by Espressif Systems**, version **3.x or newer**. Then install the **ArduinoJson** library (v7) from the Library Manager.
2. Open `esp32_aidot/esp32_aidot.ino`.
3. Classic: board **ESP32 Dev Module**, Partition Scheme **Minimal SPIFFS (1.9MB APP with OTA)**, then Upload.
4. XIAO ESP32C6: board **XIAO_ESP32C6**, then **Tools → Zigbee mode → "Zigbee ZCZR (coordinator/router)"**. The firmware is too big for the IDE's built-in Zigbee partition schemes, so copy `partitions_zigbee.csv` into the `esp32_aidot` folder and rename it **`partitions.csv`**. The IDE picks it up automatically. Then Upload. (The remote code only switches on when Zigbee mode is ZCZR.)

### Option C: no tools, just the file (after a release exists)

On the [Releases page](../../releases), download `firmware-<your board>.bin`. A browser flasher such as [ESP Web Tools](https://esphome.github.io/esp-web-tools/) or Espressif's [esptool-js](https://espressif.github.io/esptool-js/) can install it at address **0x10000**. But the board needs the right partition table first, so for the very first flash use Option A.

## 5. First-time setup

1. Plug the ESP32 into USB power. On first start it makes its own Wi-Fi network called **`ESP32`** (no password).
2. On your phone or PC, join the **`ESP32`** Wi-Fi network. A setup page should pop up. If it doesn't, open **`http://192.168.4.1/`**.
3. Fill in:
   - your home **Wi-Fi name** (pick it from the list) and **password**
   - your **AiDot app email** and **password**
   - your **country** (the same one as in the AiDot app)
4. Press **Save & connect**. After a few seconds the page shows the ESP32's new address, for example `http://192.168.1.57`. **Write it down or bookmark it.**
5. Switch your phone or PC back to your normal Wi-Fi and open that address. You should see your bulbs.
6. Open **Settings** and fill in **Box name**: `Chris` or `Emily` (Kim's C6 is named `Kim` already). The name sets the address (`http://chris.local`) and is what the shared page shows. Don't leave two boxes unnamed, or they'd both answer to `aidot.local`.
7. Still in Settings, under **Lights this box controls**, tick the lights this box's knob should control and press **Save lights**. For Kim and Chris, sign both boxes in to the **same** AiDot account; Emily's box uses hers.

> **Tip:** in your router's settings, give the ESP32 a fixed IP (a "DHCP reservation") so the address never changes. `http://<name>.local/` (`kim.local`, `chris.local`; `aidot.local` for an unnamed box) also works on most iPhones, Macs and Windows PCs.

## 6. Pair the remote (C6 version)

1. Open the ESP32's page and press **Remote** at the bottom (or go to `http://<ESP32's IP>/remote`).
2. Press **Pair a remote**. Pairing stays open for 3 minutes. On the very first start it's already open.
3. On the remote, **hold any button for about 10 seconds** until its light blinks quickly, then let go. Keep the remote within a couple of metres of the ESP32 while pairing.
4. Within a few seconds the remote appears under **Paired remotes** (for example `_TZ3000_gbm10jnj TS0043`).
5. Press each button once. The **Live** box shows which button the ESP32 thinks it is. If the top button shows up as "Button 3", just set the actions on the page to match.

A paired remote stays paired through restarts and power cuts. You only pair it once.

A Zigbee remote can only be paired to one thing at a time. If it's paired to Home Assistant (ZHA) or another hub, pairing it to the box takes it off that hub. The box handles it the same way Home Assistant's ZHA does (same button and press codes, same reply to each press, same duplicate filtering), so moving it between the two works.

## 7. Everyday use (cheat sheet)

**Knob**

| Do this | What happens (defaults) |
|---|---|
| Turn clockwise | Brighter. Slow turns move in small steps, fast spins in big jumps. Turning up while the lights are off turns them on. |
| Turn anticlockwise | Dimmer (it stops at 1%, it doesn't switch off) |
| Click | Toggle on / off |
| Press and hold | Full brightness (100%) |
| Double click | Nothing (can be set on the Knob page) |

**Remote** (C6 version)

| Button | Single press | Double press | Hold |
|---|---|---|---|
| **Top** | All bulbs: on at 100% / off | nothing | nothing |
| **Middle** | Bulb 1: on at 100% / off | nothing | nothing |
| **Bottom** | Bulb 2: on at 100% / off | nothing | nothing |

"Bulb 1" and "Bulb 2" are the first two bulbs on the lights page. Everything above can be changed on the **Knob** and **Remote** pages.

**Web page:** open the ESP32's address on any phone or PC on your Wi-Fi. It has an on/off button and brightness slider for each bulb, plus **All on** / **All off**.

## 8. Web pages and settings

All pages are at `http://<ESP32's IP>/...`. Plain HTTP, no port number.

### Lights (`/`)
- On/off and brightness for each bulb, All on / All off.
- **Every box shows the same page.** The row of buttons at the top lists all boxes (the highlighted one is the box you're on; tap another to open its page). Lights are grouped by AiDot account, **Kim & Chris** and **Emily**, and every light works from any box's page. The line under the list says what each box's knob controls.
- **Re-sync bulbs from AiDot**: press this after adding, removing or renaming bulbs in the AiDot app.

### Knob (`/knob`)
- **Live** box: what the knob controls, the last turn or click, and how many noisy steps it ignored.
- **Lights this box controls:** **All lights on this account** (new ones join automatically) or **Only these lights** (tick them). The chosen lights act as one group. It's the same setting as in Settings, and only this box's own account's lights are listed.
  - **This home's setup:** Kim & Chris share one account with two lights, so on **http://kim.local/knob** choose **Only these lights** and tick only Kim's light, and on **http://chris.local/knob** tick only Chris's light. Each knob then controls just its own light. Emily's account has one light, so her box can stay on **All lights on this account**. Kim's remote is set separately on **http://kim.local/remote**: by default the top button toggles both lights, the middle one the first light and the bottom one the second.
- **Step when turning slowly / spinning fast:** for example, 2% per click when slow, up to 10% per click when spinning. Set both the same for fixed steps.
- **Turning up while off switches the light on:** on by default.
- **Reverse direction:** tick this if clockwise makes the lights dimmer.
- **Encoder type:** leave on *Normal* unless one click of the knob moves two steps.
- **Single click / double click / press & hold:** toggle, toggle only the lights you pick (tick any of them, a different set for each kind of press), toggle all lights, full brightness, night light, switch knob to next bulb, all lights on, all lights off, or nothing. If double click is set to *Do nothing*, single clicks react instantly; otherwise the ESP32 waits ~0.3 s for a second click.
- **Hold time** (default 600 ms), **Click guard** (default 250 ms: extra presses this soon after a click are ignored), **Night light level** (default 10%).
- **Switch knob to next bulb:** each use moves the knob to the next ticked bulb on its own, then back to all of them. The selected bulb blinks so you can see which one it is. After 30 s without use it goes back to all.

### Remote (`/remote`, C6 version)
- Pairing, the list of paired remotes (with battery level once the remote reports it, usually after the first press since the box restarted), and the **Live** box.
- For each button × single / double / hold: an **action** (toggle on at 100% / off, toggle keeping brightness, full brightness, night light, brighter +20%, dimmer −20%, on, off, nothing) and **which bulbs** (all, same as the knob, one specific bulb, or several you pick).
- **Back to default buttons**, and **Forget all remotes** (starts a new Zigbee network, so every remote has to pair again).

### Settings (`/setup`)
- **Lights this box controls** (same as on the Knob page) with its own **Save lights** button.
- **Disabled lights:** tick a light to shut it out of this box completely. The knob, the remote, this box's pages and *All on / off* can't touch it until you untick it and press **Save lights**. It's per box: the AiDot app and other boxes signed in to the same account can still control it.
- **Remote access (from anywhere):** broker address, username, password, status, and *Use the same on the other boxes too*. See [Remote access](#remote-access-from-anywhere-one-time-setup-about-10-minutes).
- **Box name** (sets its `.local` address and how the shared page shows it), and the Wi-Fi or **AiDot login**. Boxes signed in to the same AiDot account are grouped together on the shared page.
- **Firmware update** (see below).
- **Erase everything:** wipes all settings (Wi-Fi, login, bulbs, knob, remotes) and goes back to the `ESP32` setup network.

### How the knob avoids phantom changes
Cheap knobs can register steps nobody made, so the firmware filters them out:
- A single backwards step in the middle of a fast spin is ignored (contact bounce).
- Turns while you're pressing the knob, and for 0.1 s after you let go, are ignored, because pushing it often rocks the shaft by a click.
- Presses while you're turning are ignored (until 0.4 s after the last click, or while the knob sits between two clicks), and the switch has to stay steady for 30 ms to count as a press. A stray click would otherwise switch the light off, so the next turn up would bring it back at 2% and look like it went the wrong way.
- The knob never starts from a wrong level: if the light drops off Wi-Fi for a moment it keeps its own last level, and a late brightness report from the bulb in the 2 s after a command is ignored.
- Turning is read by an interrupt and the button by its own task, so no input is lost while the ESP32 is busy talking to bulbs.

### Every command is double-checked
After a knob, remote or web command, the ESP32 asks each bulb what it's actually doing. If a bulb missed it, the command is sent again (up to 2 more times). If a bulb was briefly offline, or its connection dropped right then, the command is delivered when it's back, as long as that's within 10 seconds.

## 9. Firmware updates

After the first USB flash you never need the cable again.

**On the ESP32** (Settings → **Firmware update**, or `/update`):
- Shows the running version and the newest one on GitHub. **Check for updates** and **Install now** work immediately.
- **Install updates automatically** (on by default): one box per home checks GitHub every 5 minutes (the others check every 6 hours as a backup) and tells the others the moment there's a new release. Each box installs once its knob and remote have been unused for 1 minute, then restarts (about 30 s; the lights stay as they are). It doesn't even check while someone is turning the knob, so it never stutters.
- **Boxes in this home**: every box's version, and **Update all boxes now**, which makes every box with an update install it right away.
- **Upload a file:** install a `.bin` from your browser, for example `.pio/build/xiao-esp32c6/firmware.bin` after building in PlatformIO, or `firmware-<board>.bin` from a release.
- **Safety net:** a new firmware has to run for 60 seconds before it's kept. If it crashes or restarts before then, the ESP32 goes back to the previous firmware by itself. It then remembers that release as bad and **won't install it automatically again** (so a broken release can't cause a restart loop); publish a newer version to fix it, or press **Install now** to retry it on purpose.

**Publishing an update (maintainer):**
1. Commit and push your changes.
2. Tag a higher version: `git tag v1.0.1 && git push origin v1.0.1`. Or use GitHub → **Actions** → *Release firmware* → **Run workflow** and type the version.
3. GitHub Actions builds every board (about 3 minutes) and attaches `firmware-esp32dev.bin`, `firmware-xiao-esp32c6.bin`, `firmware-esp32-s3.bin` and `firmware-esp32-c3.bin` to a new Release. Within about 5 minutes of that, every ESP32 installs the file for its board. **You don't need to be on their Wi-Fi**; the boxes fetch it from GitHub themselves.

Firmware flashed over USB from your own computer shows as version **`dev`**. It's never replaced automatically, but **Install now** still works. Versions must look like `v1.2.3`, and devices only move up, never down.

## 10. Troubleshooting

### It fixes these by itself

| Problem | What the ESP32 does |
|---|---|
| Can't join Wi-Fi at boot (router down, password changed) | Brings the `ESP32` setup network back so you can fix it. If nobody connects, it retries your Wi-Fi every 3 minutes. |
| Wi-Fi drops while running | Retries every 15 s. If it's still down after 2 minutes, it restarts (see above). |
| The program freezes | A watchdog restarts it after 90 s. |
| It crashes | It restarts. After 3 crashes in a row it starts in **safe mode** (just the `ESP32` setup network). |
| Memory runs low | It restarts. |
| AiDot cloud down during setup | It retries the bulb download, every 5 minutes at first and backing off to once an hour. |
| A bulb goes offline | It reconnects automatically and delivers any command it missed in the last 10 s. |
| A bad firmware update | It goes back to the previous firmware. |

### Things to check

| Symptom | Try this |
|---|---|
| Upload fails / no port | See "If the upload fails" in section 4. |
| No `ESP32` Wi-Fi network appears | It only appears when it has no Wi-Fi settings, or can't join your Wi-Fi. Open the serial monitor to see what it's doing. To start over, hold the board's BOOT button (XIAO: **B**) for **5 seconds** while it's running. |
| "Wrong AiDot email or password" | Check them in the AiDot app, and make sure the **country** matches. |
| Bulbs show **Offline** | Is the bulb powered at the wall switch? Is it on the same Wi-Fi as the ESP32 (not a guest network)? Press **Re-sync bulbs from AiDot**. The serial monitor shows `[bulb name]` lines explaining why. |
| A bulb is missing from the list | Add it in the AiDot app (not only in Google / Apple Home), then press **Re-sync**. Only bulbs in AiDot "homes" you **own** are listed. |
| Clockwise makes it dimmer | Knob page → tick **Reverse direction** → Save. |
| Knob does nothing | Check the wiring with the Knob page's Live box. Is **+** on 3V3 and GND on GND? Are CLK and DT swapped? (That only reverses the direction.) |
| One click moves 2 steps, or it needs 2 clicks per step | Knob page → **Encoder type**: try the other option. |
| Clicks are ignored | **Click guard** may be too long for you; lower it on the Knob page. |
| Remote won't pair | Press **Pair a remote** first, then hold a remote button for ~10 s until the light blinks fast. Move it closer. If the battery is low, replace it. |
| Remote paired but presses do nothing | Look at the Remote page's Live box. If nothing shows, re-pair it. If presses show but the wrong bulb reacts, change the actions. |
| Remote stops working after weeks unused | Pair it again (Remote page → Pair a remote). |
| Forgot the IP address | Open the other box in the same home (its page links to this one), check your router's device list (named after the box, or `aidot`), try `http://<name>.local/`, or watch the serial monitor while it starts. |
| A box is missing from the shared page | All boxes must be on the same Wi-Fi network (not a guest network) and running the same firmware version or newer than the one that added home groups. Some routers block devices from talking to each other ("AP/client isolation"); turn that off. |

**Start over completely:** hold the board's **BOOT** button (XIAO: **B**) for 5 seconds while it's running, or press **Erase everything** in Settings. It wipes Wi-Fi, login, bulbs, knob and remote settings, then restarts in setup mode.

The board's own LEDs are kept off. The red power LED on classic ESP32 boards is hard-wired on.

## 11. Technical details

### HTTP API (for scripts and other automations)

| Request | Does |
|---|---|
| `GET /api/state` | `box` (this box's name), `acct` (short fingerprint of its AiDot account, used to group boxes; not the email), `peers` (other boxes in the home: `name`, `ip`, `host`, `board`, `version`) and `bulbs`: `id`, `name`, `online`, `on`, `bri` (1–100) |
| `POST /api/set?i=0&on=1` | bulb 0 on (`on=0` = off) |
| `POST /api/set?i=0&bri=40` | bulb 0 to 40% (also turns it on) |
| `POST /api/set?i=all&on=0` | every bulb off |
| `POST /api/refresh` | re-download the bulb list from the AiDot cloud |
| `GET /api/knob` | what the knob controls, its last input, and the count of ignored noise steps |
| `GET /api/remote` | (C6) Zigbee status, paired remotes, last button press |
| `GET /api/ota` | `box`, firmware `version`, `board`, `latest` on GitHub, `update_available`, `auto`, `status`, `uptime_s`, `free_heap`, `checks_for_home` (true on the box that polls GitHub), `peers` |
| `POST /update/check` | ask GitHub for the latest release now |
| `POST /update/install` | download and install the latest release now (restarts) |
| `POST /update/all` | this box and every other box in the home install the latest release now |
| `POST /update/upload` | install a firmware `.bin` (multipart form field `fw`; restarts) |

`i` is the bulb's position in the list, starting at 0.

The other boxes in the home may call `/api/state` and `/api/set` from their own pages (CORS is allowed only for their addresses). `/api/set` only takes POST (`curl -X POST 'http://emily.local/api/set?i=all&on=0'`), so another website can't switch lights with a plain link. The shared page and the dashboard send each light's commands to a box that can reach it right now.

### Home group (boxes finding each other)

Every 20 s each box broadcasts a one-line JSON "hello" to UDP port **46667** on its Wi-Fi: `{"app":"aidot-knob","t":"hi","id":"<MAC>","name":"Kim","host":"kim","env":"xiao-esp32c6","ver":"v1.0.3","latest":"v1.0.3"}`. A box that hasn't said hello for 75 s is dropped. The online box with the lowest `id` polls GitHub every 5 minutes. When any box hears a `latest` newer than it knows, it checks GitHub itself (at most once a minute) and installs its own board's file. `"t":"go"` (sent by **Update all**) makes every box install now. `"t":"bc","b":["<bulb id>",…]` means "I just changed these lights": a box on the same AiDot account that's connected to them asks them for their state 0.7 s later, so its page, knob and remote never work from an old state. A forged packet can only make a box check GitHub, install the newest real release from this repo, or ask a bulb for its state.

The lead box (the online box with the lowest `id`) also adds the mDNS name `lights` for itself, 5 s after becoming the lead, and removes it when another box takes over that role. So `http://lights.local` always reaches a running box.

### Bulb protocol (ported from Home Assistant's `aidot` integration / python-aidot 0.3.59)

| Step | Protocol |
|---|---|
| Cloud login | `POST https://prod-{us,eu,jp}-api.arnoo.com/v35/users/loginWithFreeVerification`, with the password RSA-PKCS#1 v1.5-encrypted using AiDot's public key |
| Bulb list | `GET /houses`, then `GET /devices?houseId=…`. Keeps lights that have an `aesKey`. The list is saved in flash. |
| Find bulbs | AES-256-ECB JSON `devDiscoveryReq` broadcast to UDP port 6666. Bulbs reply with their device ID. |
| Control | TCP port 10000. Frame = `0x1EED`, int16 type, int32 length, then AES-128-ECB(JSON). `loginReq` first, then `setDevAttrReq {"OnOff":0/1,"Dimming":1–100}`, confirmed with `getDevAttrReq`. Every 20 s it asks each bulb for its state (`getDevAttrReq`), which keeps the connection alive and catches changes made from the AiDot app. A bulb that drops off (e.g. switched off at the wall) is retried after 5, 10 and 20 s, then as soon as it answers the discovery broadcast (sent every 15 s while a bulb is offline), with a 2-minute backup retry. |

### Zigbee remote (ported from Home Assistant ZHA + [zha-quirks](https://github.com/zigpy/zha-device-handlers) `tuya/ts0043.py`)

| Step | Protocol |
|---|---|
| Network | The C6 is the Zigbee **coordinator** (Espressif Zigbee SDK / ZBOSS). It uses channel 15, 20 or 25, between Wi-Fi channels 1/6/11. Wi-Fi and Zigbee share the radio through ESP-IDF coexistence, so on the C6 Wi-Fi power saving stays on (Zigbee can only listen while Wi-Fi isn't using the radio). The classic boards turn it off for the fastest replies. |
| Join | The Tuya "magic spell": a Basic-cluster read of attributes `0x0004, 0x0000, 0x0001, 0x0005, 0x0007, 0xFFFE`. Then On/Off attribute `0x8004` is set to `1` (event mode). |
| Press | Tuya command `0xFD` on the On/Off cluster (`0x0006`). The source endpoint is the button (1–3), and payload byte 0 is `0` single, `1` double, `2` hold. The ESP32 replies with a ZCL Default Response and drops repeated sequence numbers. Standard On/Off/Toggle commands count as a single press. |

### Files

| File | Contents |
|---|---|
| `esp32_aidot/esp32_aidot.ino` | Wi-Fi, setup portal, settings storage, web pages and API, fail-safes |
| `esp32_aidot/aidot_bulb.h` | LAN discovery, the TCP connection to each bulb, delivery check and resend |
| `esp32_aidot/knob.h` | Rotary encoder: interrupt decoder with noise filters, button click/double/hold, speed-based steps |
| `esp32_aidot/ota.h` | Firmware updates: GitHub Releases check, install, 60-second rollback guard |
| `esp32_aidot/cloud.h` | Remote access: MQTT connection to your broker (Espressif's esp-mqtt, TLS verified with the built-in CA bundle), state publishing, commands from the dashboard |
| `docs/index.html` | The remote dashboard, served by GitHub Pages (uses the bundled [MQTT.js](https://github.com/mqttjs/MQTT.js), MIT licence, in `docs/vendor/`) |
| `esp32_aidot/home.h` | Home group: boxes on the same Wi-Fi find each other, share update news, box names, `.local` addresses and `lights.local` |
| `esp32_aidot/zigbee_remote.h` | (C6 only) Zigbee coordinator, Tuya remote setup, button-press decoding |
| `esp32_aidot/remote.h` | (C6 only) Remote button → action/bulb settings, paired-remote list |
| `esp32_aidot/aidot_cloud.h` | AiDot cloud login and bulb list |
| `esp32_aidot/aidot_crypto.h` | Self-contained AES-ECB and RSA-encrypt (builds on every ESP32 Arduino core, 2.x–4.x) |
| `esp32_aidot/web_pages.h` | Web page styling and the lights page |
| `esp32_aidot/countries.h` | Country → cloud region table (from python-aidot) |
| `partitions_zigbee.csv` | Flash layout for the C6: two app slots for updates plus Zigbee storage |
| `.github/workflows/release.yml` | Builds every board and publishes a Release when a `v*` tag is pushed |
| `tools/knob_test/` | Stand-alone knob wiring test |
| `tools/test_crypto.py` | Checks the crypto code against python-aidot (`pip install ziglang cryptography`, then `python tools/test_crypto.py`) |

### Remote access protocol (MQTT)

Each box connects to `mqtts://<broker>:8883` as client `aidot-<box id>` (box id = Wi-Fi MAC address, 12 hex digits) and uses these topics:

| Topic | Direction | Content |
|---|---|---|
| `aidot/<box id>/state` | box → dashboard, retained | The same JSON as `GET /api/state` (box name, account fingerprint, knob, bulbs…). Sent on every change, at least once a minute. |
| `aidot/<box id>/online` | box → dashboard, retained | `1` when connected; the broker sets `0` (last will) when the box drops off |
| `aidot/<box id>/set` | dashboard → box | `{"i":"all","on":1}`, `{"i":0,"bri":40}` (same meaning as `/api/set`), or `{"cmd":"update"}` to install the newest release now |

The MQTT client runs in its own task at the same priority as the main loop, so a reconnect never freezes the knob. Settings are stored in the `cloud` namespace.

### Privacy and security notes

- The repo contains **no personal settings**. Your Wi-Fi and AiDot login are typed into the ESP32's setup page and stored only in its flash, so that "Re-sync" works. The only fixed values in the code are AiDot's public app ID and public key, which are the same ones Home Assistant uses.
- The web pages have no login, so anyone on your Wi-Fi can switch the lights or upload firmware. That's the same trust level as the AiDot app on your network.
- Other websites can't use the box through your browser: anything that changes something (switching lights, settings, erasing, firmware upload) is refused unless it comes from the box's own pages, another box's pages or lights.local. Scripts and `curl` on the home network still work.
- Remote access goes only through your own broker login. The box checks the broker's TLS certificate, and the dashboard connects over secure WebSockets. Password guessing is slowed to 10 tries a minute per internet address (see the rate-limiting note above), so use a long password. Anyone with that login can switch the lights and trigger an update (of the real release from this repo, nothing else).
- Updates are fetched over HTTPS with GitHub's certificate checked (the ESP32's built-in list of trusted certificate authorities), so only firmware really published in this repo's Releases is installed. The AiDot cloud login (used only at setup and for **Re-sync bulbs**) still skips the certificate check; the password is RSA-encrypted before it's sent.

### Limitations

- Kim's and Chris's boxes share an account, so both connect to the same bulbs. **Not yet tested:** whether these bulbs allow two local connections at once. If one box keeps showing a shared bulb as offline while the other controls it fine, that's the reason, and the boxes would need to split the shared bulbs between them.
- Up to 12 bulbs and 8 remotes. On/off and brightness only (no colour or effects, on purpose).
- The Zigbee remote code follows the ZHA/zha-quirks protocol and compiles against the Espressif Zigbee SDK, but it hasn't been tested with a physical TS0043 yet. The serial monitor shows `[zigbee]` and `[remote]` lines for joins and presses.

## 12. Command-line guide (for scripts and AI agents)

Everything below works from a terminal without the Arduino IDE or VS Code. It only needs Python 3 and PlatformIO Core.

### Install the tools

```bash
python3 -m pip install --user platformio   # or: pipx install platformio
pio --version                              # PlatformIO Core 6.x
```

The `xiao-esp32c6` env uses the [pioarduino](https://github.com/pioarduino/platform-espressif32) platform (pinned in `platformio.ini`). It downloads itself on the first build. That first build makes a Python virtualenv in `~/.platformio/penv` using `python3 -m venv`. If that fails ("ensurepip is not available"), install `python3-venv`, or create it yourself with `virtualenv ~/.platformio/penv && ~/.platformio/penv/bin/pip install platformio`.

### Build

Run these from the repo root:

```bash
pio run -e esp32dev        # Emily's and Chris's boxes -> .pio/build/esp32dev/firmware.bin
pio run -e xiao-esp32c6    # Kim's box (XIAO C6)        -> .pio/build/xiao-esp32c6/firmware.bin
pio run                    # default env (esp32dev)
```

A build is good when it ends with `[SUCCESS]`. Check `Flash:` in the output: the app partition is 1.9 MB (C6: 1.94 MB), so stay under ~95%.

Local builds report version `dev`. To embed a version, set `PLATFORMIO_BUILD_FLAGS='-DFW_VERSION=\"v1.2.3\"'`.

### Flash over USB (first install, or a board that won't boot)

```bash
pio device list                                      # find the port, e.g. /dev/ttyUSB0, /dev/ttyACM0, COM5
pio run -e esp32dev -t upload --upload-port /dev/ttyUSB0
pio run -e xiao-esp32c6 -t upload --upload-port /dev/ttyACM0
pio device monitor -b 115200 -p /dev/ttyUSB0        # serial log (Ctrl+C to quit)
```

- An upload writes the bootloader, partition table and app. **Settings stored on the board are kept.**
- To wipe the whole flash (settings too) before uploading: `pio run -e <env> -t erase`.
- If it can't connect, put the board into download mode and retry: XIAO, hold **B** while plugging in USB; classic ESP32, hold **BOOT** while it says "Connecting…".
- The serial log prints the IP address (`[wifi] connected, IP …`), the firmware version (`[ota] firmware …`), and lines tagged `[bulb name]`, `[knob]`, `[zigbee]`, `[remote]` and `[ota]`.

### Update over Wi-Fi (no cable)

The board has to be reachable on its LAN, at `http://<ip>` or `http://<name>.local` (`kim.local`, `chris.local`, `aidot.local`). **From outside the house, publish a release instead** (next section): the boxes pull it from GitHub within ~5 minutes.

```bash
IP=192.168.1.57

# what is it running?
curl -s http://$IP/api/ota
# {"version":"v1.0.1","board":"esp32dev","latest":"v1.0.2","update_available":true,...}

# push a local build (checks the image, installs, restarts in ~1 s)
curl -fsS -F "fw=@.pio/build/esp32dev/firmware.bin" http://$IP/update/upload -o /dev/null && echo installed

# or make it pull the latest GitHub release right now
curl -fsS -X POST http://$IP/update/check   -o /dev/null
curl -fsS -X POST http://$IP/update/install -o /dev/null
# ...or every box in that home at once
curl -fsS -X POST http://$IP/update/all     -o /dev/null

# wait for it to come back, then confirm the version
sleep 30; curl -s http://$IP/api/ota
```

- **Upload the right file for the board:** `esp32dev` to Emily's and Chris's ESP32s, `xiao-esp32c6` to Kim's XIAO. A file for the wrong chip is refused (`/update/upload` returns HTTP 500) and nothing changes.
- **A new firmware is on probation for 60 s.** If it crashes or reboots in that time, the board rolls back to the previous firmware by itself. So after an update, check `/api/ota` and make sure `uptime_s` gets past 60 on the new `version`.
- The upload works in setup / safe mode too, as long as you can reach the board. In setup mode, join its `ESP32` Wi-Fi and use IP `192.168.4.1`.

### Publish a release (updates every box, anywhere, within ~5 minutes)

```bash
git tag v1.0.2 && git push origin v1.0.2               # triggers .github/workflows/release.yml
# or, without a local tag:
gh workflow run release.yml -f tag=v1.0.2

gh run watch                                           # follow the build
gh release view v1.0.2                                 # should list 4 firmware-*.bin files
```

- Tags must look like `vX.Y.Z` and be higher than the last release. Boards never move to a lower version.
- Works from anywhere: you don't need to be on any box's Wi-Fi. The build takes ~3 minutes; then each home's checking box sees it within 5 minutes and tells the others, and each installs once its knob/remote has been idle for a minute. To skip the idle wait while on a home's Wi-Fi, `POST /update/all` to any box there.
- To confirm from outside the house you can't query the boxes; check again next time you're on their Wi-Fi with `curl -s http://kim.local/api/ota` (its `peers` list shows the other box's version too).
- Boards flashed with a local `dev` build don't auto-update; use `/update/install` or `/update/upload`.

### Before you push code: checklist

1. `pio run -e esp32dev && pio run -e xiao-esp32c6`: both must say `[SUCCESS]`, with no new warnings.
2. Don't commit secrets. Wi-Fi and AiDot logins are only ever entered on the device's setup page, never in code or `platformio.ini`.
3. Keep `esp32dev` behaving the same for Emily. The Zigbee/remote code sits behind `#if HAS_ZIGBEE_REMOTE`, which is only on for the C6 build.
4. Don't change the `nvs` partition or the settings key names (`aidot`, `knob`, `remote`, `ota`, `cloud`, `zb` namespaces), or boards in the field lose their settings on update.
5. Never change `partitions_zigbee.csv` (or the `min_spiffs.csv` choice) once boards are in use: the partition table isn't updated over the air, so a new layout would need every box re-flashed by USB.
6. Don't change the home-group or MQTT message formats (UDP 46667) in a way older boxes can't read: during an update, boxes on old and new versions talk to each other.
7. Bump the version tag to release.

## Credits

Based on the Home Assistant `aidot` integration (Apache-2.0), `python-aidot` (MIT), and ZHA / `zha-quirks` (Apache-2.0) for the Zigbee remote. Not affiliated with AiDot, Linkind or MOES.
