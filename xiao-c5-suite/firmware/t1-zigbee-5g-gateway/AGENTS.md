# T1 Zigbee 设备适配开发指南 / T1 Zigbee Device Development Guide

## 简体中文

本指南用于扩展 T1 无线 Zigbee 网关的设备兼容性。网关负责配对、保存设备身份和发布 Home Assistant（HA）子设备。厂商适配负责描述设备身份和解释设备发来的报文。

### 先确定改动位置

| 设备行为 | 入口 |
| --- | --- |
| 设备使用网关已有的标准 Zigbee 属性，如温度、湿度或电池 | 在 `main/main.c` 中核对通用发现与属性处理。已有通用处理覆盖时，直接验证实机。 |
| 新型号可以沿用现有解析器，或者需要调整上报端点、绑定或入网读取 | 在 `main/device_profiles/registry.c` 中注册设备规则。 |
| 厂商用自己的报文表达动作或测量值 | 在 `main/device_profiles/` 中新增或扩展解析器，并在注册表中引用。 |

### 新增设备的步骤

1. 收集 Zigbee Basic 的 `manufacturerName`（`0x0004`）和 `modelIdentifier`（`0x0005`）原值，记录端点、簇 ID、报文方向和需要支持的动作或属性。遇到入网成功但上报缺失的设备，分别核实它是否需要绑定、入网时的属性读取，或由网关回复命令。资料可来自实机日志、厂商文档或可核对的上游适配，提交时注明出处和验证方式。
2. 默认用厂家标识和型号精确匹配。同一型号可能对应多种设备，如涂鸦 `_TZ3000_fa9mlvja` / `TS0041`。仅在有兼容证据时使用只按型号匹配，或为历史配对启用 `allow_unknown_manufacturer`。每个型号至多设置一个缺少厂家标识时使用的规则。匹配不到的设备走通用处理。
3. 优先复用已有解析器。新增解析器采用 `device_profile.h` 的接口，先检查簇、端点、方向、类型和长度中与当前报文相关的字段。按键返回 `BUTTON_ACTION_*` 和 Zigbee 事务序号，测量值用 `CAP_*` 标记实际出现的字段并换算成 HA 使用的单位。需要回复时填写 `reply` 和 `reply_size`，回复长度受数组容量限制。`consume` 表示这条命令由适配器处理完毕，设为 `false` 时协议栈还可以继续处理。
4. 在 `tests/test_button_frames.c` 添加可复现的报文样本和预期结果。覆盖正常动作或测量值、相近型号或错误端点，以及缺字节的报文。依赖回复或去重的设备同时覆盖回复字节和重复上报。样本标明来自实机、文档还是构造，提交前移除真实设备地址、网络密钥和配网凭据。

现有例子包括 SONOFF `SNZB-01P` 的 On/Off 命令、Seeed `IoT_Button` 的 IAS Zone 状态、`IoT_Button_Actions` 的三击与长按松手、涂鸦 `TS0041` 的 `0xFD` 命令。Aqara / Xiaomi LUMI 的 Basic `0xFF01` 历史兼容由 `lumi.c` 处理，设备先发测量值再上报身份时仍能读取该属性。

解析器只处理报文和返回结果。设备身份、实体编号、Zigbee 收发和 HA 发布由网关统一管理。保持已有配对的标识、实体后缀、动作名称和 `CAP_*` 位值稳定，因为自动化与持久化记录依赖这些值。遇到尚未支持的 HA 实体类型时，先定义所有设备都能复用的能力，再为型号添加映射。

### 验证与提交

在本目录运行以下命令。本机报文测试需要 Bash 和 C11 编译器，固件编译使用本项目的 ESP-IDF 版本及锁定依赖。

```bash
bash tests/run.sh
idf.py reconfigure build
```

修改 T1 的拉取请求会自动运行报文测试。拉取请求中记录厂家标识、型号、覆盖的动作或属性、样本来源和验证结果。有实机时，在 HA 的子设备页检查各个动作或读数，并在重启或原地更新网关后检查设备卡片和自动化仍然有效。分别记录报文测试、固件编译和实机结果。

## English

This guide covers device compatibility in the T1 wireless Zigbee gateway. The gateway handles pairing, persistent device identity, and publishing Home Assistant (HA) child devices. Device profiles identify accessories and interpret the frames they send.

### Choose where to make the change

| Device behavior | Entry point |
| --- | --- |
| The device uses standard Zigbee attributes already supported by the gateway, such as temperature, humidity, or battery | Check generic discovery and attribute handling in `main/main.c`. Verify on hardware when the generic implementation already covers the device. |
| A model can reuse an existing decoder or requires a reporting endpoint, binding, or commissioning read | Register the device in `main/device_profiles/registry.c`. |
| A manufacturer uses private frames for actions or measurements | Add or extend a decoder in `main/device_profiles/` and reference it in the registry. |

### Add a device

1. Collect the exact Zigbee Basic `manufacturerName` (`0x0004`) and `modelIdentifier` (`0x0005`) values. Record the endpoint, cluster ID, frame direction, and actions or attributes to support. If pairing succeeds and reports are missing, check for binding, a commissioning read, or a command response. Use hardware logs, manufacturer documentation, or a verifiable upstream implementation, and state the source and validation method in the pull request.
2. Match manufacturer and model exactly by default. A model can cover several devices, such as Tuya `_TZ3000_fa9mlvja` / `TS0041`. Use model-only matching or enable `allow_unknown_manufacturer` for older pairings when evidence supports that scope. Keep one rule at most for a model with a missing manufacturer. Unmatched devices use the generic path.
3. Reuse an existing decoder when possible. For a new decoder, follow `device_profile.h` and validate the cluster, endpoint, direction, type, and length where relevant to the frame. Return `BUTTON_ACTION_*` and the Zigbee transaction number for buttons. Set `CAP_*` only for the measurements present and convert them to HA units. For a response, set `reply` and `reply_size` within the array capacity. Set `consume` when the adapter has fully handled the command. With `false`, the Zigbee stack can continue processing it.
4. Add reproducible frames and expected results to `tests/test_button_frames.c`. Cover valid actions or measurements, similar models or wrong endpoints, and truncated frames. When replies or retransmission filtering matter, also check response bytes and repeated reports. Identify samples as hardware captures, documentation examples, or constructed fixtures. Remove real device addresses, network keys, and commissioning credentials before submitting.

Existing examples include SONOFF `SNZB-01P` On/Off commands, Seeed `IoT_Button` IAS Zone status, `IoT_Button_Actions` triple clicks and hold releases, and Tuya `TS0041` command `0xFD`. `lumi.c` handles the legacy Aqara / Xiaomi LUMI Basic attribute `0xFF01`, including reports sent before discovery has received the device identity.

Decoders parse frames and return results. The gateway owns device identity, entity IDs, Zigbee transport, and HA publishing. Keep existing pairing identifiers, entity suffixes, action names, and `CAP_*` bit values stable for automations and stored records. For a new HA entity type, define a capability that devices can share before mapping a model to it.

### Validate and submit

Run the following commands from this directory. The host test requires Bash and a C11 compiler. The firmware build uses the project's ESP-IDF version and locked dependencies.

```bash
bash tests/run.sh
idf.py reconfigure build
```

Pull requests that change T1 run the frame tests automatically. Include the manufacturer, model, actions or attributes, sample source, and validation results. If hardware is available, check each action or reading on the HA child device page. After restarting or upgrading the gateway in place, verify that the child device and its automations still work. Record frame tests, firmware builds, and hardware checks separately.
