"""
Seeed HA Discovery - 常量定义文件
Seeed HA Discovery - Constants definition file.

这个文件定义了集成中使用的所有常量，包括：
This file defines all constants used in the integration, including:
- 域名和制造商信息 | Domain and manufacturer information
- 配置相关的键名 | Configuration key names
- 默认端口设置 | Default port settings
- mDNS 服务类型 | mDNS service type
- WebSocket 消息类型 | WebSocket message types
- BLE 相关配置 | BLE related configurations
"""
from typing import Final

# =============================================================================
# 基本信息 | Basic Information
# =============================================================================

# 集成域名，Home Assistant 用这个来识别集成
# Integration domain, used by Home Assistant to identify the integration
DOMAIN: Final = "seeed_ha_discovery"

# 制造商名称，显示在设备信息中
# Manufacturer name, shown in device info
MANUFACTURER: Final = "Seeed Studio"

# =============================================================================
# 配置键名 | Configuration Keys
# =============================================================================

# 设备唯一标识符
# Unique device identifier
CONF_DEVICE_ID: Final = "device_id"

# 设备主机地址（IP 或主机名）
# Device host address (IP or hostname)
CONF_HOST: Final = "host"

# WebSocket 端口
# WebSocket port
CONF_PORT: Final = "port"

# 设备型号
# Device model
CONF_MODEL: Final = "model"

# =============================================================================
# 默认值 | Default Values
# =============================================================================

# HTTP 服务器默认端口
# Default HTTP server port
DEFAULT_HTTP_PORT: Final = 80

# WebSocket 服务器默认端口
# Default WebSocket server port
DEFAULT_WS_PORT: Final = 81

# 摄像头服务器默认端口
# Default camera server port
DEFAULT_CAMERA_PORT: Final = 82

# 摄像头可达性探测间隔（秒）
# Camera reachability probe interval in seconds
CAMERA_AVAILABILITY_SCAN_INTERVAL: Final = 30

# 重连间隔（秒）| Reconnect interval in seconds
RECONNECT_INTERVAL: Final = 5

# 心跳间隔（秒）
# Heartbeat interval in seconds
# 较短的心跳间隔可以更快检测到设备离线（如深度睡眠）
# Shorter heartbeat allows faster detection of device offline (e.g. deep sleep)
HEARTBEAT_INTERVAL: Final = 10

# =============================================================================
# mDNS 配置 | mDNS Configuration
# =============================================================================

# mDNS 服务类型，用于自动发现设备
# mDNS service type for auto-discovery
# 设备会广播这个服务类型，HA 会自动发现
# Device broadcasts this service type, HA will auto-discover
ZEROCONF_SERVICE_TYPE: Final = "_seeed_ha._tcp.local."

# =============================================================================
# WebSocket 消息类型 | WebSocket Message Types
# =============================================================================

# 心跳检测 - 设备发送
# Heartbeat ping - sent by device
MSG_TYPE_PING: Final = "ping"

# 心跳响应 - HA 回复
# Heartbeat response - sent by HA
MSG_TYPE_PONG: Final = "pong"

# 状态更新 - 设备上报传感器数据
# State update - device reports sensor data
MSG_TYPE_STATE: Final = "state"

# 设备发现 - 设备上报自己支持的实体
# Device discovery - device reports its entities
MSG_TYPE_DISCOVERY: Final = "discovery"

# 控制命令 - HA 发送到设备
# Control command - sent from HA to device
MSG_TYPE_COMMAND: Final = "command"

# HA 状态推送 - HA 发送订阅的实体状态到设备
# HA state push - HA sends subscribed entity states to device
MSG_TYPE_HA_STATE: Final = "ha_state"

# HA 状态清除 - 清除设备上所有订阅的 HA 状态
# HA state clear - clear all subscribed HA states on device
MSG_TYPE_HA_STATE_CLEAR: Final = "ha_state_clear"

# HA entity control request and result | HA 实体控制请求与结果
MSG_TYPE_HA_ENTITY_COMMAND: Final = "ha_entity_command"
MSG_TYPE_HA_ENTITY_COMMAND_RESULT: Final = "ha_entity_command_result"

# 设备休眠通知 - 设备即将进入休眠模式
# Device sleep notification - device is about to enter sleep mode
MSG_TYPE_SLEEP: Final = "sleep"

# Infrared raw transmission request | 红外原始波形发射请求
MSG_TYPE_IR_TRANSMIT: Final = "ir_transmit"

# Infrared transmission result | 红外发射结果
MSG_TYPE_IR_TRANSMIT_RESULT: Final = "ir_transmit_result"

# Infrared learning control and result | 红外学习控制与结果
MSG_TYPE_IR_LEARN_START: Final = "ir_learn_start"
MSG_TYPE_IR_LEARN_CANCEL: Final = "ir_learn_cancel"
MSG_TYPE_IR_LEARN_RESULT: Final = "ir_learn_result"

# IR Mate built-in actions and offline touch profile synchronization
# IR Mate 内置动作和离线触摸配置同步
MSG_TYPE_IR_BUILTIN_COMMAND: Final = "ir_builtin_command"
MSG_TYPE_IR_TOUCH_BINDING_SET: Final = "ir_touch_binding_set"
MSG_TYPE_IR_TOUCH_BINDING_RESULT: Final = "ir_touch_binding_result"
MSG_TYPE_IR_TOUCH_STATUS_REQUEST: Final = "ir_touch_status_request"
MSG_TYPE_IR_TOUCH_STATUS_RESULT: Final = "ir_touch_status_result"

# Physical touch gesture reported by the device for online stateful handling
# 设备上报的物理触摸手势,供在线有状态处理
MSG_TYPE_IR_GESTURE: Final = "ir_gesture"

# Raw BLE advertisement batch forwarded by remote Bluetooth proxy nodes
MSG_TYPE_BLE_ADV: Final = "ble_adv"

# =============================================================================
# 实体订阅配置 | Entity Subscription Configuration
# =============================================================================

# 订阅的 HA 实体列表
# List of subscribed HA entities
CONF_SUBSCRIBED_ENTITIES: Final = "subscribed_entities"

# =============================================================================
# 支持的平台 | Supported Platforms
# =============================================================================

# 支持传感器、开关和摄像头平台
# Supports sensor, switch and camera platforms
PLATFORMS: Final = [
    "sensor",
    "switch",
    "camera",
    "remote",
    "select",
    "climate",
    "button",
    "text",
    "event",
]

# Default carrier frequency used for learned raw signals
# 学习到的原始信号所使用的默认载波频率
DEFAULT_IR_CARRIER_FREQUENCY: Final = 38000

# =============================================================================
# BLE 配置 | BLE Configuration
# =============================================================================

# Seeed Manufacturer ID (0x5EED = 24301)
SEEED_MANUFACTURER_ID: Final = 0x5EED

# BTHome Service UUID
BTHOME_SERVICE_UUID: Final = "0000fcd2-0000-1000-8000-00805f9b34fb"

# Seeed HA Control Service UUID (用于双向通信 | for bidirectional communication)
SEEED_CONTROL_SERVICE_UUID: Final = "5eed0001-b5a3-f393-e0a9-e50e24dcca9e"
SEEED_CONTROL_COMMAND_CHAR_UUID: Final = "5eed0002-b5a3-f393-e0a9-e50e24dcca9e"
SEEED_CONTROL_STATE_CHAR_UUID: Final = "5eed0003-b5a3-f393-e0a9-e50e24dcca9e"
SEEED_HA_STATE_CHAR_UUID: Final = "5eed0004-b5a3-f393-e0a9-e50e24dcca9e"

# BLE HA State subscription configuration
# BLE HA 状态订阅配置
CONF_BLE_SUBSCRIBED_ENTITIES: Final = "ble_subscribed_entities"

# 连接类型 | Connection type
CONF_CONNECTION_TYPE: Final = "connection_type"
CONNECTION_TYPE_WIFI: Final = "wifi"
CONNECTION_TYPE_BLE: Final = "ble"

# BLE 设备地址 | BLE device address
CONF_BLE_ADDRESS: Final = "ble_address"

# BLE 设备是否支持控制 | Whether BLE device supports control
CONF_BLE_CONTROL: Final = "ble_control"

# =============================================================================
# BTHome 传感器类型映射 | BTHome Sensor Type Mapping
# =============================================================================

# BTHome Object ID 到 Home Assistant 传感器类型的映射
# BTHome Object ID to Home Assistant sensor type mapping
BTHOME_SENSOR_TYPES: Final = {
    0x01: {"name": "Battery", "device_class": "battery", "unit": "%"},
    0x02: {"name": "Temperature", "device_class": "temperature", "unit": "°C", "factor": 0.01},
    0x03: {"name": "Humidity", "device_class": "humidity", "unit": "%", "factor": 0.01},
    0x04: {"name": "Pressure", "device_class": "pressure", "unit": "hPa", "factor": 0.01},
    0x05: {"name": "Illuminance", "device_class": "illuminance", "unit": "lx", "factor": 0.01},
    0x06: {"name": "Mass", "device_class": "weight", "unit": "kg", "factor": 0.01},
    0x08: {"name": "Dewpoint", "device_class": "temperature", "unit": "°C", "factor": 0.01},
    0x09: {"name": "Count", "device_class": None, "unit": None},
    0x0A: {"name": "Energy", "device_class": "energy", "unit": "kWh", "factor": 0.001},
    0x0B: {"name": "Power", "device_class": "power", "unit": "W", "factor": 0.01},
    0x0C: {"name": "Voltage", "device_class": "voltage", "unit": "V", "factor": 0.001},
    0x0D: {"name": "PM2.5", "device_class": "pm25", "unit": "µg/m³"},
    0x0E: {"name": "PM10", "device_class": "pm10", "unit": "µg/m³"},
    0x12: {"name": "CO2", "device_class": "carbon_dioxide", "unit": "ppm"},
    0x13: {"name": "TVOC", "device_class": "volatile_organic_compounds", "unit": "µg/m³"},
    0x14: {"name": "Moisture", "device_class": "moisture", "unit": "%", "factor": 0.01},
    0x2E: {"name": "Humidity", "device_class": "humidity", "unit": "%"},
    0x45: {"name": "Temperature", "device_class": "temperature", "unit": "°C", "factor": 0.1},
    0x46: {"name": "UV Index", "device_class": None, "unit": "UV index"},
}

# BTHome 二进制传感器类型映射
# BTHome binary sensor type mapping
# 注意：这些作为普通 sensor 创建时，device_class 需要设为 None
# Note: When created as regular sensor, device_class needs to be None
# 因为 HA 的 sensor 和 binary_sensor 的 device_class 不同
# Because HA's sensor and binary_sensor have different device_class values
BTHOME_BINARY_SENSOR_TYPES: Final = {
    0x0F: {"name": "Generic", "device_class": None},
    0x10: {"name": "Power State", "device_class": None},  # 二进制：电源开/关 | Binary: power on/off
    0x11: {"name": "Opening", "device_class": None},      # 二进制：开门/关门 | Binary: door open/closed
    0x15: {"name": "Battery Low", "device_class": None},
    0x16: {"name": "Battery Charging", "device_class": None},
    0x20: {"name": "Occupancy", "device_class": None},
    0x21: {"name": "Motion", "device_class": None},
}

# BTHome 事件类型（如按钮）| BTHome event types (e.g., button)
BTHOME_EVENT_TYPES: Final = {
    0x3A: {"name": "Button", "events": {
        0x00: "none",
        0x01: "press",
        0x02: "double_press",
        0x03: "triple_press",
        0x04: "long_press",
        0x05: "long_double_press",
        0x06: "long_triple_press",
    }},
}
