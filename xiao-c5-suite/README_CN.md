# XIAO ESP32-C5 固件烧录与 Home Assistant 使用指南

[English](README.md) | **简体中文**

每块 XIAO ESP32-C5 运行一种固件。先按用途选型号，再按对应章节完成烧录、配对或配置。


| 固件                             | 用途                                                  | 烧录后怎么接入                                                                             |
| -------------------------------- | ----------------------------------------------------- | ------------------------------------------------------------------------------------------ |
| [T1](#t1-无线-zigbee-网关)       | 把 Zigbee 按钮、传感器和开关接入 Home Assistant（HA） | C5 连 Wi-Fi 后添加到 HA，再开放 Zigbee 入网                                                |
| [T2](#t2-usb-thread-接收棒)      | 通过 USB 为 HA 主机接入 Thread                        | 接到 HA 主机，在 OpenThread Border Router 中选择串口，再用手机添加 Matter over Thread 设备 |
| [T3](#t3-5-ghz-蓝牙代理与房间定位) | 通过 5 GHz Wi-Fi 为 HA 扩展原生蓝牙接收与多房间定位   | 升级 Seeed HA Discovery（v3.13.0+），C5 连 Wi-Fi 添加到 HA 后直接在设备页控制区查看与追踪蓝牙设备 |
| [T4](#t4-无线-thread-边界路由器) | 通过 Wi-Fi 把 Thread 网络连到家里的局域网             | C5 连 Wi-Fi 后添加到 HA，通过板载网页加入家庭 Thread 网络                                  |
| [T5](#t5-无线接收桥与配套按钮)   | 用两块 C5 做一个接入 HA 的无线遥控按钮                | 接收桥连 5 GHz Wi-Fi，配套按钮上电后自动寻找接收桥                                         |
| [T6](#t6-zigbee-中继)            | 延伸现有 Zigbee 网络的覆盖范围                        | 在现有 Zigbee 网关开放入网，给中继板供电                                                   |
| [T7](#t7-thread-中继)            | 延伸现有 Thread 网络的覆盖范围                        | 通过电脑 USB 把家庭 Thread 凭据写进中继板                                                  |
| [T8](#t8-wi-fi-走动检测)         | 检测房间里的走动                                      | C5 连 Wi-Fi 后添加到 HA，在房间安静时完成校准                                              |
| [T9](#t9-无线频谱扫描)           | 查看周边 Wi-Fi 占用和 Zigbee、Thread 信道建议         | C5 连 Wi-Fi 后添加到 HA，等待扫描结果                                                      |

## 烧录固件

1. 扣好板子附带的天线，用可传数据的 USB-C 线把 C5 接到电脑。
2. 用桌面版 Chrome 或 Edge 打开[网页烧录器](https://seeed-projects.github.io/Seeed-Homeassistant-Discovery/flasher/#xiao-c5-suite)。找到对应的 T1–T9 卡片，点 **安装固件** 或 **安装并配网**。如果线上页面没有这组卡片，可在电脑上打开仓库自带的烧录页，见下方步骤。
3. 在浏览器串口列表选择 C5 对应的 `USB JTAG/serial debug unit`，点击 **连接（Connect）**。若列表没有该设备，先换一根数据线。仍找不到时，按住板载 **BOOT** 键插上 USB，松手后重试。
4. 点击 **Install** 开始烧录。换用途且需要清除旧配置时，选择 **Erase device**。清除会移除板上保存的 Wi-Fi 或入网配置。看到 **Installation complete!** 后，继续对应章节的操作。T7 写凭据前先保留 USB 连接。

**打开仓库自带的烧录页**　下载或克隆完整的 Seeed Home Assistant Discovery 仓库。在含 `docs` 目录的仓库根目录打开终端，运行以下命令，再用浏览器打开[本地烧录页](http://localhost:8090/flasher/#xiao-c5-suite)。如果这个页面已经打开，可以直接使用。

```bash
python3 -m http.server --bind 127.0.0.1 --directory docs 8090
```

## 连接家庭 Wi-Fi 并添加到 HA

这组操作用于 **T1、T3、T4、T5 接收桥、T8、T9**。T2、T6、T7 和 T5 配套按钮按各自章节接入。

1. **安装 Seeed HA Discovery**。已安装的用户可直接配网。首次使用时，在 HACS 的自定义存储库中添加项目，类型选 **集成（Integration）**，安装后重启 HA。手动安装可将仓库里的 `custom_components/seeed_ha_discovery` 复制到 HA 配置目录的 `custom_components/`。详见[集成安装步骤](../README_CN.md#1-安装-home-assistant-集成)。
2. **给 C5 配网**。烧录完成后，在 **Configure Wi-Fi** 里选择家庭 Wi-Fi，输入密码后点 **Connect**。T5 接收桥和配套按钮一起使用时，接收桥选择 **5 GHz** 网络。如果关掉了弹窗，可以连接 C5 发出的 `Seeed-C5-...` 热点，再打开 `http://192.168.4.1` 输入家庭 Wi-Fi 名称和密码。
3. **在 HA 添加 C5**。让 C5 和 HA 位于可互相访问的局域网。在 HA 打开 **设置 → 设备与服务**，配置发现的 **Seeed HA Discovery** 设备。完成后，在设备页用 **访问（Visit）** 打开板载网页，或直接在 HA 查看控制开关和传感器。

如果 C5 已连网但 HA 没有发现它，在路由器的已连接设备列表找到板子的 IP，再通过 **设置 → 设备与服务 → 添加集成 → Seeed HA Discovery** 手动添加。

## 各固件的配对与使用

### T1 无线 Zigbee 网关

**准备**　先给 T1 配置 Wi-Fi 并在 HA 添加 `XIAO C5 5G Zigbee Gateway`。把要配对的 Zigbee 子设备放在网关附近并装好电池或接通电源。

1. **开放入网**。在 HA 网关设备页打开 **Permit Join (10 min)**。也可点 **访问（Visit）**，在板载网页开启同一开关。黄灯闪烁表示已开放入网，窗口为 10 分钟。

![Home Assistant 设备页上的访问入口和控制区](assets/ha-device-overview.png)

2. **让子设备进入配对模式**。

   - **SONOFF SNZB-01P**　长按配网键约 5 秒，红灯慢闪时松手。红灯常亮约 3 秒后熄灭表示配对成功。[SONOFF 配对说明](https://support.sonoff.tech/snzb-01p-usermanual/)
   - **Seeed Studio IoT Button**　确认按钮已经刷入 Zigbee 固件，长按主键超过 5 秒进入配对模式。配对完成后用短按验证上报。[Seeed 按钮接入说明](https://wiki.seeedstudio.com/seeed_iot_button_with_zigbee/)
   - **涂鸦按钮及其他传感器**　按该型号的说明触发配对。相同商品名下可能有不同型号，优先按机身或设备读出的型号查找配对方法。
3. **确认入网和上报**。先在网关设备页看 **Paired Zigbee Devices** 是否增加，以及 **Last Zigbee Event** 是否出现设备加入记录。再到 **设置 → 设备与服务 → Seeed HA Discovery → 设备** 打开子设备卡片。按一下按钮，检查 **Button** 事件时间是否更新。温湿度计则等它首次上报后查看温湿度。电池读数显示 `Unknown` 时，可用正面按键唤醒 SNZB-01P，再等待设备回复。
4. **接入自动化**。打开 **设置 → 自动化与场景**，创建自动化。触发器选择 **状态**，实体选子设备的 **Button**，将「变为」留空。这样每次按键都能触发。想只在单击时开灯，可加一个模板条件 `{{ trigger.to_state is not none and trigger.to_state.attributes.get('event_type') == 'single_press' }}`，再选择要开的灯。若想核对是否漏报，在 **开发者工具 → 状态** 查看按钮的事件时间和 `Action` 实体上的动作计数。温湿度也可以用数值状态触发器，门磁和开关可以用状态变化触发器。


| 按钮动作   | HA 事件属性                                                                         |
| ---------- | ----------------------------------------------------------------------------------- |
| 单击       | `event_type` 为 `single_press`                                                      |
| 双击或三击 | `event_type` 为 `multi_press`，`press_count` 为 `2` 或 `3`                          |
| 长按       | `event_type` 为 `long_press_start`。按松手上报的型号会在松手时发出 `long_press_end` |

能触发的动作取决于按钮型号和按钮本身运行的固件。所有设备配好后，可以关闭 **Permit Join (10 min)**。

**使用 Zigbee2MQTT 的 USB 接收棒**　展开烧录页 T1 卡片的「使用步骤（含进阶 USB 棒版）」，烧录 USB 棒固件，然后用数据线把 C5 插到运行 Zigbee2MQTT 的主机上。在 Zigbee2MQTT 中选择 C5 的串口，适配器类型设置为 `zboss`。启动 Zigbee2MQTT 后，在它的网页点 **允许入网（Permit join）**，再让 Zigbee 子设备进入配对模式。[Zigbee2MQTT 的 ZBOSS 适配器说明](https://www.zigbee2mqtt.io/guide/adapters/zboss.html)

### T2 USB Thread 接收棒

**准备**　确认 C5 板载黑色贴片天线已扣紧，使用能运行应用（部分版本称「加载项」）的 HA 主机，保持路由器局域网 IPv6 开启，并准备一台明确标有 **Matter over Thread** 的设备进行扫码测试。

1. **刷入 T2 并插到 HA 主机**。在网页烧录器找到 **T2 · USB Thread 边界接收棒** 点击安装固件（换用途建议勾选 **Erase device**）。烧录完成且板子黄色小灯稳定常亮后关闭弹窗（T2 走有线 USB，无需配 Wi-Fi），从电脑拔下并直接插到 HA 主机的 USB 口。HA 运行在虚拟机里时，先把这块 `Espressif USB JTAG/serial debug unit` 串口直通分配给该虚拟机。
2. **安装并启动 `Matter Server` 与 `OpenThread Border Router`**。
   - 在 HA 打开 **设置 → 应用 → 应用商店（App store）**（部分版本称「加载项商店」），搜索并安装 **`Matter Server`**。安装完成后进入 **信息（Info）** 页点 **启动（Start）** 并开启 **开机自启（Start on boot）**，确认页面显示绿色 `Running`。

     ![在 Home Assistant 应用商店搜索并安装 Matter Server](assets/ha-appstore-matter-server.png)

     ![Matter Server 启动并运行状态](assets/ha-matter-server-running.png)

   - 回到 **应用商店（App store）** 搜索并安装 **`OpenThread Border Router`**。

     ![在 Home Assistant 应用商店搜索并安装 OpenThread Border Router](assets/ha-appstore-otbr.png)

   - 打开 `OpenThread Border Router` 顶部的 **配置（Configuration）** 页（`Options`）：
     - **Device**：选择 C5 对应的 `usb-Espressif_USB_JTAG_serial_debug_unit_...-if00`（或 `/dev/ttyACM0`）串口
     - **Baudrate**：选择 `460800`
     - **Hardware flow control**：保持关闭
     - 其余选项保持默认，点击 **保存（Save）**，切回 **信息（Info）** 页点击 **启动（Start）**，并在 **日志（Log）** 页确认启动无串口通信报错。[HA 的 Thread 接收棒配置说明](https://www.home-assistant.io/integrations/thread/#adding-a-third-party-thread-adapter-to-home-assistant)

     ![OpenThread Border Router 配置页参数参考](assets/ha-otbr-configuration.png)

     正常启动日志参考（看到 `Successfully sent discovery information to Home Assistant.`、`Role detached -> leader` 与 `Backbone Router becomes Primary!` 即表示就绪）：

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

3. **核对首选 Thread 网络并在手机同步凭据**。
   - **核对自动生成的 Thread 网络**：等待约 20–30 秒后打开 HA 的 **设置 → 设备与服务**，在下方 **已配置（Configured）** 区域确认 **`OpenThread Border Router`**、**`Thread`** 与 **`Matter`** 三个集成已自动就绪。点开 **`Thread` → `配置`（Configure）**（部分版本入口为 **设置 → 连接 → Thread**），核对默认创建好的 Thread 网络（如 `ha-thread-xxxx`）处于最上方的 **首选网络（Preferred network）**（如位于下方「其他网络」，点右侧 **设为首选网络** 即可）。
   - **手机连入同一路由器 Wi-Fi 并同步凭据**：在手机安装并登录 **Home Assistant Companion App**（iOS 需 16 及以上），先确认**手机连接的是和 HA 主机同一台路由器的主 Wi-Fi**（同一局域网网段，使用普通主网络并保持局域网流量直连，以便手机收到局域网内的 Thread 边界路由器广播）。随后在手机 App 完成凭据同步：
     - **Android**：在手机 Home Assistant App 打开 **设置 → 伴侣应用（Companion app） → 故障排除（Troubleshooting） → 同步 Thread 凭据（Sync Thread credentials）**，等待弹出凭据已同步提示。
     - **iPhone**：用管理员账号在手机 Home Assistant App 打开 Thread 页面，从首选网络卡片选择 **发送凭据到手机**。[HA 的 Thread 凭据同步说明](https://www.home-assistant.io/integrations/thread/)
4. **在手机 App 打开 Matter 标签扫码绑定设备**。给 Matter over Thread 设备通电并进入配对模式（之前配过其他控制器的设备先按说明书恢复出厂）。在 **手机端 Home Assistant App** 打开 **Matter** 页面（**设置 → 设备与服务 → Matter**，或 **设置 → 连接 → Matter**），点击右上角 **Add device（添加设备）**；在弹窗询问设备是否已添加到其他控制器时，新设备或已重置设备选择 **No. It's new.（否，它是新设备）**，随后扫描设备的 Matter 二维码或输入配对码完成绑定（在电脑浏览器点此入口时会提示改用手机端 App 操作）。等待约 20–60 秒绑定完成后，打开 HA 设备卡片，用开关、调光或读数变化验证。[HA 的 Matter 配对说明](https://www.home-assistant.io/integrations/matter/#adding-a-matter-device-to-home-assistant)

   | 1. 扫描 Matter 二维码 | 2. 加入 Thread 网络 | 3. 绑定完成 |
   | :---: | :---: | :---: |
   | ![扫描 Matter 二维码](assets/ha-matter-mobile-scan.jpg) | ![正在检查与 Thread 网络的连接性](assets/ha-matter-mobile-connecting.jpg) | ![设备已连接](assets/ha-matter-mobile-connected.jpg) |

   ![绑定完成后的 Home Assistant Matter 灯具设备控制页](assets/ha-matter-light-device.png)

### T3 5 GHz 蓝牙代理与房间定位

**准备**　确认 C5 板载黑色贴片天线已扣紧，HA 已启用内置 **Bluetooth（蓝牙）** 集成，且已安装或升级 **`Seeed HA Discovery` v3.13.0 及以上版本**。T3 在 5 GHz Wi-Fi 上把周边原始蓝牙广播实时转发给 HA，并直接在 HA 设备页长出 **Controls** 与 **Configuration** 控件卡片，免去外部网页直接完成周边查看与追踪登记。单块即可扩展一个区域的蓝牙覆盖；多房间定位时在每个目标房间放置 1 块 C5。

1. **刷入 T3、连网并添加到 HA**。
   - 在网页烧录器找到 **T3 · 5 GHz 蓝牙代理与房间定位** 点击 **安装并配网**（切换用途时勾选 **Erase device**），在自动弹出的 **Configure Wi-Fi** 中连接家庭 Wi-Fi（优先选 **5 GHz** 频段，与 2.4 GHz 蓝牙互不干扰）。
   - 在 HA 的 **设置 → 设备与服务** 认领发现的 **`XIAO C5 5G BLE Proxy`**（多房间部署时建议按房间命名，如 `Living C5 BLE`、`Study C5 BLE`），随后将板子插到目标房间的 USB 充电头上。
2. **在设备页确认运行状态**。
   - 打开 **`XIAO C5 5G BLE Proxy`** 设备页，等待约 5 秒确认 6 个通用状态实体正常刷新：
     - **HA Bluetooth Proxy**：显示 `Active (5 GHz)`（或 `Active (2.4 GHz)`），表示正在向 HA 实时转发蓝牙广播
     - **Nearby BLE Devices**：过去 60 秒内监听到的周边蓝牙设备总数（在 **开发者工具 → 状态** 的 `top_devices` 属性中也可查看信号最强的设备清单）
     - **BLE Adverts per Second** / **BLE Forwarded Rate**：每秒收到的蓝牙广播数与已去重转发给 HA 的速率
     - **Nearest BLE Device** / **Nearest BLE RSSI**：过去 5 秒内离 C5 最近的蓝牙设备名称或地址及信号强度
3. **在设备页直接管理与追踪蓝牙设备**。
   - **`XIAO C5 5G BLE Proxy`** 设备页现自带 **Controls** 与 **Configuration** 卡片（也可在左侧 `Device info` → **`Seeed HA Discovery`** → **`配置`** 查看完整表格清单）：
     - **查看并一键追踪周边设备（Controls）**：点开 **`Nearby BLE devices`** 下拉框直接浏览周围扫到的蓝牙设备，点 **`Refresh nearby BLE`** 随时刷新清单；选中目标后直接点击 **`Track selected BLE device`** 即可加入追踪（留空代号时自动生成默认代号）。
     - **手动输入 ID 追踪（Configuration）**：在 **`Tracking label`** 输入框填写简短英文代号（如 `phone`），在 **`Manual BLE ID (MAC / UUID / IRK)`** 输入框填写设备 MAC（`AA:BB:CC:DD:EE:FF`）、带短横线的 iBeacon UUID 或 32 位十六进制 IRK，点击 **`Add manual BLE target`** 即可保存。
     - **查看或移除追踪目标（Configuration）**：通过 **`Tracked BLE targets`** 下拉框确认当前已追踪的目标列表，选中后点 **`Remove tracked BLE target`** 即可取消追踪。
   - 保存追踪设置后，板子保存配置并自动重启，约 10 秒后 HA 设备页会自动新增 **`Tracked <代号> RSSI`** 实体（每块 T3 最多同时追踪 4 台设备；若要接入 HA 原生支持的蓝牙传感器，前往 **设置 → 设备与服务** 的 **「已发现（Discovered）」** 中点击 **添加** 即可接入）。

   ![Home Assistant 中 T3 蓝牙代理的 Controls、Sensors 与 Configuration 控制页](assets/ha-t3-ble-proxy-controls.jpg)

4. **进阶：多房间定位与人来灯亮（可选）**。
   - 在每个房间部署 1 块 T3，并使用上面相同的追踪代号追踪同一台随身设备。打开仓库中的[房间位置传感器模板](home-assistant/room_presence_template.yaml)，把 `rooms` 里的实体 ID 替换成各房间实际的 `Tracked <代号> RSSI` 实体 ID 后重载 HA 模板；再将[房间联动蓝图](home-assistant/blueprint_room_follow.yaml)复制到 HA 的 `config/blueprints/automation/seeed/` 目录并新建自动化即可启用人来灯亮。

### T4 无线 Thread 边界路由器

**准备**　确认 C5 板载黑色贴片天线已扣紧，HA 已安装或升级 `Seeed HA Discovery` 集成（`v3.14.0+`），C5 与 HA 位于同一可互通的家庭局域网，且路由器已开启局域网 **IPv6**。T4 可插在客厅、卧室等任意 USB 充电头上，通过 5 GHz Wi-Fi 把 Thread 网络桥接到家庭局域网。如需把 T4 并入现有家庭 Thread 网络，先确认 HA 中已有首选 Thread 网络（如按 [T2](#t2-usb-thread-接收棒) 建立的网络）。

1. **刷入 T4、连网并添加到 HA**。
   - 在网页烧录器找到 **T4 · 无线 Thread 边界路由器** 点击 **安装并配网**（切换用途时勾选 **Erase device**），在自动弹出的 **Configure Wi-Fi** 中连接家庭 **5 GHz Wi-Fi**（与 2.4 GHz Thread 互不干扰）。
   - 在 HA 的 **设置 → 设备与服务** 认领发现的 **`XIAO C5 5G Thread Border Router`**，随后把板子插到目标位置的 USB 充电头上。
   - 打开 T4 设备页，等待约 5–15 秒确认 4 个自带状态实体正常刷新：
     - **Thread Role**：启动完成后变为 `leader`（独立建网）或 `router`（并入现有网络）
     - **Thread Network Name**：首次上电默认显示 `XIAO-C5-Thread`
     - **Thread Channel**：首次上电默认显示 `25`
     - **Thread RLOC16**：显示节点在 Thread 网格中的 16 位短地址（如 `0x0400`）
2. **一键并入 HA 首选 Thread 网络（推荐）**。
   - 新版 Home Assistant 的 **Network information** 页面会隐藏原始十六进制凭据，只显示网络名称和频道，无需手动复制。
   - 在 HA 的 **`XIAO C5 5G Thread Border Router`** 设备页直接查看 **Controls（控制）** 卡片，点击 **`Join HA Preferred Thread network`**。集成会自动读取 HA 中已保存的首选 Thread 网络凭据（如 `ha-thread-xxxx`）并下发到 T4，T4 会自动切换信道并加入现有网格。
   ![T4 一键并入 HA 首选 Thread 网络后的设备页](assets/ha-t4-otbr-joined.png)
3. **手动 TLV 并网（可选，适用于外部 Thread 网络）**。
   - 如需并入外部自定义 Thread 网络而非 HA 首选网络，在 T4 设备页左侧点击 **访问（Visit）** 打开板载网页 `http://<板子IP>/`。
   - 找到 **Join Existing HA Thread Network (TLV)** 卡片，粘贴目标网络的完整十六进制 TLV 后点击 **Apply Thread Dataset TLV**，页面返回 `Applied Active Thread Dataset TLV. Joining mesh...` 即表示写入成功。
4. **验证并网效果与 Matter over Thread 设备控制**。
   - **核对 T4 设备页**：回到 HA 的 **`XIAO C5 5G Thread Border Router`** 设备页，等待约 5–20 秒确认 **Thread Network Name** 与 **Thread Channel** 已和 HA 首选网络一致，**Thread Role** 变为 `router`（或网络中仅剩 T4 时自动接管为 `leader`），**Thread RLOC16** 显示有效地址。
   - **核对 HA Thread 边界路由器列表**：打开 HA 的 **设置 → 设备与服务 → Thread → 配置**，在首选网络卡片下方确认新增了无线边界路由器节点。
   ![T4 已并入 HA 首选 Thread 网络](assets/ha-t4-thread-preferred.png)
   - **验证设备控制与配对**：
     - **验证无线桥接与冗余**：若该网络下已有通过 [T2](#t2-usb-thread-接收棒) 配好的 Matter over Thread 设备，可在 HA 中正常开关或调节它；如需验证 T4 独立无线承载能力，可暂时拔掉 T2，等待约 30–60 秒让 T4 的 **Thread Role** 切为 `leader`，此时再次操作该 Matter 设备仍可正常响应。
     - **添加新设备**：用已按 [T2 第 3 步](#t2-usb-thread-接收棒) 同步过首选网络凭据的 HA 手机 App，按 [T2 第 4 步](#t2-usb-thread-接收棒) 扫码绑定新的 Matter over Thread 设备。

首次上电且板上没有保存外部凭据时，T4 会在信道 `25` 独立建立 `XIAO-C5-Thread` 网络并将角色置为 `leader`。由于手机端配对 Matter 设备需要持有目标 Thread 网络的凭据，日常推荐先在 HA 建立可管理凭据的首选网络，再通过上方 TLV 步骤将 T4 并入同一网络，直接沿用标准手机扫码配对流程。

### T5 无线接收桥与配套按钮

**准备**　准备 **2 块**已扣紧黑色贴片天线的 XIAO ESP32-C5、已安装 `Seeed HA Discovery` 的 Home Assistant，以及一个 **5 GHz Wi-Fi** 网络（第 2 块配套按钮工作在 5 GHz ESP-NOW 频段，因此第 1 块接收桥必须接入 5 GHz Wi-Fi）。

1. **刷入并配置第 1 块板子（接收桥）**。
   - 在网页烧录器找到 **T5 · ESP-NOW 极速无线按钮桥**，点击 **安装接收桥（第 1 块）**（若从其他固件切换过来，勾选 **Erase device**），在自动弹出的 **Configure Wi-Fi** 中连接家庭 **5 GHz Wi-Fi**。
   - 在 HA 的 **设置 → 设备与服务** 认领发现的 **`XIAO C5 5G ESP-NOW Bridge`** 并保持供电。
   - 打开该设备页核对初始状态：**Wi-Fi Band** 显示 `5 GHz`，**ESP-NOW Active Channel** 显示当前 5 GHz 信道（如 `153`），**Last Button Action** 为 `idle`，**ESP-NOW Packets Received** 为 `0`。
2. **刷入第 2 块板子（配套无线按钮）**。
   - 把第 2 块 C5 插上电脑，展开 T5 卡片底部的 **📖 使用步骤 & 刷入第 2 块按钮**，点击 **🔘 刷入配套无线按钮（第 2 块）**（切换用途时勾选 **Erase device**）。
   - 按钮板**不需要填写任何 Wi-Fi 密码**，刷好后直接插到任意 USB 口或充电宝供电即可。
3. **实测按键动作与自动对频**。
   - 按下第 2 块板子上的 **`B`（BOOT）** 键：首次按键会自动扫描 5 GHz 信道找到 T5 接收桥并将它的 MAC 与信道记住（耗时约 0.5–1.5 秒）；后续每次触发延迟低于 15 毫秒，路由器日后若更换 5 GHz 信道也会自动重新对频。
   - 对着 HA 中的 T5 设备页依次实测 3 种手势，观察 **Last Button Action** 的实时跳变：
     - **单击**：显示 `single_press`
     - **快速双击**（约 0.25 秒内连按两下）：显示 `double_press`
     - **长按**（按住约 0.8–1 秒后松手）：显示 `long_press`
   - 每次触发会在面板保持约 1 秒后自动回到 `idle`，确保连续重复按同一种手势也能反复触发自动化。同时可核对 **ESP-NOW Packets Received**（每次按键递增）、**Last Sender MAC**（第 2 块板子 MAC）和 **Last Packet RSSI**（当前信号强度）。
   - **看灯排查**：按下时黄灯短闪一下表示发送成功（ACK）；若黄灯连闪 3 下，说明未收到接收桥应答，请把两块板放近并确认第 1 块设备的 **Wi-Fi Band** 确为 `5 GHz`。
   ![T5 接收桥设备页与三种按键手势实测记录](assets/ha-t5-espnow-bridge.png)
4. **在 HA 中绑定自动化控灯或场景**。
   - 打开 **设置 → 自动化与场景 → 创建自动化**，添加 **实体 → 状态（State）** 触发器，实体选择 **`Last Button Action`**，**变为（To）** 填写 `single_press`（**从（From）** 留空，以便每次从 `idle` 跳变都能触发），动作选择要开关的灯或场景；双击（`double_press`）和长按（`long_press`）按同样方式分别绑定即可。

### T6 Zigbee 中继

**准备**　已有一台 Zigbee 网关，如 T1、Zigbee2MQTT 或 ZHA。

1. **开放现有网络入网**。T1 打开 **Permit Join (10 min)**，Zigbee2MQTT 点 **允许入网（Permit join）**，ZHA 进入 **Zigbee Home Automation → 添加设备**。
2. **给中继供电**。刷入 T6（从其他角色切换时在烧录弹窗勾选 `Erase device`），先在网关附近接到 USB 电源。黄灯闪烁时正在尝试入网，常亮后可移到网关与目标房间之间的插座，保持供电。
3. **验证入网与远端设备**。中继在 Zigbee2MQTT 或 ZHA 中会识别为 `XIAO-C5-ZB-Repeater` 并暴露一个可控板载黄灯的灯控实体，在 T1 上也可查看 **Paired Zigbee Devices** 和 **Last Zigbee Event** 确认入网与定位。把按钮或传感器放到平时要用的位置，连做几次动作检查 HA 是否每次收到，并通过 Zigbee2MQTT 或 ZHA 的网络拓扑查看连接关系。
4. **换网配对**。通电后长按板上的 **B（BOOT）** 键约 5 秒，看到黄灯重新闪烁后，在目标 Zigbee 网关开放入网。

### T7 Thread 中继

**准备**　Home Assistant 中已有运行的 Thread 网络（如 T2、T4 或 Apple/Google 边界路由器），并已安装 `Seeed HA Discovery` v3.14.0 及以上版本。

1. **烧录并连网**。在烧录页安装 T7 固件（从其他角色切换时在烧录弹窗勾选 `Erase device`），按烧录完成后的弹窗提示连上家庭 5 GHz Wi-Fi（或连接 `Seeed-C5-...` 热点配网）。
2. **接入 Home Assistant**。打开 HA **设置 → 设备与服务**，添加发现的 `XIAO C5 Thread Mesh Repeater` 设备。
3. **一键加入家庭 Thread 网络**。进入 T7 设备页点击 **`Join HA Preferred Thread network`**，等待 **Thread Network Name**、**Thread Channel** 与 **Thread Role**（变为 `child` 或 `router`）更新，板载黄灯由闪烁变为常亮即入网成功。若用于无 Wi-Fi 环境，也可展开烧录页 T7 卡片折叠栏通过 USB 写入 TLV 凭据。
4. **移至中继位置并换网**。确认入网后可将 T7 拔下并插到边界路由器与目标房间之间的走廊常供电插座（已保存的 Thread 凭据在本地持久生效，即使走廊 Wi-Fi 较弱也能正常中继），控制远端 Thread 设备验证状态返回。需要换网时，通电状态下长按 **B（BOOT）** 键约 5 秒清空配置后重新配对即可。

### T8 Wi-Fi 走动检测

1. **接入并摆放 C5**。烧录 T8（从其他角色切换时在烧录弹窗勾选 `Erase device`）、连接家庭 2.4 GHz 或 5 GHz Wi-Fi 后，在 HA 添加 `XIAO C5 Wi-Fi Wave Motion`。把 C5 放到房间另一端，让路由器到 C5 之间经过常走动的区域。
2. **校准空房间**。让房间保持安静，在 HA 设备页等待 **Room Wave Status** 从 `calibrating` 变为 `clear`。如果一直停在校准状态，查看 **CSI Sample Rate**。采样持续偏低时，先把 C5 移到离路由器更近的位置重测。需要重新校准时，点 **Recalibrate Baseline**，并保持房间安静。
3. **走动测试**。人在检测区域走几步，观察 **Room Wave Status** 是否变为 `moving`、**Wi-Fi Motion** 是否变为 `1`，以及 **Movement Score** 是否上升。房间恢复安静后，等状态回到 `clear`。
   ![T8 Wi-Fi 走动检测设备页与活动状态切换实测截图](assets/ha-t8-csi-motion.png)
4. **用于自动化**。可以用 **Wi-Fi Motion** 变为 `1` 触发开灯。需要识别长时间静坐时，可搭配 [T3 房间定位](#t3-蓝牙传感器与房间定位)，综合走动与随身设备信息。

### T9 无线频谱扫描

1. **接入 C5**。烧录 T9（从其他角色切换时在烧录弹窗勾选 `Erase device`）并连接家庭 2.4 GHz 或 5 GHz Wi-Fi，在 HA 添加 `XIAO C5 RF Spectrum Doctor`，把板子放到要测量的位置。
2. **查看扫描结果**。打开 T9 设备页，等待首轮扫描。**2.4 GHz Congestion** 和 **5 GHz Congestion** 是扫描得出的拥挤估计，**Nearby APs 2.4G / 5G** 是周边检测到的接入点数量。
   ![T9 双频无线频谱体检仪在 HA 中的扫描与信道建议实测界面](assets/ha-t9-rf-spectrum.png)
3. **比较位置和信道**。在不同房间重新扫描，可比较各位置的无线环境。**Recommended Zigbee Channel** 和 **Recommended Thread Channel** 是供部署参考的信道建议。调整已在使用的网络前，先确认对应网关的信道修改或迁移方式。
4. **手动刷新**。点 **Rescan Spectrum Now** 或短按板上的 **B（BOOT）** 键可立即发起扫描。设备平时也会约每分钟刷新一次。

## 常见问题


| 现象                                                 | 检查方法                                                                                                          |
| ---------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------- |
| 浏览器没有看到 C5 串口                               | 换 USB-C 数据线和电脑 USB 口，再按住**BOOT** 插线重试。                                                           |
| 烧录后找不到 Wi-Fi 配网页                            | 连接 C5 的`Seeed-C5-...` 热点，在浏览器打开 `http://192.168.4.1`。                                                |
| 在 HA 看到了网关，找不到刚配对的 Zigbee 按钮或传感器 | 先看 T1 的配对计数和加入记录，再到**Seeed HA Discovery → 设备** 查看子设备卡片。按钮按一次，传感器等它首次上报。 |
| T6 黄灯持续闪烁                                      | 确认现有 Zigbee 网关已开放入网，再把中继移到网关附近配对。                                                        |
| T7 入网后黄灯持续闪烁                            | 确认 HA **设置 → 设备与服务 → Thread** 中已设有首选网络，再点击一次 **Join HA Preferred Thread network** 并将中继靠近边界路由器。 |
| 想把一块 C5 改成另一款工具                           | 把板子接回电脑，在新角色的卡片烧录。切换用途并清除旧配置时选择**Erase device**，然后按新角色的流程接入。          |

开发者新增 T1 设备适配时，可参阅[中英双语开发指南](firmware/t1-zigbee-5g-gateway/AGENTS.md)。
