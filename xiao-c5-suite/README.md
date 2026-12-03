# XIAO ESP32-C5 Smart Home Firmware Suite (9 Dedicated Roles · Pure ESP-IDF)

[中文文档](README_CN.md) | [Web Flasher](https://seeed-projects.github.io/Seeed-Homeassistant-Discovery/flasher/#xiao-c5-suite)

This directory contains the **pure ESP-IDF v6.1.1** C/C++ firmware projects, shared `Seeed HA Discovery` protocol component, and Home Assistant automation blueprints for the **9 dedicated smart home roles** built for a bare **Seeed Studio XIAO ESP32-C5** (with its included dual-band `FPC Antenna A-01`, zero soldering, zero external sensors).

Each XIAO ESP32-C5 board flashes and runs **one dedicated role firmware at a time**:
- **5 GHz Wi-Fi roles (`T3`, `T4`, `T5`, `T8`, `T9`)** speak this repository's native **`Seeed HA Discovery`** protocol (`_seeed_ha._tcp` mDNS + `:80/info` + `:81/ws` WebSocket JSON) and support both browser **Improv Serial** Wi-Fi setup right after Web Flashing and a `Seeed-C5-XXXX` SoftAP web portal fallback (`http://192.168.4.1`).
- **802.15.4 roles (`T1`, `T2`, `T6`, `T7`)** integrate directly with `Zigbee2MQTT` / `ZHA` and Home Assistant's built-in `OpenThread Border Router` / `Thread` stack.

---

## Role Matrix

| Role | ESP-IDF Project Path | Flasher Package | Purpose |
| --- | --- | --- | --- |
| **T1** | `firmware/t1-zigbee-usb-coord/` | `T1_Zigbee_USB_Coord` | Host USB Zigbee 3.0 Coordinator (`ZBOSS NCP`, `500,000 baud`, `+20 dBm`, up to 200 nodes) for `Zigbee2MQTT` |
| **T2** | `firmware/t2-thread-usb-rcp/` | `T2_Thread_USB_RCP` | Host USB OpenThread Spinel RCP (`460,800 baud`) for Home Assistant's official `OpenThread Border Router` add-on |
| **T3** | `firmware/t3-ble-5g-proxy/` | `T3_BLE_5G_Proxy` | 5 GHz Wi-Fi NimBLE `50%` duty-cycle BTHome v2 gateway plus per-device room presence (`Tracked <label> RSSI` for up to 4 devices by MAC, iBeacon UUID or iPhone IRK, configured at `http://<ip>/`) |
| **T4** | `firmware/t4-thread-5g-otbr/` | `T4_Thread_5G_OTBR` | Single-chip 5 GHz IPv6 Wireless OpenThread Border Router with web/USB runtime TLV dataset join |
| **T5** | `firmware/t5-espnow-5g-bridge/` | `T5_ESPNOW_5G_Bridge` | 5 GHz ESP-NOW v2 instant receiver pushing sub-15 ms button & sensor updates to `Seeed HA Discovery` |
| **T6** | `firmware/t6-zigbee-repeater/` | `T6_Zigbee_Repeater` | Pure 802.15.4 `+20 dBm` Zigbee 3.0 mains router for extending coverage through concrete walls |
| **T7** | `firmware/t7-thread-repeater/` | `T7_Thread_Repeater` | Pure 802.15.4 `+20 dBm` Full Thread Device (`FTD`) mesh repeater with Web Serial 1-click TLV provisioning |
| **T8** | `firmware/t8-wifi-csi-motion/` | `T8_WiFi_CSI_Motion` | Sensorless room wave-motion detector powered by ESP-IDF Wi-Fi 6 hardware CSI subcarrier analysis |
| **T9** | `firmware/t9-rf-spectrum-doctor/` | `T9_RF_Spectrum_Doctor` | Dual-band 2.4 GHz / 5 GHz congestion scanner & non-overlapping Zigbee/Thread channel advisor |

All roles map the onboard yellow status LED (`GPIO27`, active-low) and support a 5-second factory network reset via the onboard `BOOT` button (`GPIO28`).

---

## Directory Layout

```text
xiao-c5-suite/
├── components/
│   ├── c5_ha_idf/                      # Pure ESP-IDF 5 GHz Wi-Fi + Improv/SoftAP + Seeed HA Discovery server
│   └── rf_survey/                      # Pure C 2.4 GHz / 5 GHz & 802.15.4 channel overlap analyzer
├── firmware/
│   ├── t1-zigbee-usb-coord/            # ESP-IDF ZBOSS NCP USB Coordinator
│   ├── t2-thread-usb-rcp/              # ESP-IDF OpenThread Spinel USB RCP
│   ├── t3-ble-5g-proxy/                # ESP-IDF NimBLE 5 GHz BTHome & Beacon Gateway
│   ├── t4-thread-5g-otbr/              # ESP-IDF 5 GHz Single-Chip Thread Border Router
│   ├── t5-espnow-5g-bridge/            # ESP-IDF 5 GHz ESP-NOW v2 Instant Bridge
│   ├── t6-zigbee-repeater/             # ESP-IDF +20 dBm Zigbee 3.0 Router
│   ├── t7-thread-repeater/             # ESP-IDF +20 dBm OpenThread FTD Repeater
│   ├── t8-wifi-csi-motion/             # ESP-IDF Wi-Fi 6 CSI Wave Motion Detector
│   └── t9-rf-spectrum-doctor/          # ESP-IDF Dual-Band RF Spectrum Doctor
├── examples/
│   └── espnow-5g-button/               # Companion battery-friendly 5 GHz ESP-NOW button sender
├── home-assistant/
│   ├── blueprint_room_follow.yaml      # Room-presence + CSI wave-motion lighting blueprint
│   ├── room_presence_template.yaml     # Room presence from per-room T3 "Tracked <label> RSSI"
│   └── dashboard_whole_home.yaml       # Multi-protocol whole-home Lovelace dashboard
└── tools/
    └── build_and_sync.sh               # Compiles all roles with idf.py and syncs binaries to ../docs/flasher/
```

---

## Building From Source & Syncing to Web Flasher

Requires **`ESP-IDF v6.1.1`**:

```bash
# Compile all 9 roles with idf.py and sync merged 0x0 images to docs/flasher/
./xiao-c5-suite/tools/build_and_sync.sh --build

# Sync pre-built binaries and regenerate manifests without recompiling
./xiao-c5-suite/tools/build_and_sync.sh
```
