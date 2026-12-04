# XIAO ESP32-C5 9 Smart Home Tools: Beginner's Flashing & Home Assistant Guide

**English** | [简体中文](README_CN.md)

This step-by-step guide is written for everyday smart home users who want to take one (or several) **XIAO ESP32-C5** boards and connect their home devices into **Home Assistant**—without touching code, soldering wires, or studying wireless protocols. Everything is done through browser buttons and Home Assistant menus.

> **Core Rule: 1 Board = 1 Dedicated Tool.**  
> Each XIAO ESP32-C5 flashes and runs **one** of the 9 firmware roles below at a time. Want to repurpose a board later? Just plug it back into your computer and click Install on another card—it overwrites cleanly in one minute.

---

## 1. Quick Selector: Which Tool Matches Your Devices?

| What Devices You Have / What You Want to Do | Firmware Role to Flash | Where to Plug It In | How Many C5 Boards |
| --- | --- | --- | --- |
| You have **Zigbee devices** (thermometers, contact sensors, motion sensors, switches/plugs/bulbs with a Zigbee logo—e.g., Aqara, Xiaomi, Tuya, IKEA, SONOFF) for direct HA integration | **T1 · Wireless Zigbee 3.0 Gateway** | Plug into any USB wall charger in your living room | 1 board |
| You have **Thread / Matter devices** (bulbs, smart plugs, door sensors, or locks with a Thread or Matter logo) and your HA host has a free USB port | **T2 · USB Thread Border Stick** *(easiest & most reliable)* | Plug directly into a USB port on your Home Assistant host | 1 board |
| You have **Bluetooth thermometers**, or want **room-follow lighting** using your phone, watch, or Bluetooth tag ("turn on the light in whichever room I walk into") | **T3 · 5G BLE Proxy & Room Node** | Plug into a standard USB wall charger in each room | 1 per room |
| You have **Thread devices**, and your HA runs inside a VM / NAS or is locked inside a metal cabinet where plugging in a USB stick is inconvenient | **T4 · 5G Wireless Thread Border Router** | Plug into any USB wall charger in your living room | 1 board |
| You want a **wire-free bedside or desk remote button** (single-click light toggle, double-click all-off, long-press scene—instant response) | **T5 · 5G Wireless Bridge** + **Companion Wireless Button** | T5 in a wall charger; Button in a power bank or bedside charger | 2 boards (1 receiver + 1 button) |
| Far bedrooms or balconies sit behind thick walls and your **Zigbee door/temp sensors keep dropping offline** | **T6 · Zigbee 3.0 Wall Signal Repeater** | Plug into a hallway USB wall charger halfway between | 1–2 as needed |
| Far-room **Thread / Matter bulbs or locks have weak signal or slow response** | **T7 · Thread Mesh Signal Repeater** | Write credential over computer USB once, then plug into a hallway charger | 1–2 as needed |
| You have **zero sensors** on hand and want a bare C5 board to detect whether someone is walking in a room | **T8 · Sensorless Wi‑Fi Wave Motion** | Plug into a corner USB wall charger in that room | 1 per room |
| Devices occasionally lag and you want to see **how crowded nearby Wi‑Fi is and which Zigbee & Thread channels are cleanest** | **T9 · Dual-Band RF Spectrum Doctor** | Plug into any USB wall charger in your living room | 1 board |

---

## 2. Three Quick Prep Steps Before You Start (One-Time Only)

### 1. Snap On the Included Black Patch Antenna (Essential!)
Take the black flexible patch antenna out of your XIAO ESP32-C5 box, align its tiny round gold ring over the round gold connector on the board, and press straight down until you feel a gentle **click**. Without the antenna attached, wireless range is under half a meter; with it snapped on, it covers rooms through walls.

### 2. Use a Data-Capable USB Type-C Cable + Desktop Chrome or Edge
- Use a phone data cable or any USB-C cable confirmed to carry data (charge-only cables bundled with desk fans cannot transfer firmware).
- Browser flashing uses Web Serial—open the flasher page in desktop **Chrome** or **Edge** (Safari and mobile browsers do not support serial flashing).

### 3. Install the `Seeed HA Discovery` Integration Once (Used by T1 / T3 / T4 / T5 / T8 / T9)
If you plan to use any of the six 5 GHz Wi‑Fi tools (**T1, T3, T4, T5, T8, T9**), install this integration once in Home Assistant (skip if already installed):
- **Option A (via HACS)**: In Home Assistant, open `HACS` → top-right `⋮` → `Custom repositories` → enter `https://github.com/Seeed-Projects/Seeed-Homeassistant-Discovery` and choose `Integration` → install **Seeed HA Discovery** → restart Home Assistant.
- **Option B (Manual folder copy)**: Copy the `Seeed-Homeassistant-Discovery/custom_components/seeed_ha_discovery` folder into your Home Assistant `config/custom_components/seeed_ha_discovery` directory → restart Home Assistant.

---

## 3. Universal Flashing & Wi‑Fi Setup (Same First Step for Every Tool)

### Step 1: 1-Click Browser Flash (~1 Minute)
1. Plug the XIAO ESP32-C5 into your computer's USB port.
2. Open the Web Flasher in desktop Chrome or Edge (local preview: `http://localhost:8090/flasher/#xiao-c5-suite`, or the hosted GitHub Pages URL).
3. Find your target card (`T1` – `T9`) and click the green **"Install Firmware"** or **"Install & Configure 5G Wi‑Fi"** button.
4. In the browser popup, select the serial port containing **`USB JTAG/serial debug unit`** and click **Connect**.
   > 💡 **Don't see that port?** First try another USB-C data cable. If it still doesn't show up, hold down the tiny **`BOOT`** button (`B`) on the board while plugging in the USB cable, then release `BOOT`—the port will appear right away.
5. Click **`Install ...`** → check **`Erase device`** → click **`Install`**, and wait about a minute until `Installation complete!` appears.

### Step 2: Connect 5 GHz Wi‑Fi & Add to Home Assistant (Only for T1 / T3 / T4 / T5 / T8 / T9)
> `T2, T6, T7` do not use Wi‑Fi—skip straight to their chapters in Section 4 after flashing.

1. **Select your home Wi‑Fi in the auto-opened setup dialog (Recommended)**: Right when flashing completes, the dialog automatically opens **`Configure Wi-Fi`** and lists nearby **2.4 GHz and 5 GHz Wi‑Fi** networks (pick 5 GHz when available for cleanest wireless separation) → enter your password and click **`Connect`**. Once connected, click **`Visit Device`** (or **`Visit`** later in Home Assistant) to open the board's live status and control page:

   ![Built-in Local Device Status & Control Portal](assets/device-visit-portal.png)

   > 💡 **Closed the popup by accident?** On your phone or computer Wi‑Fi list, connect to the open hotspot **`Seeed-C5-xxx`** (no password), open `http://192.168.4.1` in a browser, enter your 2.4G / 5G Wi‑Fi SSID and password, and click Save.
2. **1-Click Claim & Control in Home Assistant**: Open Home Assistant → **`Settings` → `Devices & Services`**. At the top under **`Discovered`**, a blue **`Seeed HA Discovery`** card appears automatically → click **`Configure` → `Submit`**, assign its room, and you're done! Inside the device page, click **`Visit`** under **`Device info`** on the left to open the board's local portal anytime, toggle switches under **`Controls`** in the center, and view live radio & role telemetry under **`Sensors`**:

   ![Home Assistant Device Page Reference (Left Visit Link & Center Controls)](assets/ha-device-overview.png)

### Understanding the Single Yellow Light & Tiny Button (All Tools)
- **Yellow LED blinking slowly**: Waiting for Wi‑Fi setup, or searching to join a Zigbee / Thread network.
- **Yellow LED solid ON**: Connected and working normally.
- **Factory reset network settings**: While powered on, hold the tiny **`BOOT`** button (`B`) for **5 full seconds** and release—the board clears its saved wireless configuration and restarts fresh.

---

## 4. Step-by-Step Setup & Testing for Each of the 9 Tools

---

### [T1] 5G Zigbee 3.0 Direct Gateway — Connect Zigbee Devices Straight into Seeed HA Discovery

- **When to use it**: You have Aqara, Xiaomi, Tuya, IKEA, or SONOFF thermometers, door sensors, motion sensors, plugs, switches, or bulbs marked **Zigbee**, for direct Home Assistant integration over 2.4G / 5G Wi‑Fi via `Seeed HA Discovery`.
- **Step-by-step instructions**:
  1. **Flash & join 5 GHz Wi‑Fi**: Click the green button on card **T1** → enter your home **5 GHz Wi‑Fi** in the popup → unplug and plug C5 into any living-room USB wall charger (yellow LED turns solid ON).
  2. **1-Click claim in Home Assistant**: Open HA **`Settings` → `Devices & Services`** and click **`Configure`** on the auto-discovered **`XIAO C5 5G Zigbee Gateway`**.
  3. **Pair your Zigbee devices & test**:
     - Turn on **`Permit Join (10 min)`** on the `XIAO C5 5G Zigbee Gateway` device page in HA. The same switch is available on the board's local page via **`Visit`**. The yellow LED blinks during the 10-minute pairing window.
     - Put the Zigbee device in pairing mode. On the SONOFF SNZB-01P, hold the pairing button under the back cover for 5 seconds until the red LED blinks slowly. The LED turns solid for about 3 seconds once the button joins.
     - **`Paired Zigbee Devices`** counts the device when the gateway receives its join notification, and **`Last Zigbee Event`** shows `Joined 0x…`. The gateway then reads the model and adds the available entities. Once the gateway reports `SNZB-01P actions ready`, press the front button and check its **`Action`** entity for `single`, `double`, or `long`.
  4. **Find child devices and use them in automations**
     - With T1 firmware 1.0.4 and Seeed HA Discovery 3.10.5 or later, open **Settings → Devices & services → Seeed HA Discovery → Devices**. Each paired Zigbee accessory has its own device page linked to the gateway. On upgrade, existing entities move to their child device pages and retain their entity IDs.
     - A wireless button's device page has a **`Button`** event entity. Each report updates its timestamp, including consecutive identical gestures. Add a **State** trigger on this event entity. Check `event_type` for `single_press`, `multi_press`, or `long_press_start`. A double press has `press_count` set to `2`. Use numeric state triggers for values such as temperature, and state triggers for switches and contact sensors.
     - To check delivery, open the action entity in **Developer tools → States**. The `single_count`, `double_count`, and `long_count` attributes count actions the gateway has received since startup. The `lqi` attribute is the Zigbee link quality of the latest action.
     - The gateway reads supported battery percentage and voltage when a battery-powered accessory joins or wakes up. After pairing or updating T1, press the front button on the SNZB-01P to wake it. The readings appear on its device page after it replies.
- **Advanced option (Zigbee2MQTT USB stick)**: If you already run Zigbee2MQTT and prefer a dedicated USB dongle, expand card T1's drawer on the Web Flasher to flash the optional **USB Zigbee2MQTT Stick** firmware instead.

---

### [T2] USB Thread Border Stick — Connect Your Thread / Matter Devices to HA

- **When to use it**: You have smart bulbs, plugs, door sensors, or locks carrying a **Thread** or **Matter** (Matter-over-Thread) badge, and your HA machine has an open USB port.
- **Step-by-step instructions**:
  1. **Flash & plug into your HA host**: Flash **T2** in the browser, unplug it, and **plug it into a USB port on your Home Assistant machine** (yellow LED turns solid ON).
  2. **Bind HA's official add-ons**:
     - Open HA **`Settings` → `Add-ons` → `Add-on Store`**, install and start **`Matter Server`**, and install **`OpenThread Border Router`**;
     - Open `OpenThread Border Router` → **`Configuration`** tab:
       - **`device`**: select the dropdown entry containing `Espressif_USB_JTAG_serial_debug_unit`;
       - **`baudrate`**: choose `460800`;
       - **`flow_control` (Hardware flow control)**: turn **OFF**;
       - **`channel`**: choose `25` (cleanly separated from T1 Zigbee on channel `20`);
     - Click **Save**, go back to **Info**, and click **Start**.
  3. **Sync your home Thread credential to your phone**:
     - Wait 30 seconds, then open HA **`Settings` → `Devices & Services` → `Thread` → `Configure`** and make sure the new OpenThread network is listed under **Preferred network** (click *Make preferred* if needed);
     - Open the **Home Assistant Companion App** on your phone → `Settings` → `Companion App` → `Troubleshooting` → tap **`Sync Thread credentials`**.
  4. **Scan QR code to add your Thread device (Test)**:
     - Power on your Matter-over-Thread bulb or plug;
     - In the **Home Assistant phone app**, go to `Settings` → `Devices & Services` → bottom-right **`Add Integration` → `Add Matter device`**;
     - Scan the **Matter QR code** on the device or manual—within ~30 seconds it joins and you can toggle it right from HA!

---

### [T3] 5G BLE Proxy & Room Node — Read BLE Sensors + Room-Follow Lighting

- **When to use it**:
  1. Pull room Bluetooth thermometers / door sensors (BTHome broadcast format) into HA over uncongested 5 GHz Wi‑Fi;
  2. Plug one into each room (living room, study, bedroom) so HA automatically knows **which room you're in** from your phone, watch, or Bluetooth tag—turning lights on as you enter and off after you leave.
- **Step-by-step instructions**:
  1. **Flash, join 5 GHz Wi‑Fi & claim in HA**: Follow Section 3 to flash **T3**, enter your **5 GHz Wi‑Fi** in the popup, click `Configure` in HA `Settings → Devices & Services`, name it after its room (e.g., `Study C5 BLE`), and plug it into a USB charger in that room.
  2. **Use Case 1 — Zero-pairing Bluetooth thermometers (Test)**:
     - Place any unencrypted BTHome v2 Bluetooth sensor (such as a Xiaomi thermometer running open BTHome firmware or a Shelly BLU sensor) in the room;
     - **No pairing button needed**—wait 5–10 seconds and open this T3 device in HA to see temperature, humidity, battery, and signal entities created automatically!
  3. **Use Case 2 — Register your phone or tag for room presence**:
     - In HA, open this T3 device and click **`Visit`** under Device Info (opens its built-in web page `http://<board-IP>/`);
     - Scroll down to **`Tracked Devices (Room Presence)`**:
       - **Left box (label)**: enter a short name like `xiaodu_phone` (⚠️ **Important: use the exact same label on every room's T3**);
       - **Right box (device identifier)**—pick one of three options:
         - **Fixed-MAC Bluetooth tag / band (simplest)**: hold the tag right next to the C5 for 5 seconds, refresh the board page, and copy the `AA:BB:CC:DD:EE:FF` address shown in `Nearest Beacon MAC` into the right box;
         - **Android phone**: in the Home Assistant phone app → `Settings` → `Companion App` → `Manage Sensors` → enable **`BLE Transmitter`** under Bluetooth Sensors, and copy its `UUID` (`xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx`) into the right box;
         - **iPhone / Apple Watch**: paste the device's 32-character hex Identity Resolving Key (`IRK`);
     - Click **`Save Tracked Devices`**—the board restarts automatically.
     - **Verify room tracking**: back on the HA device page, a new **`Tracked xiaodu_phone RSSI`** sensor appears (closer = higher number, e.g. `-50 dBm`; away for >15s = `-100 dBm`). Walk between two rooms with T3 nodes and watch the two numbers trade places!
     - **Turn on automatic room lighting**: add `home-assistant/room_presence_template.yaml` to your HA config to create the current-room sensor, and copy `blueprint_room_follow.yaml` into `config/blueprints/automation/seeed/` to select your room and light in HA `Automations → Blueprints`.

---

### [T4] 5G Wireless Thread Border Router — Wall-Plug Thread Gateway (No Host USB Needed)

- **When to use it**: You want to connect Thread devices, while your Home Assistant runs in a VM / NAS or sits locked inside a metal enclosure where plugging in T2 is impractical—plug a **T4** C5 into a living-room USB charger instead.
- **Step-by-step instructions**:
  1. **Flash, join 5 GHz Wi‑Fi & claim in HA**: Make sure IPv6 is enabled on your home router; flash **T4**, join **5 GHz Wi‑Fi** in the popup, add it in HA `Settings → Devices & Services`, and plug it into a living-room USB charger.
  2. **Pick one of two modes**:
     - **No existing Thread network at home**: as soon as it connects to 5 GHz Wi‑Fi, it automatically forms a fresh Thread network on Channel 25—once `Thread Role` shows `leader` in HA, it's ready.
     - **Join an existing HA Thread network (what the input box on the board's web page is for!)**:
       1. Open HA **`Settings` → `Devices & Services` → `Thread` → `Configure`** → click the **`ⓘ`** icon on your Preferred Network card → copy the long `0e080000...` hex string (`Active dataset TLV`);
       2. Click **`Visit`** on the T4 device in HA, paste that string into **`Join Existing HA Thread Network (TLV)`**, and submit;
       3. Within seconds `Thread Role` changes to `router` or `leader` and `Thread Network Name` matches your home mesh!

---

### [T5] 5G Instant Wireless Bridge + Companion Button — Wire-Free Smart Scene Button

- **When to use it**: Need a bedside all-lights-off button or an under-desk toggle switch without wiring? Use **2 C5 boards**: Board #1 runs **T5** on a wall charger as the receiver; Board #2 runs the **Companion Wireless Button** firmware on a power bank or charger—zero Wi‑Fi password or pairing on the button, millisecond response in HA!
- **Step-by-step setup & test**:
  1. **Flash Board #1 (Bridge Receiver)**: Click the main green button on card **T5** → join your **5 GHz Wi‑Fi** → add `XIAO C5 5G ESP-NOW Bridge` in HA `Settings → Devices & Services` and leave it powered on.
  2. **Flash Board #2 (Wireless Button)**:
     - Plug your 2nd C5 into the computer;
     - Expand the drawer at the bottom of card **T5** (**`🔘 Flash Companion Button (Board #2) & Test in HA`**) and click **`🔘 Flash Wireless Button Firmware (Board #2)`**;
     - **No Wi‑Fi setup needed!** Leave it plugged into USB or a power bank.
  3. **Press the button & watch HA update live (Test)**:
     - Open Board #1's device page in HA and watch **`Last Button Action`** while pressing the tiny **`BOOT`** button (`B`) on Board #2:
       - **Single click** → jumps to **`single_press`**;
       - **Double click** → jumps to **`double_press`**;
       - **Hold ~1 second** → jumps to **`long_press`**;
       - After 1 second it automatically resets to `idle` so repeated clicks always fire cleanly (a single blink on Board #2 means delivered; 3 quick blinks mean Board #1 isn't powered on nearby).
  4. **Bind a light in HA**:
     - Open HA **`Settings` → `Automations & Scenes` → `Create Automation` → `Create new automation`**;
     - **When (Trigger)**: `Entity` → `State` → pick `Last Button Action` → **To**: type `single_press`;
     - **Then do (Action)**: `Light` → `Toggle` → choose your room light → **Save**! You can bind `double_press` and `long_press` to two more scenes the same way.

---

### [T6] Zigbee 3.0 Wall Signal Repeater — Fix Offline Far-Room Zigbee Sensors in 3 Seconds

- **When to use it**: You already have **T1** (or another Zigbee gateway) running, and sensors behind two concrete walls keep dropping offline—plug a **T6** C5 into a hallway outlet halfway between to relay their signal.
- **Step-by-step instructions (no Wi‑Fi needed)**:
  1. Flash **T6** in the browser, unplug it, and plug it into a hallway USB wall charger—the **yellow LED blinks slowly** (searching for a Zigbee network).
  2. In HA, open **`Zigbee2MQTT`** and click **`Permit join (All)`** at the top (or in `ZHA`, open `Settings → Devices & Services → Zigbee Home Automation → Add Device`).
  3. **Wait 3 seconds**: the yellow LED turns **solid ON** and **`XIAO-C5-ZB-Repeater`** pops up in HA!
  4. **Verify**: toggle its switch in HA—the yellow LED on the hallway board turns on and off so you always know which outlet it's in, and weak far-room sensors will start routing through it automatically.

---

### [T7] Thread Mesh Signal Repeater — 1-Click USB Credential Write to Eliminate Dead Zones

- **When to use it**: You already have a Thread network (**T2**, **T4**, Apple TV, or HomePod mini) and want a high-power hallway repeater so far-room Matter-over-Thread bulbs or locks stay rock solid.
- **Step-by-step instructions (where card T7's paste box is used!)**:
  1. **Keep USB plugged in right after flashing**: Click **"Step 1 · Install Firmware"** on card **T7**, close the finish dialog, and **leave the C5 plugged into your computer's USB port** (yellow LED blinks slowly).
  2. **Copy your home Thread credential from HA**:
     - Open HA **`Settings` → `Devices & Services` → `Thread` → `Configure`**;
     - Click the **`ⓘ`** icon at the top-right of your **Preferred network** card;
     - Copy the entire `0e080000...` hex string shown under **`Active dataset TLV`**.
  3. **Write it in 1 click on the flasher page**:
     - Expand **`🔑 Step 2 · 1-Click Write HA Thread Credential (USB)`** at the bottom of card **T7**;
     - Paste the hex string into the box, click **`Write TLV to C5 via USB`**, and select the `USB JTAG/serial debug unit` port.
  4. **Verify**: once green **`✅ Saved!`** appears, wait 3–5 seconds—the **yellow LED turns from blinking to solid ON**, confirming it joined your Thread mesh! Unplug it and move it to any hallway USB wall charger.

---

### [T8] Sensorless Wi‑Fi Wave Motion — Detect Room Walking with a Bare Board

- **When to use it**: Detect people walking into a room without wiring PIR or radar sensors—when someone walks through the room and disturbs the Wi‑Fi radio waves between your router and this C5, HA knows right away.
- **Step-by-step setup & test**:
  1. **Flash, join 5 GHz Wi‑Fi & claim in HA**: Flash **T8**, connect to **5 GHz Wi‑Fi**, and add `XIAO C5 Wi-Fi Wave Motion` in HA `Settings → Devices & Services`.
  2. **Place across the room & give it 10 quiet seconds**:
     - Plug it into a corner USB charger at least 2 meters from your router so normal walking paths cross between the router and this C5;
     - **Step out of the room (or stay completely still) for the first 10 seconds after power-up** while it learns the quiet room baseline (`Room Wave Status` changes from `calibrating` to `clear`).
  3. **Walk in & test**:
     - Watch the device page on your phone as you walk a couple of steps into the room:
       - **`Wi-Fi Motion`** flips from `0` to **`1`**;
       - **`Room Wave Status`** changes from `clear` to **`moving`**;
       - **`Movement Score`** (`0`–`100%`) jumps up;
     - Step out of the room for a few seconds and it returns to `0` (`clear`).
  4. **Re-calibrate after moving furniture**: while the room is empty, toggle **`Recalibrate Baseline`** ON in HA (it automatically flips back OFF after a 6-second baseline scan).
     > 💡 *Note*: Wi‑Fi wave sensing detects **walking and body movement**; pair it with a **T3** room node (`home-assistant/blueprint_room_follow.yaml`) so lights turn on even if you walk in without your phone, and stay on while you sit still reading.

---

### [T9] Dual-Band RF Spectrum Doctor — Audit Wi‑Fi Congestion & Get Cleanest Channels

- **When to use it**: Wondering how crowded your neighborhood Wi‑Fi is and which exact channels to set on **T1 (Zigbee)** and **T2 (Thread)** so they never clash with Wi‑Fi? Plug in **T9** for an automatic checkup.
- **Step-by-step setup & reading results**:
  1. **Flash, join 5 GHz Wi‑Fi & claim in HA**: Flash **T9**, connect to **5 GHz Wi‑Fi**, add `XIAO C5 RF Spectrum Doctor` in HA `Settings → Devices & Services`, and plug it into a living-room charger.
  2. **Read the plain-English report after 10 seconds**:
     - **`2.4 GHz Congestion` / `5 GHz Congestion`**: how crowded each band is in % (lower = cleaner);
     - **`Nearby APs 2.4G` / `5G`**: how many neighboring router signals were heard;
     - **`Recommended Zigbee Channel`**: cleanest Zigbee channel for your home—copy this number into T1's `channel:`;
     - **`Recommended Thread Channel`**: cleanest non-overlapping Thread channel—set this on T2;
     - **`Channel Separation Advice`**: one-line summary of your channel plan.
  3. It rescans automatically every 60 seconds; toggle **`Rescan Spectrum Now`** anytime for an immediate refresh.

---

## 5. 30-Second Troubleshooting Cheat Sheet

| Symptom | Quick Fix |
| --- | --- |
| No `USB JTAG/serial debug unit` port appears when clicking Install | 1. Switch to a data-capable phone USB-C cable; 2. Hold down the tiny `BOOT` button (`B`) while plugging in USB, then release and retry. |
| Can't find my home Wi‑Fi in `Configure Wi-Fi` | Supports both **2.4 GHz and 5 GHz Wi‑Fi**; if your SSID is hidden, connect to hotspot `Seeed-C5-xxx` → `http://192.168.4.1` to enter it manually. |
| Yellow LED is solid ON (Wi‑Fi connected), yet HA doesn't show `Discovered` | 1. Confirm `Seeed HA Discovery` is installed in HA and HA was restarted; 2. If router AP isolation blocks mDNS, go to `Devices & Services → Add Integration → Seeed HA Discovery` and enter the board's IP manually. |
| Want to change Wi‑Fi password or move a repeater to another network | While powered on, hold the tiny `BOOT` button (`B`) for **5 full seconds** and release—yellow LED blinks again, ready for fresh setup. |
| Finished testing T8 on this board—can I turn it into T3? | Yes! Plug it back into your computer, click Install on card T3, check `Erase device`, and it becomes a T3 node in 1 minute. |

---

## Appendix: Repository Layout & Rebuilding from Source (Optional for Developers)

All pre-compiled `.factory.bin` images are already bundled in `../docs/flasher/firmware/XIAO_ESP32C5_Suite/`. To modify source code and rebuild locally with **`ESP-IDF v6.1.1`**:

```text
xiao-c5-suite/
├── components/           # Shared 5 GHz Improv + Seeed HA Discovery server, ESP-NOW protocol & RF survey
├── firmware/             # T1 .. T9 standalone pure ESP-IDF role projects
├── examples/             # Companion 5 GHz ESP-NOW wireless button project (for T5)
├── home-assistant/       # Room presence template, room-follow blueprint & dashboard YAML
└── tools/build_and_sync.sh
```

```bash
./xiao-c5-suite/tools/build_and_sync.sh --build
```
