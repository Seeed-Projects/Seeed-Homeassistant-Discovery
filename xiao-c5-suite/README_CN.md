# XIAO ESP32-C5 智能家居专机固件库（9 款角色按需选刷 · 纯 ESP-IDF 构建）

[English](README.md) | [打开网页烧录器](https://seeed-projects.github.io/Seeed-Homeassistant-Discovery/flasher/#xiao-c5-suite)

本目录存放 **Seeed Studio XIAO ESP32-C5** 智能家居 9 款专机固件的完整 **纯 `ESP-IDF v6.1.1` C/C++ 工程源码**、公共协议组件以及 Home Assistant 联动蓝图。全套方案基于裸板 XIAO ESP32-C5（扣上包装自带的 `FPC Antenna A-01` 双频天线），**零焊接、零外接传感器**，同一时刻每块 C5 刷入并运行其中 1 款角色固件。

- **5 GHz Wi‑Fi 联网类角色（`T3 / T4 / T5 / T8 / T9`）**：内置本仓原生的 **`Seeed HA Discovery`** 通信协议（`_seeed_ha._tcp` 自动发现 + `:80/info` 状态页 + `:81/ws` WebSocket 实时通道），同时支持网页刷机后自动弹出 **Improv 串口配网框** 与 `Seeed-C5-XXXX` 热点网页配网（`http://192.168.4.1`），上线后直接由本仓 `Seeed HA Discovery` 集成自动发现添加。
- **802.15.4 组网类角色（`T1 / T2 / T6 / T7`）**：直接对接 Home Assistant 生态标准 `Zigbee2MQTT` / `ZHA` 与官方 `OpenThread Border Router` / `Thread` 组件。

---

## 九款纯 ESP-IDF 专机角色一览

| 角色编号 | ESP-IDF 工程路径 | 烧录站目录 | 安装位置与核心职责 |
| --- | --- | --- | --- |
| **T1** | `firmware/t1-zigbee-usb-coord/` | `T1_Zigbee_USB_Coord` | 直插 HA 主机 USB 口：运行 ZBOSS NCP 协调器（`500,000 baud`，`+20 dBm`，支持 200 子设备），对接 `Zigbee2MQTT` |
| **T2** | `firmware/t2-thread-usb-rcp/` | `T2_Thread_USB_RCP` | 直插 HA 主机 USB 口：运行 OpenThread Spinel RCP（`460,800 baud`），对接 HA 官方 `OpenThread Border Router` 加载项 |
| **T3** | `firmware/t3-ble-5g-proxy/` | `T3_BLE_5G_Proxy` | 各房间 USB 充电头：NimBLE `50%` 占空比扫描 `BTHome v2` 蓝牙传感器；在 `http://<ip>/` 登记最多 4 台随身设备（MAC / iBeacon UUID / iPhone IRK），每台输出 `Tracked <label> RSSI` 用于房间判定，锁定 **5 GHz Wi‑Fi** 直推 `Seeed HA Discovery` |
| **T4** | `firmware/t4-thread-5g-otbr/` | `T4_Thread_5G_OTBR` | 屋内任意 USB 充电头：基于官方 `esp_openthread_border_router` 的单芯片 **5 GHz IPv6** 无线边界路由器，支持网页/USB 注入 TLV 并网 |
| **T5** | `firmware/t5-espnow-5g-bridge/` | `T5_ESPNOW_5G_Bridge` | 屋内居中 USB 充电头：同频接收超低功耗 `ESP-NOW v2` 无线按钮报文（配套发射端示例 `examples/espnow-5g-button/`），毫秒级推送至 HA |
| **T6** | `firmware/t6-zigbee-repeater/` | `T6_Zigbee_Repeater` | 走廊 / 承重墙外充电头：纯 `802.15.4` `+20 dBm` 常电 Zigbee 路由节点，在 Z2M/ZHA 点「允许入网」3 秒自动接入 |
| **T7** | `firmware/t7-thread-repeater/` | `T7_Thread_Repeater` | 走廊 / 远端房间充电头：纯 `802.15.4` `+20 dBm` 常电 Thread 全功能路由节点（`FTD`），支持网页串口一键写入 TLV 入网 |
| **T8** | `firmware/t8-wifi-csi-motion/` | `T8_WiFi_CSI_Motion` | 房间角落充电头：调用 `ESP-IDF` 原生 Wi‑Fi 6 硬件 CSI 子载波幅值湍流算法，零外设检测室内人员走动与活动强度 |
| **T9** | `firmware/t9-rf-spectrum-doctor/` | `T9_RF_Spectrum_Doctor` | 客厅充电头：周期扫描全屋 `2.4 GHz` 与 `5 GHz` 信道拥堵度，在 HA 内自动算出互不打架的最佳 Zigbee 与 Thread 推荐信道 |

所有固件统一复用板载 `GPIO27` 黄色状态指示灯展示运行与配对状态，长按 `BOOT`（`GPIO28`）满 5 秒可清空 NVS 网络配置恢复出厂设置。

---

## 目录结构

```text
xiao-c5-suite/
├── components/
│   ├── c5_ha_idf/                      # 纯 ESP-IDF 5G 配网（串口 Improv + SoftAP）与 Seeed HA Discovery 服务端组件
│   └── rf_survey/                      # 纯 C 双频 Wi-Fi 信道拥堵扫描与 802.15.4 错频顾问组件
├── firmware/
│   ├── t1-zigbee-usb-coord/            # T1: ESP-IDF ZBOSS NCP USB 协调器工程
│   ├── t2-thread-usb-rcp/              # T2: ESP-IDF OpenThread Spinel USB RCP 工程
│   ├── t3-ble-5g-proxy/                # T3: ESP-IDF NimBLE 5G BTHome 与信标定位网关工程
│   ├── t4-thread-5g-otbr/              # T4: ESP-IDF 5G 单芯片无线 Thread 边界路由器工程
│   ├── t5-espnow-5g-bridge/            # T5: ESP-IDF 5G ESP-NOW v2 极速无线接收桥工程
│   ├── t6-zigbee-repeater/             # T6: ESP-IDF +20 dBm Zigbee 3.0 穿墙中继工程
│   ├── t7-thread-repeater/             # T7: ESP-IDF +20 dBm OpenThread FTD 穿墙中继工程
│   ├── t8-wifi-csi-motion/             # T8: ESP-IDF Wi-Fi 6 CSI 免传感器波纹走动检测工程
│   └── t9-rf-spectrum-doctor/          # T9: ESP-IDF 双频无线频谱体检仪工程
├── examples/
│   └── espnow-5g-button/               # 配合 T5 使用的单键 5G ESP-NOW 无线按钮发射端示例
├── home-assistant/
│   ├── blueprint_room_follow.yaml      # 蓝牙房间定位 + Wi-Fi 波纹防误关「灯随人动」自动化蓝图
│   ├── room_presence_template.yaml     # 比较各房间 T3「Tracked <label> RSSI」的房间判定模板
│   └── dashboard_whole_home.yaml       # 全屋多协议节点状态总览仪表盘
└── tools/
    └── build_and_sync.sh               # 使用 idf.py 一键编译全部 9 款固件并同步至 ../docs/flasher/
```

---

## 从源码编译与同步至烧录站

统一使用 **`ESP-IDF v6.1.1`**：

```bash
# 使用 idf.py 全量编译 T1~T9 并将 0x0 合并镜像与 manifest.json 同步至 docs/flasher/
./xiao-c5-suite/tools/build_and_sync.sh --build

# 仅将已编译产物同步刷新至 docs/flasher/
./xiao-c5-suite/tools/build_and_sync.sh
```
