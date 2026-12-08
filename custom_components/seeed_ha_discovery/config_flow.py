"""
Seeed HA Discovery - 配置流程
Seeed HA Discovery - Config flow.

这个文件处理设备的添加流程，支持三种方式：
This file handles the device addition flow, supporting three methods:
1. 手动添加 - 用户输入设备 IP 地址 (WiFi 设备)
   Manual addition - User enters device IP address (WiFi devices)
2. 自动发现 (mDNS) - 通过 Zeroconf 自动发现局域网内的 WiFi 设备
   Auto-discovery (mDNS) - Discover WiFi devices on LAN via Zeroconf
3. 自动发现 (BLE) - 通过蓝牙发现 BTHome 格式的 BLE 设备
   Auto-discovery (BLE) - Discover BLE devices in BTHome format via Bluetooth

WiFi 自动发现工作原理 | WiFi auto-discovery mechanism:
- ESP32 设备会广播 mDNS 服务 (_seeed_ha._tcp)
  ESP32 devices broadcast mDNS service (_seeed_ha._tcp)
- Home Assistant 监听这个服务类型
  Home Assistant listens for this service type
- 当发现新设备时，会弹出通知让用户确认添加
  When new device is found, a notification pops up for user confirmation

BLE 自动发现工作原理 | BLE auto-discovery mechanism:
- XIAO nRF52840/ESP32 设备广播 BTHome 格式的数据
  XIAO nRF52840/ESP32 devices broadcast BTHome format data
- Home Assistant 通过蓝牙适配器扫描并识别
  Home Assistant scans and identifies via Bluetooth adapter
- 当发现新设备时，会弹出通知让用户确认添加
  When new device is found, a notification pops up for user confirmation
"""
from __future__ import annotations

import asyncio
import logging
from typing import Any

import aiohttp
import voluptuous as vol

from homeassistant import config_entries
from homeassistant.components import zeroconf
from homeassistant.components.bluetooth import (
    BluetoothServiceInfoBleak,
    async_discovered_service_info,
)
from homeassistant.const import CONF_HOST, CONF_NAME
from homeassistant.core import callback
from homeassistant.data_entry_flow import FlowResult
from homeassistant.exceptions import HomeAssistantError
from homeassistant.helpers.aiohttp_client import async_get_clientsession
from homeassistant.helpers import selector

from .const import (
    DOMAIN,
    CONF_DEVICE_ID,
    CONF_PORT,
    CONF_MODEL,
    CONF_CONNECTION_TYPE,
    CONF_BLE_ADDRESS,
    CONF_BLE_CONTROL,
    CONF_BLE_SUBSCRIBED_ENTITIES,
    CONF_SUBSCRIBED_ENTITIES,
    CONNECTION_TYPE_WIFI,
    CONNECTION_TYPE_BLE,
    DEFAULT_HTTP_PORT,
    DEFAULT_WS_PORT,
    SEEED_CONTROL_SERVICE_UUID,
)
from .bluetooth import parse_ble_advertisement, is_seeed_ble_device
from .ble_tracking import (
    MAX_TRACKED,
    async_fetch_firmware_scan,
    async_fetch_targets,
    async_save_targets,
    build_nearby_rows,
    firmware_supports_tracking,
    format_nearby_markdown,
    normalize_target_id,
    sanitize_label,
)

# 创建日志记录器 | Create logger
_LOGGER = logging.getLogger(__name__)


def _generate_display_name(base_name: str, mac_address: str) -> str:
    """
    生成带 MAC 地址后缀的显示名称
    Generate display name with MAC address suffix.
    
    例如 | Example: "HA Display" + "AA:BB:CC:DD:EE:FF" -> "HA Display (EEFF)"
    """
    if mac_address:
        # 取 MAC 地址最后4位（去掉冒号后的最后4个字符）
        # Get last 4 characters of MAC address (without colons)
        mac_clean = mac_address.replace(":", "").upper()
        mac_suffix = mac_clean[-4:] if len(mac_clean) >= 4 else mac_clean
        return f"{base_name} ({mac_suffix})"
    return base_name


class SeeedHAConfigFlow(config_entries.ConfigFlow, domain=DOMAIN):
    """
    Seeed HA Discovery 配置流程处理器
    Handle a config flow for Seeed HA Discovery.

    这个类处理三种配置流程：
    1. user - 用户手动输入设备地址
    2. zeroconf - WiFi 设备自动发现后用户确认
    3. bluetooth - BLE 设备自动发现后用户确认
    """

    # 配置流程版本，用于迁移旧配置 | Config flow version for migration
    VERSION = 1

    @staticmethod
    @callback
    def async_get_options_flow(
        config_entry: config_entries.ConfigEntry,
    ) -> config_entries.OptionsFlow:
        """
        获取选项配置流程
        Get the options flow for this handler.
        
        用于让用户配置要订阅的 HA 实体。
        Used to let users configure HA entities to subscribe.
        
        注意：新版 HA 会自动设置 config_entry，不需要传参。
        Note: New HA versions auto-set config_entry, no need to pass it.
        """
        return SeeedHAOptionsFlow()

    def __init__(self) -> None:
        """
        初始化配置流程
        Initialize the config flow.

        保存自动发现时获取的设备信息。
        Saves device info obtained during auto-discovery.
        """
        # 设备地址 (WiFi: IP 地址, BLE: MAC 地址) | Device address (WiFi: IP, BLE: MAC)
        self._host: str | None = None
        # WebSocket 端口 (仅 WiFi) | WebSocket port (WiFi only)
        self._port: int = DEFAULT_WS_PORT
        # 设备唯一 ID | Device unique ID
        self._device_id: str | None = None
        # 设备名称 | Device name
        self._device_name: str | None = None
        # 设备型号 | Device model
        self._model: str | None = None
        # 连接类型 (wifi / ble) | Connection type (wifi / ble)
        self._connection_type: str = CONNECTION_TYPE_WIFI
        # BLE 设备地址 | BLE device address
        self._ble_address: str | None = None
        # MAC 地址（用于生成显示名称）| MAC address (for generating display name)
        self._mac_address: str | None = None
        # BLE 设备的传感器信息 (用于显示) | BLE sensor info (for display)
        self._ble_sensors: list[str] = []
        # BLE 设备是否支持控制 | Whether BLE device supports control
        self._ble_control: bool = False
        # BLE 设备的开关配置 | BLE switch configs
        self._switch_configs: list[dict[str, Any]] = []

    async def async_step_user(
        self, user_input: dict[str, Any] | None = None
    ) -> FlowResult:
        """
        处理用户手动添加设备
        Handle the initial step - manual device addition.

        显示一个表单让用户输入设备 IP 地址。
        Shows a form for user to enter device IP address.

        参数 | Args:
            user_input: 用户输入的数据，首次调用时为 None | User input data, None on first call

        返回 | Returns:
            FlowResult: 下一步的操作（显示表单或创建入口）| Next action (show form or create entry)
        """
        errors: dict[str, str] = {}

        if user_input is not None:
            # 用户已提交表单 | User submitted form
            host = user_input[CONF_HOST]
            port = user_input.get(CONF_PORT, DEFAULT_WS_PORT)

            # 尝试连接到设备 | Trying to connect to device
            _LOGGER.info("Trying to connect to device: %s:%s", host, port)

            # 尝试连接并获取设备信息 | Try to connect and get device info
            try:
                device_info = await self._async_get_device_info(host)

                if device_info:
                    # 成功获取设备信息 | Successfully got device info
                    # 优先使用 MAC 地址生成唯一 ID，这是最可靠的设备标识
                    # Prefer MAC address for unique ID as it's the most reliable identifier
                    mac_address = device_info.get("mac", "")
                    if mac_address:
                        # 使用 MAC 地址作为设备 ID（移除冒号并转大写）
                        # Use MAC address as device ID (remove colons and uppercase)
                        device_id = mac_address.replace(":", "").upper()
                    else:
                        # 回退到 device_id 或 IP 地址
                        # Fallback to device_id or IP address
                        device_id = device_info.get("device_id", host.replace(".", "_"))

                    # 检查设备是否已存在 | Check if device already exists
                    await self.async_set_unique_id(device_id)
                    self._abort_if_unique_id_configured()

                    # 设备信息获取成功 | Device info retrieved successfully
                    _LOGGER.info("Device info retrieved: %s (device_id=%s, mac=%s)", 
                                device_info, device_id, mac_address)

                    # 生成带 MAC 后缀的显示名称
                    # Generate display name with MAC suffix
                    base_name = device_info.get("name", f"Seeed HA ({host})")
                    display_name = _generate_display_name(base_name, mac_address)

                    # 检查设备是否已被其他 HA 实例连接
                    # Check if device is already connected to another HA instance
                    is_connected = device_info.get("connected", False)
                    if is_connected:
                        # 设备已被其他 HA 连接，保存信息并跳转到确认步骤
                        # Device already connected, save info and go to confirm step
                        _LOGGER.warning(
                            "Device %s is already connected to another HA instance",
                            host
                        )
                        self._host = host
                        self._port = port
                        self._device_id = device_id
                        self._device_name = display_name
                        self._model = device_info.get("model", "ESP32")
                        self._mac_address = mac_address
                        return await self.async_step_confirm_already_connected()

                    # 创建配置入口 | Create config entry
                    return self.async_create_entry(
                        title=display_name,
                        data={
                            CONF_HOST: host,
                            CONF_PORT: port,
                            CONF_DEVICE_ID: device_id,
                            CONF_MODEL: device_info.get("model", "ESP32"),
                            CONF_CONNECTION_TYPE: CONNECTION_TYPE_WIFI,
                            "mac_address": mac_address,
                        },
                    )
                else:
                    # 无法获取设备信息 | Cannot get device info
                    _LOGGER.warning("Cannot get device info: %s", host)
                    errors["base"] = "cannot_connect"

            except asyncio.TimeoutError:
                # 连接超时 | Connection timeout
                _LOGGER.warning("Connection timeout: %s", host)
                errors["base"] = "timeout"
            except Exception as err:
                # 连接时发生未知错误 | Unknown error during connection
                _LOGGER.exception("Unknown error during connection: %s", err)
                errors["base"] = "unknown"

        # 显示输入表单 | Show input form
        return self.async_show_form(
            step_id="user",
            data_schema=vol.Schema(
                {
                    # 设备地址 - 必填 | Device address - required
                    vol.Required(CONF_HOST): str,
                    # WebSocket 端口 - 可选，默认 81 | WebSocket port - optional, default 81
                    vol.Optional(CONF_PORT, default=DEFAULT_WS_PORT): int,
                }
            ),
            errors=errors,
        )

    async def async_step_confirm_already_connected(
        self, user_input: dict[str, Any] | None = None
    ) -> FlowResult:
        """
        确认添加已连接到其他 HA 的设备
        Confirm adding a device that is already connected to another HA.

        当设备已被其他 HA 实例连接时，显示警告并让用户确认。
        Shows warning when device is already connected to another HA instance.
        """
        if user_input is not None:
            # 用户确认添加 | User confirmed to add
            _LOGGER.info(
                "User confirmed adding already-connected device: %s",
                self._device_name
            )
            return self.async_create_entry(
                title=self._device_name,
                data={
                    CONF_HOST: self._host,
                    CONF_PORT: self._port,
                    CONF_DEVICE_ID: self._device_id,
                    CONF_MODEL: self._model,
                    CONF_CONNECTION_TYPE: CONNECTION_TYPE_WIFI,
                    "mac_address": self._mac_address,
                },
            )

        # 显示警告确认表单 | Show warning confirmation form
        return self.async_show_form(
            step_id="confirm_already_connected",
            description_placeholders={
                "name": self._device_name,
                "host": self._host,
            },
        )

    async def async_step_zeroconf(
        self, discovery_info: zeroconf.ZeroconfServiceInfo
    ) -> FlowResult:
        """
        处理 mDNS 自动发现 (WiFi 设备)
        Handle zeroconf discovery.

        当 HA 发现一个新的 Seeed HA WiFi 设备时，这个函数会被调用。
        设备通过广播 _seeed_ha._tcp 服务被发现。

        参数 | Args:
            discovery_info: mDNS 发现的设备信息 | mDNS discovered device info

        返回 | Returns:
            FlowResult: 跳转到确认步骤 | Jump to confirm step
        """
        # 发现 WiFi 设备 | Discovered WiFi device
        _LOGGER.info("Discovered Seeed HA WiFi device: %s", discovery_info)

        # 从发现信息中提取设备数据 | Extract device data from discovery info
        host = discovery_info.host
        port = discovery_info.port or DEFAULT_WS_PORT
        properties = discovery_info.properties

        # 从 mDNS TXT 记录中获取设备信息
        # Get device info from mDNS TXT records
        # 优先使用 MAC 地址作为设备 ID（最可靠）
        # Prefer MAC address as device ID (most reliable)
        mac_address = properties.get("mac", "")
        if mac_address:
            # 使用 MAC 地址作为设备 ID（移除冒号并转大写）
            # Use MAC address as device ID (remove colons and uppercase)
            device_id = mac_address.replace(":", "").upper()
        else:
            # 回退到 id 属性或 IP 地址
            # Fallback to id property or IP address
            device_id = properties.get("id", host.replace(".", "_"))
        
        base_name = properties.get("name", f"Seeed HA ({host})")
        model = properties.get("model", "ESP32")
        
        # 生成带 MAC 后缀的显示名称
        # Generate display name with MAC suffix
        display_name = _generate_display_name(base_name, mac_address)

        # 设备信息 | Device info
        _LOGGER.info("Device ID: %s, Name: %s, Model: %s, MAC: %s", 
                    device_id, display_name, model, mac_address)

        # 设置唯一 ID | Set unique ID
        await self.async_set_unique_id(device_id)
        
        # 检查设备是否已配置（删除后应该可以重新发现）
        # Check if device is already configured (should be re-discoverable after deletion)
        # 不使用 updates 参数，这样删除后的设备可以被重新发现
        # Don't use updates parameter so deleted devices can be re-discovered
        self._abort_if_unique_id_configured()

        # 保存发现的设备信息 | Save discovered device info
        self._host = host
        self._port = port
        self._device_id = device_id
        self._device_name = display_name
        self._model = model
        self._mac_address = mac_address
        self._connection_type = CONNECTION_TYPE_WIFI

        # 设置通知中显示的设备名称 | Set device name shown in notification
        self.context["title_placeholders"] = {"name": display_name}

        # 跳转到确认步骤 | Jump to confirm step
        return await self.async_step_zeroconf_confirm()

    async def async_step_zeroconf_confirm(
        self, user_input: dict[str, Any] | None = None
    ) -> FlowResult:
        """
        用户确认添加自动发现的 WiFi 设备
        Handle user confirmation of discovered WiFi device.

        显示设备信息，让用户确认是否添加。
        Shows device info and asks user to confirm addition.

        参数 | Args:
            user_input: 用户确认后为空字典，取消为 None | Empty dict after confirm, None if cancelled

        返回 | Returns:
            FlowResult: 创建配置入口或显示确认表单 | Create entry or show confirm form
        """
        if user_input is not None:
            # 用户点击了确认，验证设备是否可达
            # User confirmed, verify device is reachable
            try:
                device_info = await self._async_get_device_info(self._host)
                if device_info is None:
                    # 设备不可达
                    # Device not reachable
                    _LOGGER.warning(
                        "Device %s not reachable when user tried to add",
                        self._host
                    )
                    return self.async_abort(reason="cannot_connect")
                
                if device_info.get("connected", False):
                    # 设备已被其他 HA 连接，跳转到警告确认步骤
                    # Device already connected, go to warning confirm step
                    _LOGGER.warning(
                        "Discovered device %s is already connected to another HA",
                        self._host
                    )
                    return await self.async_step_confirm_already_connected()
            except Exception as err:
                # 连接失败，设备可能已离线
                # Connection failed, device may be offline
                _LOGGER.warning("Cannot connect to device %s: %s", self._host, err)
                return self.async_abort(reason="cannot_connect")

            # 创建配置入口 | Create config entry
            _LOGGER.info("User confirmed adding WiFi device: %s", self._device_name)

            return self.async_create_entry(
                title=self._device_name or f"Seeed HA ({self._host})",
                data={
                    CONF_HOST: self._host,
                    CONF_PORT: self._port,
                    CONF_DEVICE_ID: self._device_id,
                    CONF_MODEL: self._model,
                    CONF_CONNECTION_TYPE: CONNECTION_TYPE_WIFI,
                    "mac_address": self._mac_address,
                },
            )

        # 显示确认表单 | Show confirm form
        return self.async_show_form(
            step_id="zeroconf_confirm",
            description_placeholders={
                "name": self._device_name,
                "host": self._host,
                "model": self._model,
            },
        )

    # =========================================================================
    # BLE 设备发现流程 | BLE Device Discovery Flow
    # =========================================================================

    async def async_step_bluetooth(
        self, discovery_info: BluetoothServiceInfoBleak
    ) -> FlowResult:
        """
        处理蓝牙自动发现 (BLE 设备)
        Handle Bluetooth discovery.

        当 HA 发现一个新的 Seeed HA BLE 设备时，这个函数会被调用。
        设备通过广播 BTHome 格式的数据被发现。

        参数 | Args:
            discovery_info: 蓝牙发现的设备信息 | Bluetooth discovered device info

        返回 | Returns:
            FlowResult: 跳转到确认步骤 | Jump to confirm step
        """
        _LOGGER.info("Discovered Seeed HA BLE device: %s (%s)", 
                     discovery_info.name, discovery_info.address)

        # 检查是否是有效的 Seeed/BTHome 设备 | Check if valid Seeed/BTHome device
        if not is_seeed_ble_device(discovery_info):
            _LOGGER.debug("Not a valid Seeed BLE device")
            return self.async_abort(reason="not_supported")

        # 解析 BLE 广播数据 | Parse BLE advertisement data
        device = parse_ble_advertisement(discovery_info)
        if device is None:
            _LOGGER.debug("Cannot parse BLE advertisement data")
            return self.async_abort(reason="not_supported")

        # 使用 BLE 地址作为唯一 ID | Use BLE address as unique ID
        device_id = f"ble_{discovery_info.address.replace(':', '_').lower()}"

        # 设置唯一 ID | Set unique ID
        await self.async_set_unique_id(device_id)
        
        # 如果设备已配置则中止 | Abort if device already configured
        self._abort_if_unique_id_configured()

        # 保存发现的设备信息 | Save discovered device info
        self._ble_address = discovery_info.address
        self._device_id = device_id
        self._device_name = device.name
        self._model = "XIAO BLE"  # 默认型号 | Default model
        self._connection_type = CONNECTION_TYPE_BLE

        # 检查是否支持控制服务 | Check if control service is supported
        # 只有在广播中明确包含控制服务 UUID 的设备才启用控制
        # Only enable control if device explicitly advertises control service UUID
        # 纯传感器设备（如 ButtonBLE、TemperatureBLE）不会广播此 UUID
        # Pure sensor devices (like ButtonBLE, TemperatureBLE) don't advertise this UUID
        self._ble_control = False
        if discovery_info.service_uuids:
            for uuid in discovery_info.service_uuids:
                if SEEED_CONTROL_SERVICE_UUID.lower() in uuid.lower():
                    self._ble_control = True
                    _LOGGER.info("BLE device supports control service: %s", self._ble_address)
                    break
        
        if not self._ble_control:
            _LOGGER.info("BLE device supports sensor only: %s", self._ble_address)

        # 保存传感器信息用于显示 | Save sensor info for display
        self._ble_sensors = [
            f"{s.name}: {s.value} {s.unit or ''}" for s in device.sensors
        ]

        # 如果支持控制，根据二进制传感器生成开关配置
        # If control is supported, generate switch configs based on binary sensors
        switch_configs = []
        if self._ble_control:
            binary_sensors = [s for s in device.sensors if s.device_class in [None, "power", "opening"]]
            if binary_sensors:
                # 默认开关名称 | Default switch names
                switch_names = ["Click", "Double Click", "Long Press"]
                for i, sensor in enumerate(binary_sensors):
                    name = switch_names[i] if i < len(switch_names) else f"Switch {i+1}"
                    switch_configs.append({
                        "index": i,
                        "name": name,
                        "id": f"switch_{i}",
                    })
                _LOGGER.info("Generated %d switch configs", len(switch_configs))
        
        self._switch_configs = switch_configs

        # 设置通知中显示的设备名称 | Set device name shown in notification
        self.context["title_placeholders"] = {"name": device.name}

        # 跳转到确认步骤 | Jump to confirm step
        return await self.async_step_bluetooth_confirm()

    async def async_step_bluetooth_confirm(
        self, user_input: dict[str, Any] | None = None
    ) -> FlowResult:
        """
        用户确认添加自动发现的 BLE 设备
        Handle user confirmation of discovered BLE device.

        显示设备信息和当前传感器数据，让用户确认是否添加。
        Shows device info and current sensor data, asks user to confirm addition.

        参数 | Args:
            user_input: 用户确认后为空字典，取消为 None | Empty dict after confirm, None if cancelled

        返回 | Returns:
            FlowResult: 创建配置入口或显示确认表单 | Create entry or show confirm form
        """
        if user_input is not None:
            # 用户点击了确认，创建配置入口 | User confirmed, create config entry
            _LOGGER.info("User confirmed adding BLE device: %s (%s), control=%s", 
                         self._device_name, self._ble_address, self._ble_control)

            entry_data = {
                CONF_DEVICE_ID: self._device_id,
                CONF_BLE_ADDRESS: self._ble_address,
                CONF_MODEL: self._model,
                CONF_CONNECTION_TYPE: CONNECTION_TYPE_BLE,
                CONF_BLE_CONTROL: self._ble_control,
            }
            
            # 如果有开关配置，保存它 | If there are switch configs, save them
            if hasattr(self, '_switch_configs') and self._switch_configs:
                entry_data["switch_configs"] = self._switch_configs
                _LOGGER.info("Saving switch configs: %s", self._switch_configs)
            
            return self.async_create_entry(
                title=self._device_name or f"Seeed BLE ({self._ble_address})",
                data=entry_data,
            )

        # 格式化传感器信息用于显示 | Format sensor info for display
        sensors_str = ", ".join(self._ble_sensors) if self._ble_sensors else "None"
        control_str = "Yes (supports switch control)" if self._ble_control else "No (sensor only)"

        # 显示确认表单 | Show confirm form
        return self.async_show_form(
            step_id="bluetooth_confirm",
            description_placeholders={
                "name": self._device_name,
                "address": self._ble_address,
                "model": self._model,
                "sensors": sensors_str,
                "control": control_str,
            },
        )

    # =========================================================================
    # 辅助方法 | Helper Methods
    # =========================================================================

    async def _async_get_device_info(self, host: str) -> dict[str, Any] | None:
        """
        通过 HTTP 获取 WiFi 设备信息
        Get WiFi device info via HTTP.

        ESP32 设备在 /info 端点提供 JSON 格式的设备信息。
        ESP32 device provides JSON device info at /info endpoint.

        参数 | Args:
            host: 设备 IP 地址 | Device IP address

        返回 | Returns:
            dict: 设备信息字典，失败时返回 None | Device info dict, None on failure
        """
        session = async_get_clientsession(self.hass)
        url = f"http://{host}:{DEFAULT_HTTP_PORT}/info"

        # 请求设备信息 | Request device info
        _LOGGER.debug("Requesting device info: %s", url)

        try:
            async with asyncio.timeout(10):
                async with session.get(url) as response:
                    if response.status == 200:
                        data = await response.json()
                        _LOGGER.debug("Device info: %s", data)
                        return data
                    else:
                        # 设备返回错误状态码 | Device returned error status
                        _LOGGER.warning("Device returned error status: %s", response.status)
                        return None
        except aiohttp.ClientError as err:
            # HTTP 请求失败 | HTTP request failed
            _LOGGER.warning("HTTP request failed: %s", err)
            return None
        except asyncio.TimeoutError:
            # HTTP 请求超时 | HTTP request timeout
            _LOGGER.warning("HTTP request timeout")
            raise


# =============================================================================
# 选项配置流程 | Options Flow
# =============================================================================

# BLE 设备最大订阅实体数 | Max subscribed entities for BLE device
BLE_MAX_SUBSCRIBED_ENTITIES = 16


class SeeedHAOptionsFlow(config_entries.OptionsFlow):
    """
    Seeed HA Discovery 选项配置流程
    Handle options flow for Seeed HA Discovery.

    让用户选择要下发到设备的 Home Assistant 实体。
    Allows users to select HA entities to push to the device.
    """

    # 注意：不需要 __init__ 方法，父类 OptionsFlow 会自动设置 self.config_entry
    # Note: No __init__ needed, parent OptionsFlow automatically sets self.config_entry

    def _ir_manager(self) -> Any | None:
        """Return the IR manager attached to this config entry."""
        entry_data = self.hass.data.get(DOMAIN, {}).get(self.config_entry.entry_id)
        if not isinstance(entry_data, dict):
            return None
        return entry_data.get("ir_manager")

    @staticmethod
    def _select(options: list[dict[str, str]]) -> selector.SelectSelector:
        """Build one dropdown selector from value and label pairs."""
        return selector.SelectSelector(
            selector.SelectSelectorConfig(
                options=options,
                mode=selector.SelectSelectorMode.DROPDOWN,
            )
        )

    @staticmethod
    def _appliance_options(
        snapshot: dict[str, Any],
        *,
        include_factory: bool = True,
        learning_only: bool = False,
    ) -> list[dict[str, str]]:
        """Return configured appliances as dropdown options."""
        options = []
        for appliance in snapshot["appliances"]:
            if not include_factory and appliance.get("factory"):
                continue
            if learning_only and appliance.get("source") != "learning":
                continue
            options.append({"value": appliance["id"], "label": appliance["name"]})
        return options

    @staticmethod
    def _command_options(
        snapshot: dict[str, Any],
        *,
        learned_only: bool = False,
        learned_source_only: bool = False,
        learning_only: bool = False,
    ) -> list[dict[str, str]]:
        """Return appliance commands as dropdown options."""
        options = []
        for appliance in snapshot["appliances"]:
            for command in appliance["commands"]:
                if learned_only and not command["learned"]:
                    continue
                if learned_source_only and command["source"] != "learned":
                    continue
                if learning_only and command["source"] == "builtin":
                    continue
                options.append(
                    {
                        "value": f"{appliance['id']}::{command['id']}",
                        "label": f"{appliance['name']} · {command['name']}",
                    }
                )
        return options

    @staticmethod
    def _command_from_value(
        snapshot: dict[str, Any], value: str
    ) -> tuple[str, str, str]:
        """Resolve one dropdown value into appliance, command, and name."""
        appliance_id, command_id = value.split("::", 1)
        for appliance in snapshot["appliances"]:
            if appliance["id"] != appliance_id:
                continue
            for command in appliance["commands"]:
                if command["id"] == command_id:
                    return appliance_id, command_id, command["name"]
        raise HomeAssistantError("Infrared command is no longer available")

    def _ble_proxy_runtime(self) -> tuple[Any | None, str | None]:
        """Return runtime device and normalized Bluetooth scanner source ID."""
        entry_data = self.hass.data.get(DOMAIN, {}).get(self.config_entry.entry_id)
        if not isinstance(entry_data, dict):
            return None, None
        return entry_data.get("device"), entry_data.get("ble_proxy_source")

    async def _async_delayed_reload(self, entry_id: str) -> None:
        """Reload the config entry after the T3 node finishes rebooting."""
        await asyncio.sleep(8.0)
        await self.hass.config_entries.async_reload(entry_id)

    async def _async_apply_targets(
        self,
        targets: list[dict[str, str]],
        *,
        step_id: str,
        data_schema: vol.Schema,
        description_placeholders: dict[str, str] | None = None,
    ) -> FlowResult:
        """Persist tracked targets to T3 and schedule an entry reload."""
        host = self.config_entry.data.get(CONF_HOST, "")
        session = async_get_clientsession(self.hass)
        try:
            await async_save_targets(session, host, targets)
        except Exception as err:
            _LOGGER.warning("Failed to save BLE tracked targets to %s: %s", host, err)
            return self.async_show_form(
                step_id=step_id,
                data_schema=data_schema,
                errors={"base": "cannot_connect"},
                description_placeholders=description_placeholders,
            )

        self.hass.async_create_task(
            self._async_delayed_reload(self.config_entry.entry_id)
        )
        return self.async_create_entry(
            title="",
            data=dict(self.config_entry.options),
        )

    async def _async_get_nearby_rows(self) -> list[dict[str, Any]]:
        """Collect nearby BLE advertisements from HA Bluetooth or fallback HTTP scan."""
        _, source = self._ble_proxy_runtime()
        rows: list[dict[str, Any]] = []
        if source:
            try:
                infos = async_discovered_service_info(self.hass, connectable=False)
                rows = build_nearby_rows(infos, source)
            except Exception as err:
                _LOGGER.debug("HA Bluetooth cache lookup skipped: %s", err)

        if not rows:
            host = self.config_entry.data.get(CONF_HOST, "")
            if host:
                try:
                    rows = await async_fetch_firmware_scan(
                        async_get_clientsession(self.hass), host
                    )
                except Exception as err:
                    _LOGGER.debug("T3 HTTP scan fallback skipped: %s", err)
        return rows

    async def _async_current_targets(self) -> list[dict[str, str]]:
        """Fetch tracked targets from the connected T3 node."""
        host = self.config_entry.data.get(CONF_HOST, "")
        if not host:
            return []
        try:
            return await async_fetch_targets(async_get_clientsession(self.hass), host)
        except Exception as err:
            _LOGGER.debug("Failed to load tracked targets from %s: %s", host, err)
            return []

    async def async_step_init(
        self, user_input: dict[str, Any] | None = None
    ) -> FlowResult:
        """
        显示实体选择界面
        Show entity selection interface.

        让用户选择要订阅并推送到 Arduino 设备的 HA 实体。
        Allows users to select HA entities to subscribe and push to Arduino device.
        """
        connection_type = self.config_entry.data.get(
            CONF_CONNECTION_TYPE, CONNECTION_TYPE_WIFI
        )

        # 根据连接类型选择不同的配置流程
        # Choose different config flow based on connection type
        if connection_type == CONNECTION_TYPE_BLE:
            return await self.async_step_ble_entities(user_input)
        proxy_device, _ = self._ble_proxy_runtime()
        if proxy_device is not None and proxy_device.device_info.get("ble_proxy"):
            return await self.async_step_ble_proxy()
        if self._ir_manager() is not None:
            return await self.async_step_ir()
        return await self.async_step_wifi_entities(user_input)

    async def async_step_ble_proxy(
        self, user_input: dict[str, Any] | None = None
    ) -> FlowResult:
        """Show BLE proxy management menu inside integration options."""
        proxy_device, _ = self._ble_proxy_runtime()
        if proxy_device is None or not proxy_device.device_info.get("ble_proxy"):
            return self.async_abort(reason="ble_proxy_not_available")

        if not firmware_supports_tracking(proxy_device.device_info):
            return self.async_show_menu(
                step_id="ble_proxy",
                menu_options=["ble_nearby", "ble_update_firmware", "wifi_entities"],
                description_placeholders={
                    "device_name": self.config_entry.title,
                    "tracked_count": "0",
                    "max_tracked": str(MAX_TRACKED),
                    "tracked_list": "v2.1.0+",
                },
            )

        targets = await self._async_current_targets()
        tracked_list = (
            "\n".join(f"- **{t['label']}** → `{t['id']}`" for t in targets)
            if targets
            else "None"
        )
        menu_options = ["ble_nearby", "ble_track_nearby", "ble_track_manual"]
        if targets:
            menu_options.append("ble_untrack")
        menu_options.append("wifi_entities")

        return self.async_show_menu(
            step_id="ble_proxy",
            menu_options=menu_options,
            description_placeholders={
                "device_name": self.config_entry.title,
                "tracked_count": str(len(targets)),
                "max_tracked": str(MAX_TRACKED),
                "tracked_list": tracked_list,
            },
        )

    async def async_step_ble_update_firmware(
        self, user_input: dict[str, Any] | None = None
    ) -> FlowResult:
        """Inform user that T3 firmware >= 2.1.0 is required for HA-side tracking."""
        if user_input is not None:
            return await self.async_step_ble_proxy()
        proxy_device, _ = self._ble_proxy_runtime()
        current_ver = (
            str(proxy_device.device_info.get("version", "unknown"))
            if proxy_device is not None
            else "unknown"
        )
        return self.async_show_form(
            step_id="ble_update_firmware",
            data_schema=vol.Schema({}),
            description_placeholders={
                "device_name": self.config_entry.title,
                "current_version": current_ver,
            },
        )

    async def async_step_ble_nearby(
        self, user_input: dict[str, Any] | None = None
    ) -> FlowResult:
        """Display nearby BLE devices discovered via this proxy node."""
        if user_input is not None:
            return await self.async_step_ble_proxy()

        rows = await self._async_get_nearby_rows()
        return self.async_show_form(
            step_id="ble_nearby",
            data_schema=vol.Schema({}),
            description_placeholders={
                "device_name": self.config_entry.title,
                "count": str(len(rows)),
                "table": format_nearby_markdown(rows),
            },
        )

    async def async_step_ble_track_nearby(
        self, user_input: dict[str, Any] | None = None
    ) -> FlowResult:
        """Select a nearby BLE device from the live scanner list to track."""
        proxy_device, _ = self._ble_proxy_runtime()
        if proxy_device is None or not firmware_supports_tracking(
            proxy_device.device_info
        ):
            return await self.async_step_ble_update_firmware()

        targets = await self._async_current_targets()
        if len(targets) >= MAX_TRACKED:
            return self.async_abort(reason="ble_tracking_full")

        rows = await self._async_get_nearby_rows()
        if not rows:
            return self.async_abort(reason="no_nearby_ble_devices")

        row_map = {r["track_id"]: r for r in rows}
        options = [
            {
                "value": r["track_id"],
                "label": (
                    f"{r['name'] or ('iBeacon' if r['ibeacon'] else 'BLE')} · "
                    f"{r['ibeacon'] or r['address']} · {r['rssi']} dBm"
                ),
            }
            for r in rows
        ]
        schema = vol.Schema(
            {
                vol.Required("target"): self._select(options),
                vol.Optional("label", default=""): selector.TextSelector(),
            }
        )

        errors: dict[str, str] = {}
        if user_input is not None:
            selected_id = str(user_input.get("target", "")).strip()
            row = row_map.get(selected_id)
            norm_id = normalize_target_id(selected_id)
            raw_label = str(user_input.get("label", ""))
            final_label = (
                sanitize_label(raw_label)
                if raw_label.strip()
                else (row["suggest"] if row else "")
            )
            if not norm_id:
                errors["target"] = "invalid_device_id"
            elif not final_label:
                errors["label"] = "invalid_label"
            elif any(t["label"] == final_label for t in targets):
                errors["label"] = "duplicate_label"
            elif len(targets) >= MAX_TRACKED:
                errors["base"] = "tracking_full"
            else:
                return await self._async_apply_targets(
                    [*targets, {"label": final_label, "id": norm_id}],
                    step_id="ble_track_nearby",
                    data_schema=schema,
                )

        return self.async_show_form(
            step_id="ble_track_nearby",
            data_schema=schema,
            errors=errors,
        )

    async def async_step_ble_track_manual(
        self, user_input: dict[str, Any] | None = None
    ) -> FlowResult:
        """Manually enter a label and MAC / iBeacon UUID / 32-hex IRK to track."""
        proxy_device, _ = self._ble_proxy_runtime()
        if proxy_device is None or not firmware_supports_tracking(
            proxy_device.device_info
        ):
            return await self.async_step_ble_update_firmware()

        targets = await self._async_current_targets()
        if len(targets) >= MAX_TRACKED:
            return self.async_abort(reason="ble_tracking_full")

        schema = vol.Schema(
            {
                vol.Required("label"): selector.TextSelector(),
                vol.Required("device_id"): selector.TextSelector(),
            }
        )
        errors: dict[str, str] = {}

        if user_input is not None:
            label = sanitize_label(str(user_input.get("label", "")))
            norm_id = normalize_target_id(str(user_input.get("device_id", "")))
            if not label:
                errors["label"] = "invalid_label"
            if not norm_id:
                errors["device_id"] = "invalid_device_id"
            if not errors and any(t["label"] == label for t in targets):
                errors["label"] = "duplicate_label"
            if not errors and len(targets) >= MAX_TRACKED:
                errors["base"] = "tracking_full"
            if not errors and norm_id is not None:
                return await self._async_apply_targets(
                    [*targets, {"label": label, "id": norm_id}],
                    step_id="ble_track_manual",
                    data_schema=schema,
                )

        return self.async_show_form(
            step_id="ble_track_manual",
            data_schema=schema,
            errors=errors,
        )

    async def async_step_ble_untrack(
        self, user_input: dict[str, Any] | None = None
    ) -> FlowResult:
        """Select tracked targets to remove from the T3 node."""
        targets = await self._async_current_targets()
        if not targets:
            return await self.async_step_ble_proxy()

        options = [
            {"value": t["label"], "label": f"{t['label']} → {t['id']}"}
            for t in targets
        ]
        schema = vol.Schema(
            {
                vol.Required("remove_labels", default=[]): selector.SelectSelector(
                    selector.SelectSelectorConfig(
                        options=options,
                        multiple=True,
                        mode=selector.SelectSelectorMode.LIST,
                    )
                )
            }
        )

        if user_input is not None:
            to_remove = set(user_input.get("remove_labels", []))
            if not to_remove:
                return await self.async_step_ble_proxy()
            remaining = [t for t in targets if t["label"] not in to_remove]
            return await self._async_apply_targets(
                remaining,
                step_id="ble_untrack",
                data_schema=schema,
            )

        return self.async_show_form(
            step_id="ble_untrack",
            data_schema=schema,
        )

    async def async_step_ir(
        self, user_input: dict[str, Any] | None = None
    ) -> FlowResult:
        """Show IR Mate management inside the existing integration options."""
        manager = self._ir_manager()
        if manager is None:
            return self.async_abort(reason="ir_not_available")

        snapshot = await manager.async_snapshot(refresh_status=True)
        appliance_count = len(snapshot["appliances"])
        learned_count = sum(
            command["source"] == "learned"
            for appliance in snapshot["appliances"]
            for command in appliance["commands"]
        )
        menu_options = ["ir_add_appliance"]
        if self._appliance_options(snapshot, include_factory=False):
            menu_options.append("ir_delete_appliance")
        if self._command_options(snapshot, learning_only=True):
            menu_options.append("ir_learn_command")
        if self._appliance_options(snapshot, learning_only=True):
            menu_options.append("ir_learn_new_command")
        if self._command_options(snapshot, learned_only=True):
            menu_options.append("ir_test_command")
        if self._command_options(snapshot, learned_source_only=True):
            menu_options.append("ir_delete_command")
        menu_options.extend(["ir_touch_bindings", "wifi_entities"])

        return self.async_show_menu(
            step_id="ir",
            menu_options=menu_options,
            description_placeholders={
                "device_name": self.config_entry.title,
                "appliance_count": str(appliance_count),
                "learned_count": str(learned_count),
                "revision": str(snapshot["revision"]),
                "device_revision": str(snapshot["device_revision"]),
            },
        )

    async def async_step_ir_add_appliance(
        self, user_input: dict[str, Any] | None = None
    ) -> FlowResult:
        """Add one brand profile to the current IR Mate."""
        manager = self._ir_manager()
        if manager is None:
            return self.async_abort(reason="ir_not_available")
        snapshot = await manager.async_snapshot()
        profile_options = [
            {
                "value": profile["id"],
                "label": f"{profile['brand']} · {profile['model']}",
            }
            for profile in snapshot["profiles"]["profiles"]
        ]
        # Sort by brand then model so the long catalog is easy to scan.
        # 按品牌再按型号排序，便于在长目录里定位。
        profile_options.sort(key=lambda option: option["label"].lower())
        errors: dict[str, str] = {}
        if user_input is not None:
            try:
                await manager.async_create_appliance(
                    user_input["profile_id"], user_input["name"]
                )
                return await self.async_step_ir()
            except (HomeAssistantError, ValueError) as err:
                _LOGGER.warning("IR appliance creation failed: %s", err)
                errors["base"] = "ir_operation_failed"

        return self.async_show_form(
            step_id="ir_add_appliance",
            data_schema=vol.Schema(
                {
                    vol.Required("profile_id"): self._select(profile_options),
                    vol.Required("name"): str,
                }
            ),
            errors=errors,
        )

    async def async_step_ir_delete_appliance(
        self, user_input: dict[str, Any] | None = None
    ) -> FlowResult:
        """Delete one user-created IR appliance."""
        manager = self._ir_manager()
        if manager is None:
            return self.async_abort(reason="ir_not_available")
        snapshot = await manager.async_snapshot()
        appliance_options = self._appliance_options(
            snapshot, include_factory=False
        )
        if not appliance_options:
            return await self.async_step_ir()
        errors: dict[str, str] = {}
        if user_input is not None:
            try:
                await manager.async_delete_appliance(user_input["appliance_id"])
                return await self.async_step_ir()
            except (HomeAssistantError, ValueError) as err:
                _LOGGER.warning("IR appliance deletion failed: %s", err)
                errors["base"] = "ir_operation_failed"

        return self.async_show_form(
            step_id="ir_delete_appliance",
            data_schema=vol.Schema(
                {
                    vol.Required("appliance_id"): self._select(appliance_options),
                }
            ),
            errors=errors,
        )

    async def async_step_ir_learn_command(
        self, user_input: dict[str, Any] | None = None
    ) -> FlowResult:
        """Learn or replace one command slot."""
        manager = self._ir_manager()
        if manager is None:
            return self.async_abort(reason="ir_not_available")
        snapshot = await manager.async_snapshot()
        command_options = self._command_options(snapshot, learning_only=True)
        if not command_options:
            return await self.async_step_ir()
        errors: dict[str, str] = {}
        if user_input is not None:
            try:
                appliance_id, command_id, command_name = self._command_from_value(
                    snapshot, user_input["command"]
                )
                await manager.async_learn_command(
                    appliance_id, command_id, command_name
                )
                return await self.async_step_ir()
            except (HomeAssistantError, RuntimeError, TimeoutError, ValueError) as err:
                _LOGGER.warning("IR command learning failed: %s", err)
                errors["base"] = "ir_learning_failed"

        return self.async_show_form(
            step_id="ir_learn_command",
            data_schema=vol.Schema(
                {vol.Required("command"): self._select(command_options)}
            ),
            errors=errors,
        )

    async def async_step_ir_learn_new_command(
        self, user_input: dict[str, Any] | None = None
    ) -> FlowResult:
        """Create and learn one custom command."""
        manager = self._ir_manager()
        if manager is None:
            return self.async_abort(reason="ir_not_available")
        snapshot = await manager.async_snapshot()
        appliance_options = self._appliance_options(snapshot, learning_only=True)
        if not appliance_options:
            return await self.async_step_ir()
        errors: dict[str, str] = {}
        if user_input is not None:
            try:
                await manager.async_learn_command(
                    user_input["appliance_id"],
                    None,
                    user_input["command_name"],
                )
                return await self.async_step_ir()
            except (HomeAssistantError, RuntimeError, TimeoutError, ValueError) as err:
                _LOGGER.warning("Custom IR command learning failed: %s", err)
                errors["base"] = "ir_learning_failed"

        return self.async_show_form(
            step_id="ir_learn_new_command",
            data_schema=vol.Schema(
                {
                    vol.Required("appliance_id"): self._select(appliance_options),
                    vol.Required("command_name"): str,
                }
            ),
            errors=errors,
        )

    async def async_step_ir_test_command(
        self, user_input: dict[str, Any] | None = None
    ) -> FlowResult:
        """Transmit one available command for testing."""
        manager = self._ir_manager()
        if manager is None:
            return self.async_abort(reason="ir_not_available")
        snapshot = await manager.async_snapshot()
        command_options = self._command_options(snapshot, learned_only=True)
        if not command_options:
            return await self.async_step_ir()
        errors: dict[str, str] = {}
        if user_input is not None:
            try:
                appliance_id, command_id, _name = self._command_from_value(
                    snapshot, user_input["command"]
                )
                await manager.async_test_command(appliance_id, command_id)
                return await self.async_step_ir()
            except (HomeAssistantError, RuntimeError, TimeoutError, ValueError) as err:
                _LOGGER.warning("IR command test failed: %s", err)
                errors["base"] = "ir_operation_failed"

        return self.async_show_form(
            step_id="ir_test_command",
            data_schema=vol.Schema(
                {vol.Required("command"): self._select(command_options)}
            ),
            errors=errors,
        )

    async def async_step_ir_delete_command(
        self, user_input: dict[str, Any] | None = None
    ) -> FlowResult:
        """Delete one learned command."""
        manager = self._ir_manager()
        if manager is None:
            return self.async_abort(reason="ir_not_available")
        snapshot = await manager.async_snapshot()
        command_options = self._command_options(
            snapshot, learned_source_only=True
        )
        if not command_options:
            return await self.async_step_ir()
        errors: dict[str, str] = {}
        if user_input is not None:
            try:
                appliance_id, command_id, _name = self._command_from_value(
                    snapshot, user_input["command"]
                )
                await manager.async_delete_command(appliance_id, command_id)
                return await self.async_step_ir()
            except (HomeAssistantError, ValueError) as err:
                _LOGGER.warning("IR command deletion failed: %s", err)
                errors["base"] = "ir_operation_failed"

        return self.async_show_form(
            step_id="ir_delete_command",
            data_schema=vol.Schema(
                {vol.Required("command"): self._select(command_options)}
            ),
            errors=errors,
        )

    async def async_step_ir_touch_bindings(
        self, user_input: dict[str, Any] | None = None
    ) -> FlowResult:
        """Configure and synchronize the four offline touch gestures."""
        manager = self._ir_manager()
        if manager is None:
            return self.async_abort(reason="ir_not_available")
        snapshot = await manager.async_snapshot()
        command_options = [
            {"value": "none", "label": "—"},
            *self._command_options(snapshot, learned_only=True),
        ]
        errors: dict[str, str] = {}
        if user_input is not None:
            try:
                bindings: dict[str, dict[str, str] | None] = {}
                for gesture in ("single", "double", "triple", "quadruple"):
                    value = user_input[gesture]
                    if value == "none":
                        bindings[gesture] = None
                        continue
                    appliance_id, command_id, _name = self._command_from_value(
                        snapshot, value
                    )
                    bindings[gesture] = {
                        "appliance_id": appliance_id,
                        "command_id": command_id,
                    }
                await manager.async_save_bindings(bindings)
                return await self.async_step_ir()
            except (HomeAssistantError, RuntimeError, TimeoutError, ValueError) as err:
                _LOGGER.warning("IR touch binding synchronization failed: %s", err)
                errors["base"] = "ir_operation_failed"

        defaults = {}
        for gesture in ("single", "double", "triple", "quadruple"):
            binding = snapshot["bindings"].get(gesture)
            defaults[gesture] = (
                f"{binding['appliance_id']}::{binding['command_id']}"
                if binding
                else "none"
            )
        return self.async_show_form(
            step_id="ir_touch_bindings",
            data_schema=vol.Schema(
                {
                    vol.Required(gesture, default=defaults[gesture]): self._select(
                        command_options
                    )
                    for gesture in ("single", "double", "triple", "quadruple")
                }
            ),
            errors=errors,
        )

    async def async_step_wifi_entities(
        self, user_input: dict[str, Any] | None = None
    ) -> FlowResult:
        """
        WiFi 设备的实体选择界面
        Entity selection interface for WiFi devices.
        """
        if user_input is not None:
            # 用户保存了选择 | User saved selection
            _LOGGER.info(
                "User selected entities to subscribe (WiFi): %s",
                user_input.get(CONF_SUBSCRIBED_ENTITIES, [])
            )
            return self.async_create_entry(
                title="",
                data={
                    CONF_SUBSCRIBED_ENTITIES: user_input.get(CONF_SUBSCRIBED_ENTITIES, [])
                },
            )

        # 获取当前已选择的实体 | Get currently selected entities
        current_entities = self.config_entry.options.get(CONF_SUBSCRIBED_ENTITIES, [])

        # 显示实体选择表单 | Show entity selection form
        return self.async_show_form(
            step_id="wifi_entities",
            data_schema=vol.Schema(
                {
                    vol.Optional(
                        CONF_SUBSCRIBED_ENTITIES,
                        default=current_entities,
                    ): selector.EntitySelector(
                        selector.EntitySelectorConfig(
                            # 允许选择多个实体 | Allow multiple selection
                            multiple=True,
                            # 可以选择的实体域 | Allowed entity domains
                            domain=[
                                "sensor",
                                "binary_sensor",
                                "switch",
                                "light",
                                "cover",
                                "media_player",
                                "climate",
                                "weather",
                            ],
                        )
                    ),
                }
            ),
            description_placeholders={
                "device_name": self.config_entry.title,
            },
        )

    async def async_step_ble_entities(
        self, user_input: dict[str, Any] | None = None
    ) -> FlowResult:
        """
        BLE 设备的实体选择界面
        Entity selection interface for BLE devices.
        
        BLE 设备需要按索引配置实体，最多支持 16 个。
        BLE devices need entities configured by index, up to 16.
        """
        # 注意：不再严格检查 CONF_BLE_CONTROL，因为 128 位 UUID 可能在发现时未被检测到
        # 如果设备实际不支持，推送会静默失败，不会影响其他功能
        # Note: No longer strictly checking CONF_BLE_CONTROL as 128-bit UUID may not be detected during discovery
        # If device doesn't actually support it, push will fail silently without affecting other features
        _LOGGER.debug(
            "BLE entity config for %s, control flag: %s",
            self.config_entry.title,
            self.config_entry.data.get(CONF_BLE_CONTROL, "not set")
        )

        if user_input is not None:
            # 将选择的实体列表转换为索引映射
            # Convert selected entity list to index mapping
            entities = user_input.get(CONF_BLE_SUBSCRIBED_ENTITIES, [])
            entity_map = {}
            for i, entity_id in enumerate(entities[:BLE_MAX_SUBSCRIBED_ENTITIES]):
                if entity_id:  # 跳过空值 | Skip empty values
                    entity_map[str(i)] = entity_id

            _LOGGER.info(
                "User selected entities to subscribe (BLE): %s",
                entity_map
            )

            # 同时更新 data 和 options
            # Update both data and options
            # 注意：BLE 订阅实体存储在 data 中，因为需要在设备管理器初始化时使用
            # Note: BLE subscribed entities stored in data because needed at manager init
            new_data = dict(self.config_entry.data)
            new_data[CONF_BLE_SUBSCRIBED_ENTITIES] = entity_map
            # 如果用户配置了实体，说明设备应该支持控制
            # If user configured entities, device should support control
            if entity_map:
                new_data[CONF_BLE_CONTROL] = True
            self.hass.config_entries.async_update_entry(
                self.config_entry,
                data=new_data,
            )

            # 更新 data 后需要手动触发重载，因为 options 监听器不会响应 data 变化
            # After updating data, need to manually trigger reload since options listener doesn't respond to data changes
            entry_id = self.config_entry.entry_id
            _LOGGER.info("Scheduling delayed reload for BLE entry %s after entity config", entry_id)
            
            async def delayed_reload():
                """延迟重载以避免中断正在进行的操作"""
                _LOGGER.info("Waiting 3s before reload to ensure config is persisted...")
                await asyncio.sleep(3.0)  # Wait for config persistence and old instance cleanup
                _LOGGER.info("Now reloading entry %s", entry_id)
                await self.hass.config_entries.async_reload(entry_id)
            
            self.hass.async_create_task(delayed_reload())

            return self.async_create_entry(
                title="",
                data={
                    CONF_BLE_SUBSCRIBED_ENTITIES: entity_map,
                },
            )

        # 获取当前已选择的实体 | Get currently selected entities
        current_map = self.config_entry.data.get(CONF_BLE_SUBSCRIBED_ENTITIES, {})
        # 转换为列表格式（按索引排序） | Convert to list format (sorted by index)
        current_entities = []
        for i in range(BLE_MAX_SUBSCRIBED_ENTITIES):
            entity_id = current_map.get(str(i), "")
            if entity_id:
                current_entities.append(entity_id)

        # 显示实体选择表单 | Show entity selection form
        return self.async_show_form(
            step_id="ble_entities",
            data_schema=vol.Schema(
                {
                    vol.Optional(
                        CONF_BLE_SUBSCRIBED_ENTITIES,
                        default=current_entities,
                    ): selector.EntitySelector(
                        selector.EntitySelectorConfig(
                            # 允许选择多个实体 | Allow multiple selection
                            multiple=True,
                            # 可以选择的实体域 | Allowed entity domains
                            domain=["sensor", "binary_sensor", "switch", "light", "climate", "weather"],
                        )
                    ),
                }
            ),
            description_placeholders={
                "device_name": self.config_entry.title,
                "max_entities": str(BLE_MAX_SUBSCRIBED_ENTITIES),
            },
        )
