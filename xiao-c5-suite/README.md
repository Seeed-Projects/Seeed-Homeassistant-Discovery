# XIAO ESP32-C5 Firmware Flashing and Home Assistant Guide

**English** | [简体中文](README_CN.md)

Each XIAO ESP32-C5 runs one firmware role. Choose the role by use case, then follow the matching section to flash, pair, or configure it.


| Firmware | Purpose | Setup After Flashing |
| -------- | ------- | -------------------- |
| [T1](#t1-wireless-zigbee-gateway) | Connect Zigbee buttons, sensors, and switches to Home Assistant (HA) | Connect C5 to Wi-Fi, add it to HA, then enable Zigbee pairing |
| [T2](#t2-usb-thread-border-stick) | Add Thread support to your HA host over USB | Plug into the HA host, select the serial port in OpenThread Border Router, then add Matter over Thread devices via phone |
| [T3](#t3-5-ghz-bluetooth-proxy-and-room-presence) | Extend native HA Bluetooth reception and room presence over 5 GHz Wi-Fi | Upgrade Seeed HA Discovery (v3.13.0+), connect C5 to Wi-Fi, add it to HA, and inspect or track BLE devices directly from the device page controls |
| [T4](#t4-wireless-thread-border-router) | Bridge a Thread network to your home LAN over Wi-Fi | Connect C5 to Wi-Fi, add it to HA, and join your home Thread network via the onboard web page |
| [T5](#t5-wireless-bridge-and-companion-button) | Build a wireless remote button for HA using two C5 boards | Connect the bridge to 5 GHz Wi-Fi; the companion button finds the bridge automatically on power-up |
| [T6](#t6-zigbee-repeater) | Extend the coverage of an existing Zigbee network | Enable pairing on your existing Zigbee gateway, then power on the repeater board |
| [T7](#t7-thread-repeater) | Extend the coverage of an existing Thread network | Write your home Thread credentials into the repeater board over computer USB |
| [T8](#t8-wi-fi-motion-detection) | Detect walking motion inside a room | Connect C5 to Wi-Fi, add it to HA, and calibrate while the room is quiet |
| [T9](#t9-rf-spectrum-scanner) | Inspect nearby Wi-Fi congestion and Zigbee / Thread channel suggestions | Connect C5 to Wi-Fi, add it to HA, and wait for scan results |

## Flashing Firmware

1. Snap on the included antenna, then connect the C5 to your computer with a data-capable USB-C cable.
2. Open the [Web Flasher](https://seeed-projects.github.io/Seeed-Homeassistant-Discovery/flasher/#xiao-c5-suite) in desktop Chrome or Edge. Find the matching T1–T9 card and click **Install Firmware** or **Install & Configure**. If the hosted page does not show this suite yet, open the flasher bundled in this repository using the steps below.
3. Select the C5 `USB JTAG/serial debug unit` entry in the browser's serial port picker and click **Connect**. If the port does not appear, try another data cable first. If it still does not appear, hold the onboard **BOOT** button while plugging in USB, then release and retry.
4. Click **Install** to start flashing. Select **Erase device** when switching roles and clearing previous configuration. Erasing removes saved Wi-Fi or network pairing data on the board. Once **Installation complete!** appears, continue with the matching section below. For T7, keep USB connected until after writing credentials.

**Opening the repository's bundled flasher** — Download or clone the complete Seeed Home Assistant Discovery repository. Open a terminal in the repository root containing the `docs` directory, run the command below, and open the [local flasher page](http://localhost:8090/flasher/#xiao-c5-suite) in your browser. If the page is already open, use it directly.

```bash
python3 -m http.server --bind 127.0.0.1 --directory docs 8090
```

## Connecting to Home Wi-Fi and Adding to HA

This section applies to **T1, T3, T4, T5 Bridge, T8, and T9**. Follow the individual sections for T2, T6, T7, and the T5 Companion Button.

1. **Install Seeed HA Discovery**. Skip this if it is already installed. For first-time setup, add this repository in HACS under custom repositories with category **Integration**, install it, and restart HA. For manual installation, copy `custom_components/seeed_ha_discovery` from this repository into `custom_components/` inside your HA config directory. See the [integration installation steps](../README.md#1-install-home-assistant-integration).
2. **Configure Wi-Fi on C5**. After flashing completes, select your home Wi-Fi in **Configure Wi-Fi**, enter the password, and click **Connect**. When using the T5 bridge with the companion button, connect the bridge to a **5 GHz** network. If you closed the dialog, join the `Seeed-C5-...` hotspot broadcast by the C5, open `http://192.168.4.1`, and enter your home Wi-Fi SSID and password.
3. **Add C5 in HA**. Make sure the C5 and HA are on a mutually reachable LAN. In HA, open **Settings → Devices & services** and configure the discovered **Seeed HA Discovery** device. Once added, click **Visit** on the device page to open its onboard web portal, or view its controls and sensors directly in HA.

If the C5 is connected to Wi-Fi but HA does not auto-discover it, find the board's IP in your router's connected devices list and add it manually via **Settings → Devices & services → Add integration → Seeed HA Discovery**.

## Pairing and Usage by Firmware

### T1 Wireless Zigbee Gateway

**Prerequisites** — Configure Wi-Fi on T1 and add `XIAO C5 5G Zigbee Gateway` in HA first. Place the Zigbee child device near the gateway with its battery installed or power connected.

1. **Enable pairing**. Turn on **Permit Join (10 min)** on the HA gateway device page, or click **Visit** to toggle the same switch on the onboard web page. A blinking yellow LED indicates the 10-minute pairing window is open.

![Visit entry and Controls card on the Home Assistant device page](assets/ha-device-overview.png)

2. **Put the child device into pairing mode**.

   - **SONOFF SNZB-01P** — Hold the pairing button for about 5 seconds and release when the red LED blinks slowly. The red LED turns solid for about 3 seconds and goes off once paired. [SONOFF Pairing Guide](https://support.sonoff.tech/snzb-01p-usermanual/)
   - **Seeed Studio IoT Button** — Confirm the button is running Zigbee firmware, then hold the main button for over 5 seconds to enter pairing mode. Verify reporting with a short press after pairing. [Seeed Button Guide](https://wiki.seeedstudio.com/seeed_iot_button_with_zigbee/)
   - **Tuya buttons and other sensors** — Trigger pairing according to that model's manual. Products sold under the same name may use different internal models; look up pairing steps by the model code printed on the housing or reported by the device.
3. **Verify joining and reporting**. First check on the gateway device page that **Paired Zigbee Devices** increases and **Last Zigbee Event** logs the join. Then open **Settings → Devices & services → Seeed HA Discovery → Devices** to open the child device card. Press the button once and verify that the **Button** event timestamp updates. For temperature/humidity sensors, wait for the first report to check readings. If battery shows `Unknown`, press the front button on the SNZB-01P to wake it and wait for its reply.
4. **Use in automations**. Open **Settings → Automations & scenes** and create an automation. Choose a **State** trigger, select the child device's **Button** entity, and leave **To** blank so every press triggers. To turn on a light only on a single click, add a template condition `{{ trigger.to_state is not none and trigger.to_state.attributes.get('event_type') == 'single_press' }}` and pick the target light. To verify whether any press was missed, inspect the button event timestamp and the action counters on the `Action` entity under **Developer tools → States**. Temperature and humidity sensors work with numeric state triggers, while contact sensors and switches work with state triggers.


| Button Action | HA Event Attributes |
| ------------- | ------------------- |
| Single click | `event_type` is `single_press` |
| Double or triple click | `event_type` is `multi_press`, `press_count` is `2` or `3` |
| Long press | `event_type` is `long_press_start`. Models that report release also emit `long_press_end` upon release |

Available gestures depend on the button model and its firmware. Once all devices are paired, you can turn off **Permit Join (10 min)**.

**Using the USB dongle for Zigbee2MQTT** — Expand the drawer on card T1 on the flasher page, flash the USB dongle firmware, and plug the C5 into the host running Zigbee2MQTT with a data cable. Select the C5 serial port in Zigbee2MQTT and set the adapter type to `zboss`. Start Zigbee2MQTT, click **Permit join** in its web UI, and put your Zigbee child device into pairing mode. [Zigbee2MQTT ZBOSS Adapter Guide](https://www.zigbee2mqtt.io/guide/adapters/zboss.html)

### T2 USB Thread Border Stick

**Prerequisites** — Make sure the included black patch antenna is snapped onto the C5, use an HA host capable of running apps (called "add-ons" in some versions), keep LAN IPv6 enabled on your router, and prepare a device clearly marked **Matter over Thread** for QR-code pairing.

1. **Flash T2 and plug into the HA host**. Find **T2 · USB Thread Border Stick** on the Web Flasher and click Install Firmware (check **Erase device** when switching roles). Once flashing finishes and the onboard yellow LED stays solid ON, close the dialog (T2 uses wired USB and requires no Wi-Fi setup), unplug the C5 from your computer, and plug it directly into a USB port on your HA host. If HA runs inside a VM, pass the `Espressif USB JTAG/serial debug unit` serial device through to that VM first.
2. **Install and start `Matter Server` and `OpenThread Border Router`**.
   - In HA, open **Settings → Apps → App store** (called "Add-on Store" in some versions), search for and install **`Matter Server`**. After installation, open the **Info** tab, click **Start**, enable **Start on boot**, and confirm green `Running` is shown.

     ![Search and install Matter Server in Home Assistant App store](assets/ha-appstore-matter-server.png)

     ![Matter Server running status](assets/ha-matter-server-running.png)

   - Return to the **App store**, search for and install **`OpenThread Border Router`**.

     ![Search and install OpenThread Border Router in Home Assistant App store](assets/ha-appstore-otbr.png)

   - Open the **Configuration** tab (`Options`) at the top of `OpenThread Border Router`:
     - **Device**: select the `usb-Espressif_USB_JTAG_serial_debug_unit_...-if00` (or `/dev/ttyACM0`) serial port for your C5
     - **Baudrate**: select `460800`
     - **Hardware flow control**: keep turned OFF
     - Leave the remaining options at their defaults, click **Save**, switch back to the **Info** tab and click **Start**, then check the **Log** tab to confirm startup without serial communication errors. [HA Thread Adapter Setup Guide](https://www.home-assistant.io/integrations/thread/#adding-a-third-party-thread-adapter-to-home-assistant)

     ![OpenThread Border Router configuration options reference](assets/ha-otbr-configuration.png)

     Healthy startup log reference (seeing `Successfully sent discovery information to Home Assistant.`, `Role detached -> leader`, and `Backbone Router becomes Primary!` confirms it is ready):

     ```text
     INFO: Starting otbr-agent...
     [NOTE]-AGENT---: Thread version: 1.4.0
     [NOTE]-AGENT---: Thread interface: wpan0
     [NOTE]-AGENT---: Radio URL: spinel+hdlc+uart:///dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_<MAC>-if00?uart-baudrate=460800&uart-init-deassert
     s6-rc: info: service otbr-agent successfully started
     INFO: Successfully sent discovery information to Home Assistant.
     [N] Mle-----------: Role detached -> leader
     [NOTE]-BBA-----: BackboneAgent: Backbone Router becomes Primary!
     ```

3. **Verify the Preferred Thread network and sync credentials on your phone**.
   - **Verify the auto-configured Thread network**: Wait about 20–30 seconds and open **Settings → Devices & services** in HA, then confirm **`OpenThread Border Router`**, **`Thread`**, and **`Matter`** are already ready under **Configured**. Open **`Thread` → `Configure`** (or **Settings → Connectivity → Thread** in some versions) and verify that the default Thread network (such as `ha-thread-xxxx`) is listed under **Preferred network** at the top (if it appears under Other networks below, click **Make preferred network** on the right).
   - **Connect your phone to the same router Wi-Fi and sync credentials**: Install and sign in to the **Home Assistant Companion App** on your phone (iOS 16 or newer required). First make sure **your phone is connected to the main Wi-Fi of the same router as your HA host** (on the same LAN subnet, using the main network with direct local LAN traffic so the phone can receive local Thread border router broadcasts). Then sync Thread credentials in the phone app:
     - **Android**: In the Home Assistant mobile app, open **Settings → Companion app → Troubleshooting → Sync Thread credentials**, and wait for the confirmation prompt showing credentials are synced.
     - **iPhone**: Sign in with an administrator account in the Home Assistant mobile app, open the Thread page, and tap **Send credentials to phone** on the Preferred network card. [HA Thread Credentials Sync Guide](https://www.home-assistant.io/integrations/thread/)
4. **Open the Matter tab in the mobile app and scan to bind your device**. Power on your Matter over Thread device and put it in pairing mode (factory-reset devices previously paired to another controller per their manual). In the **Home Assistant Companion App on your phone**, open the **Matter** page (**Settings → Devices & services → Matter**, or **Settings → Connectivity → Matter**) and tap **Add device** in the top right; when prompted whether the device is already added to another controller, select **No. It's new.** for a brand-new or factory-reset device, then scan its Matter QR code or enter the pairing code (opening this prompt in a desktop browser directs you to use the mobile app instead). Wait about 20–60 seconds for binding to finish, then open its device card in HA and verify with a toggle, dimming command, or sensor reading. [HA Matter Pairing Guide](https://www.home-assistant.io/integrations/matter/#adding-a-matter-device-to-home-assistant)

   | 1. Scan Matter QR Code | 2. Join Thread Network | 3. Device Connected |
   | :---: | :---: | :---: |
   | ![Scan Matter QR code](assets/ha-matter-mobile-scan.jpg) | ![Checking connectivity to Thread network](assets/ha-matter-mobile-connecting.jpg) | ![Device connected](assets/ha-matter-mobile-connected.jpg) |

   ![Home Assistant Matter light device page after pairing](assets/ha-matter-light-device.png)

### T3 5 GHz Bluetooth Proxy and Room Presence

**Prerequisites** — Make sure the included black patch antenna is snapped onto the C5, Home Assistant's built-in **Bluetooth** integration is enabled, and **`Seeed HA Discovery` v3.13.0 or later** is installed. T3 streams raw nearby BLE advertisements to HA over 5 GHz Wi-Fi and exposes native **Controls** and **Configuration** cards directly on the HA device page so you can browse nearby devices and manage tracking without external portals. A single board extends Bluetooth coverage to one area; place 1 C5 per target room for multi-room presence detection.

1. **Flash T3, connect Wi-Fi, and add to HA**.
   - Find **T3 · 5 GHz Bluetooth Proxy & Room Presence** on the Web Flasher and click **Install & Configure** (check **Erase device** when switching roles), then connect to your home Wi-Fi in the auto-opened **Configure Wi-Fi** dialog (**5 GHz** is preferred to stay cleanly separated from 2.4 GHz Bluetooth).
   - Claim the discovered **`XIAO C5 5G BLE Proxy`** under **Settings → Devices & services** in HA (rename each node by room when deploying multiple boards, e.g., `Living C5 BLE`, `Study C5 BLE`), then plug the board into a USB wall charger in the target room.
2. **Verify operational status on the device page**.
   - Open the **`XIAO C5 5G BLE Proxy`** device page and wait about 5 seconds to verify that its 6 universal status entities update normally:
     - **HA Bluetooth Proxy**: shows `Active (5 GHz)` (or `Active (2.4 GHz)`), confirming live BLE advertisement forwarding to HA
     - **Nearby BLE Devices**: total unique BLE devices heard in the last 60 seconds (also inspects `top_devices` under **Developer tools → States** for the strongest nearby list)
     - **BLE Adverts per Second** / **BLE Forwarded Rate**: total BLE advertisements heard per second and deduplicated rate forwarded into HA
     - **Nearest BLE Device** / **Nearest BLE RSSI**: advertised name or MAC address and signal strength of the closest BLE device in the last 5 seconds
3. **Inspect and track Bluetooth devices directly on the device page**.
   - The **`XIAO C5 5G BLE Proxy`** device page now provides built-in **Controls** and **Configuration** cards (full tabular view is also available under `Device info` → **`Seeed HA Discovery`** → **`Configure`**):
     - **Browse and one-click track nearby devices (Controls)**: open the **`Nearby BLE devices`** dropdown to view discovered nearby BLE devices, click **`Refresh nearby BLE`** anytime to pull the latest scan, select a target, and click **`Track selected BLE device`** (leave the label blank to auto-generate one).
     - **Manual ID entry (Configuration)**: enter a short alphanumeric label in **`Tracking label`** (e.g., `phone`), paste a MAC (`AA:BB:CC:DD:EE:FF`), hyphenated iBeacon UUID, or 32-hex IRK into **`Manual BLE ID (MAC / UUID / IRK)`**, and click **`Add manual BLE target`**.
     - **Inspect or remove tracked targets (Configuration)**: inspect **`Tracked BLE targets`** to verify active targets on the node, and select one and click **`Remove tracked BLE target`** to stop tracking.
   - After saving tracking changes, the board restarts and adds **`Tracked <label> RSSI`** on the device page within ~10 seconds (up to 4 targets per board; for HA-supported Bluetooth sensors, open **Settings → Devices & services → Discovered** and click **Add**).

   ![Controls, Sensors, and Configuration cards on the T3 Bluetooth proxy page in Home Assistant](assets/ha-t3-ble-proxy-controls.jpg)

4. **Advanced: Multi-room presence and room-follow lighting (Optional)**.
   - Deploy 1 T3 per room using the same tracking label for the same personal device across rooms. Open the [room presence sensor template](home-assistant/room_presence_template.yaml) in this repository, replace each room's `Tracked <label> RSSI` entity ID under `rooms`, reload HA templates, and copy the [room-follow blueprint](home-assistant/blueprint_room_follow.yaml) to `config/blueprints/automation/seeed/` in HA to enable room-follow lighting.

### T4 Wireless Thread Border Router

**Prerequisites** — Make sure the included black patch antenna is snapped onto the C5, `Seeed HA Discovery` (`v3.14.0+`) is installed in HA, the C5 and HA share a mutually reachable home LAN, and LAN **IPv6** is enabled on your router. T4 plugs into any USB wall charger in your living room or bedroom and bridges Thread devices to your home LAN over 5 GHz Wi-Fi. To join an existing home Thread network, make sure HA already has a Preferred Thread network (such as one created with [T2](#t2-usb-thread-border-stick)).

1. **Flash T4, connect Wi-Fi, and add to HA**.
   - Find **T4 · Wireless Thread Border Router** on the Web Flasher and click **Install & Configure** (check **Erase device** when switching roles), then connect to your home **5 GHz Wi-Fi** in the auto-opened **Configure Wi-Fi** dialog (staying cleanly separated from 2.4 GHz Thread).
   - Claim the discovered **`XIAO C5 5G Thread Border Router`** under **Settings → Devices & services** in HA, then plug the board into a USB wall charger at the target location.
   - Open the T4 device page and wait about 5–15 seconds to verify that its 4 built-in status entities update normally:
     - **Thread Role**: transitions to `leader` (standalone network) or `router` (joined an existing mesh) once startup completes
     - **Thread Network Name**: defaults to `XIAO-C5-Thread` on first boot
     - **Thread Channel**: defaults to `25` on first boot
     - **Thread RLOC16**: shows the node's 16-bit Thread mesh short address (such as `0x0400`)
2. **One-click join to HA Preferred Thread network (recommended)**.
   - Newer Home Assistant versions hide raw hex credentials on the **Network information** page and only display the network name and channel, so no manual copy is needed.
   - Open the **`XIAO C5 5G Thread Border Router`** device page in HA and click **`Join HA Preferred Thread network`** in the **Controls** card. The integration reads HA's stored Preferred Thread dataset (such as `ha-thread-xxxx`) and pushes it to T4 automatically, switching channels to join the mesh.
   ![T4 device page after one-click join to HA Preferred Thread network](assets/ha-t4-otbr-joined.png)
3. **Manual TLV join (optional, for external Thread networks)**.
   - To join an external custom Thread network rather than HA's Preferred network, click **Visit** on the left of the T4 device page to open its onboard web page `http://<board-IP>/`.
   - Locate the **Join Existing HA Thread Network (TLV)** card, paste the target network's full hex TLV, and click **Apply Thread Dataset TLV**. The page replies `Applied Active Thread Dataset TLV. Joining mesh...` once accepted.
4. **Verify mesh joining and Matter over Thread control**.
   - **Check the T4 device page**: Return to the **`XIAO C5 5G Thread Border Router`** device page in HA and wait about 5–20 seconds to confirm **Thread Network Name** and **Thread Channel** match your HA Preferred network, **Thread Role** becomes `router` (or takes over as `leader` if no other leader is present), and **Thread RLOC16** shows a valid address.
   - **Check the HA Thread border router list**: Open **Settings → Devices & services → Thread → Configure** in HA and confirm the wireless border router appears under the Preferred network card.
   ![T4 joined HA Preferred Thread network](assets/ha-t4-thread-preferred.png)
   - **Verify device control and pairing**:
     - **Verify wireless bridging and failover**: If you already paired a Matter over Thread device via [T2](#t2-usb-thread-border-stick), test toggling or adjusting it in HA. To verify T4 standalone wireless failover, temporarily unplug T2, wait about 30–60 seconds for T4's **Thread Role** to become `leader`, and confirm the Matter device still responds normally.
     - **Pair a new device**: Use the HA phone app already synced with the Preferred network credentials from [T2 step 3](#t2-usb-thread-border-stick) and scan to bind a new Matter over Thread device following [T2 step 4](#t2-usb-thread-border-stick).

On first boot with no saved external credentials, T4 forms a standalone `XIAO-C5-Thread` network on channel `25` as `leader`. Because mobile Matter pairing requires the phone to hold the target Thread network's credentials, the recommended workflow is to create a HA-managed Preferred network first and join T4 to it via the TLV steps above so you can reuse the standard mobile QR-code pairing flow.

### T5 Wireless Bridge and Companion Button

**Prerequisites** — Prepare **2** XIAO ESP32-C5 boards with black patch antennas snapped on, Home Assistant with `Seeed HA Discovery` installed, and a **5 GHz Wi-Fi** network (the companion button runs exclusively on 5 GHz ESP-NOW, so Board #1 must connect to a 5 GHz SSID).

1. **Flash and configure Board #1 (receiver bridge)**.
   - Find **T5 · ESP-NOW Instant Button Bridge** on the Web Flasher and click **Install Bridge (Board #1)** (check **Erase device** when switching roles), then connect to your **5 GHz Wi-Fi** in the auto-opened **Configure Wi-Fi** dialog.
   - Claim the discovered **`XIAO C5 5G ESP-NOW Bridge`** under **Settings → Devices & services** in HA and keep it powered.
   - Open its device page to verify the baseline states: **Wi-Fi Band** shows `5 GHz`, **ESP-NOW Active Channel** shows the active 5 GHz channel (e.g., `153`), **Last Button Action** shows `idle`, and **ESP-NOW Packets Received** starts at `0`.
2. **Flash Board #2 (companion wireless button)**.
   - Plug Board #2 into your computer, expand **📖 How to Use & Flash Button (Board #2)** at the bottom of the T5 card, and click **🔘 Flash Wireless Button (Board #2)** (check **Erase device** when switching roles).
   - **No Wi-Fi password is needed** on the button board; once flashed, power it from any USB port or power bank.
3. **Test gestures and auto channel lock**.
   - Press the onboard **`B` (BOOT)** key on Board #2: the very first press automatically sweeps 5 GHz channels to locate the T5 bridge and saves its MAC and channel in NVS (taking ~0.5–1.5 seconds); every subsequent press triggers in < 15 ms, and the button automatically re-locks if your router later switches 5 GHz channels.
   - Watch the T5 device page in HA while testing all 3 gestures on **Last Button Action**:
     - **Single tap**: displays `single_press`
     - **Quick double tap** (within ~0.25 s): displays `double_press`
     - **Long press** (hold ~0.8–1 s then release): displays `long_press`
   - Each action remains active for about 1 second before returning to `idle` so repeated identical presses still trigger automations. Also check **ESP-NOW Packets Received** (increments per press), **Last Sender MAC** (Board #2's MAC), and **Last Packet RSSI** (signal strength).
   - **LED feedback**: a brief yellow flash on press means delivery succeeded (ACK); 3 quick yellow blinks mean no bridge answered — move the boards closer and confirm Board #1's **Wi-Fi Band** is `5 GHz`.
   ![T5 bridge device page showing single, double, and long-press events](assets/ha-t5-espnow-bridge.png)
4. **Bind HA automations to control lights or scenes**.
   - Open **Settings → Automations & scenes → Create automation**, add an **Entity → State** trigger on **`Last Button Action`**, set **To** to `single_press` (leave **From** blank so every transition from `idle` triggers), and pick a light toggle or scene action. Bind `double_press` and `long_press` the same way.

### T6 Zigbee Repeater

**Prerequisites** — An existing Zigbee gateway such as T1, Zigbee2MQTT, or ZHA.

1. **Open your existing network for pairing**. Turn on **Permit Join (10 min)** on T1, click **Permit join** in Zigbee2MQTT, or go to **Zigbee Home Automation → Add device** in ZHA.
2. **Power on the repeater**. Flash T6 (check `Erase device` in the flash dialog when switching from another role) and plug it into USB power near the gateway first. A blinking yellow LED means it is searching to join; once solid ON, move it to an outlet halfway between the gateway and the target room and keep it powered.
3. **Verify joining and far-room devices**. In Zigbee2MQTT or ZHA, the repeater identifies as `XIAO-C5-ZB-Repeater` and exposes a locate-LED light entity to toggle the onboard yellow LED; on T1, inspect **Paired Zigbee Devices** and **Last Zigbee Event** to confirm pairing. Place a button or sensor in its normal room, trigger it several times to verify HA receives every event, and inspect links in the Zigbee2MQTT or ZHA network map.
4. **Pair to a different network**. While powered on, hold **B (BOOT)** on the board for about 5 seconds until the yellow LED starts blinking again, then open pairing on the target Zigbee gateway.

### T7 Thread Repeater

**Prerequisites** — An active Thread network in Home Assistant (such as T2, T4, or an Apple/Google Border Router) and `Seeed HA Discovery` v3.14.0 or later.

1. **Flash and connect Wi-Fi**. Install T7 firmware on the flasher page (check `Erase device` in the flash dialog when switching from another role) and connect to your 5 GHz Wi-Fi in the post-flash popup (or via the `Seeed-C5-...` hotspot).
2. **Add to Home Assistant**. Open **Settings → Devices & services** in HA and add the discovered `XIAO C5 Thread Mesh Repeater` device.
3. **Join HA Thread network in 1 click**. On the T7 device card, click **`Join HA Preferred Thread network`** and wait for **Thread Network Name**, **Thread Channel**, and **Thread Role** (`child` or `router`) to update and the yellow LED to turn solid ON. For offline setups without Wi-Fi, you can still write the TLV via USB inside card T7's expandable drawer.
4. **Relocate and reset**. Once joined, move T7 to a permanently powered outlet in a hallway between your border router and target room (saved Thread credentials persist locally even if Wi-Fi signal is weak there) and test controlling a far-room Thread device. To switch networks later, hold **B (BOOT)** for about 5 seconds while powered to erase saved settings and re-pair.

### T8 Wi-Fi Motion Detection

1. **Connect and place C5**. Flash T8 (check `Erase device` in the flash dialog when switching from another role), connect to your 2.4 GHz or 5 GHz Wi-Fi, and add `XIAO C5 Wi-Fi Wave Motion` in HA. Place the C5 on the opposite side of the room so the path between your router and the C5 crosses the main walking area.
2. **Calibrate the empty room**. Keep the room still and wait on the HA device page for **Room Wave Status** to change from `calibrating` to `clear`. If it stays in calibrating, inspect **CSI Sample Rate**; if the sample rate stays low, move the C5 closer to the router and retry. To recalibrate later, toggle **Recalibrate Baseline** and keep the room still.
3. **Test walking detection**. Walk a few steps through the detection area and watch **Room Wave Status** change to `moving`, **Wi-Fi Motion** flip to `1`, and **Movement Score** rise. Once the room is still again, wait for the status to return to `clear`.
   ![T8 Wi-Fi wave motion device page showing moving and clear transitions](assets/ha-t8-csi-motion.png)
4. **Use in automations**. Trigger lights when **Wi-Fi Motion** changes to `1`. To keep lights on during prolonged still sitting, combine with [T3 room presence](#t3-bluetooth-sensors-and-room-presence) using both motion and personal device signals.

### T9 RF Spectrum Scanner

1. **Connect C5**. Flash T9 (check `Erase device` in the flash dialog when switching from another role), connect to your 2.4 GHz or 5 GHz Wi-Fi, add `XIAO C5 RF Spectrum Doctor` in HA, and place the board at the spot you want to measure.
2. **Read scan results**. Open the T9 device page and wait for the first scan. **2.4 GHz Congestion** and **5 GHz Congestion** estimate band congestion, and **Nearby APs 2.4G / 5G** count detected neighboring access points.
   ![T9 RF Spectrum Doctor device page showing congestion and channel recommendations](assets/ha-t9-rf-spectrum.png)
3. **Compare rooms and channels**. Rescan in different rooms to compare local radio conditions. **Recommended Zigbee Channel** and **Recommended Thread Channel** provide deployment suggestions. Before changing channels on an active network, check your gateway's channel migration procedure first.
4. **Manual refresh**. Toggle **Rescan Spectrum Now** or short-press **B (BOOT)** on the board to trigger an immediate scan. The board also refreshes automatically roughly once per minute.

## Troubleshooting


| Symptom | What to Check |
| ------- | ------------- |
| Browser does not list the C5 serial port | Try a different USB-C data cable and computer USB port, then hold **BOOT** while plugging in USB and retry. |
| Cannot find the Wi-Fi setup page after flashing | Join the C5's `Seeed-C5-...` hotspot and open `http://192.168.4.1` in a browser. |
| Gateway appears in HA, but a newly paired Zigbee button or sensor is missing | Check the paired count and join log on T1 first, then open **Seeed HA Discovery → Devices** for child device cards. Press a button once or wait for a sensor's first report. |
| T6 yellow LED keeps blinking | Confirm your existing Zigbee gateway has pairing enabled, then move the repeater closer to the gateway to pair. |
| T7 yellow LED keeps blinking after joining | Verify a preferred network is configured in HA under **Settings → Devices & services → Thread**, click **Join HA Preferred Thread network** again, and move the repeater closer to your border router. |
| Want to repurpose a C5 board for another role | Plug the board back into your computer and flash from the new role's card. Check **Erase device** to clear previous settings when switching roles, then follow the new role's setup steps. |

For developers adding new T1 Zigbee device support, see the [bilingual development guide](firmware/t1-zigbee-5g-gateway/AGENTS.md).
