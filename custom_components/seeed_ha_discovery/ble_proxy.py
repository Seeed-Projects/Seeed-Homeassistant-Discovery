"""Native Home Assistant remote Bluetooth scanner for Seeed Wi-Fi BLE proxy nodes."""

from __future__ import annotations

import inspect
import logging
import re
from typing import TYPE_CHECKING, Any, Callable

from .const import CONF_DEVICE_ID, DOMAIN

if TYPE_CHECKING:
    from homeassistant.config_entries import ConfigEntry
    from homeassistant.core import HomeAssistant

    from .device import SeeedHADevice

_LOGGER = logging.getLogger(__name__)
_MAC_PATTERN = re.compile(r"^([0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}$")
_HEX12_PATTERN = re.compile(r"^[0-9A-Fa-f]{12}$")


def normalize_proxy_source(
    device_info: dict[str, Any], entry_data: dict[str, Any], fallback_id: str
) -> str:
    """Derive a stable MAC-formatted Bluetooth scanner source identifier."""
    raw_mac = str(device_info.get("mac", "")).strip()
    if _MAC_PATTERN.fullmatch(raw_mac):
        return raw_mac.upper()

    for candidate in (
        str(device_info.get("device_id", "")).strip(),
        str(entry_data.get(CONF_DEVICE_ID, "")).strip(),
    ):
        clean = candidate.replace(":", "").replace("-", "")
        if _HEX12_PATTERN.fullmatch(clean):
            upper = clean.upper()
            return ":".join(upper[i : i + 2] for i in range(0, 12, 2))

    return fallback_id


def parse_ble_adv_batch(
    payload: dict[str, Any],
) -> list[tuple[str, int, int | None, bytes]]:
    """Parse compact or object-form BLE advertisement batch frames."""
    raw_items = payload.get("advs")
    if not isinstance(raw_items, list):
        return []

    parsed: list[tuple[str, int, int | None, bytes]] = []
    for item in raw_items:
        address: Any = None
        rssi: Any = None
        addr_type: Any = None
        raw_hex: Any = None

        if isinstance(item, (list, tuple)) and len(item) >= 4:
            address, rssi, addr_type, raw_hex = item[0], item[1], item[2], item[3]
        elif isinstance(item, dict):
            address = item.get("address") or item.get("mac")
            rssi = item.get("rssi")
            addr_type = item.get("addr_type")
            raw_hex = item.get("raw") or item.get("data")
        else:
            continue

        if (
            not isinstance(address, str)
            or not _MAC_PATTERN.fullmatch(address)
            or not isinstance(rssi, int)
            or isinstance(rssi, bool)
            or not isinstance(raw_hex, str)
            or not raw_hex
        ):
            continue

        try:
            raw_bytes = bytes.fromhex(raw_hex)
        except ValueError:
            continue

        if not raw_bytes:
            continue

        norm_type = (
            addr_type
            if isinstance(addr_type, int) and not isinstance(addr_type, bool)
            else None
        )
        parsed.append((address.upper(), rssi, norm_type, raw_bytes))

    return parsed


def _create_remote_scanner_class() -> type:
    """Build the BaseHaRemoteScanner subclass lazily so unit tests can stub HA modules."""
    from bluetooth_data_tools import (
        monotonic_time_coarse,
        parse_advertisement_data_tuple,
    )
    from homeassistant.components.bluetooth import (
        BaseHaRemoteScanner,
        BluetoothScanningMode,
    )

    class SeeedBLEProxyScanner(BaseHaRemoteScanner):
        """Remote BLE scanner receiving raw advertisements over Seeed WebSocket."""

        def __init__(self, source: str, adapter: str) -> None:
            init_params = inspect.signature(BaseHaRemoteScanner.__init__).parameters
            kwargs: dict[str, Any] = {}
            if "connector" in init_params:
                kwargs["connector"] = None
            if "connectable" in init_params:
                kwargs["connectable"] = False
            if "requested_mode" in init_params:
                kwargs["requested_mode"] = BluetoothScanningMode.ACTIVE
            if "current_mode" in init_params:
                kwargs["current_mode"] = BluetoothScanningMode.ACTIVE
            super().__init__(source, adapter, **kwargs)

        def async_on_ble_adv(self, payload: dict[str, Any]) -> None:
            """Feed one WebSocket batch of raw BLE advertisements into habluetooth."""
            advs = parse_ble_adv_batch(payload)
            if not advs:
                return

            now = monotonic_time_coarse()
            use_raw = hasattr(self, "_async_on_raw_advertisement")

            for address, rssi, addr_type, raw_bytes in advs:
                details = {"address_type": addr_type} if addr_type is not None else {}
                if use_raw:
                    self._async_on_raw_advertisement(
                        address,
                        rssi,
                        raw_bytes,
                        details,
                        now,
                    )
                else:
                    (
                        local_name,
                        service_uuids,
                        service_data,
                        manufacturer_data,
                        tx_power,
                    ) = parse_advertisement_data_tuple((raw_bytes,))
                    self._async_on_advertisement(
                        address,
                        rssi,
                        local_name,
                        service_uuids,
                        service_data,
                        manufacturer_data,
                        tx_power,
                        details,
                        now,
                    )

    return SeeedBLEProxyScanner


def async_setup_ble_proxy(
    hass: HomeAssistant, entry: ConfigEntry, device: SeeedHADevice
) -> Callable[[], None]:
    """Register a Wi-Fi Seeed BLE proxy device as a native HA remote scanner."""
    from homeassistant.components.bluetooth import async_register_scanner

    source = normalize_proxy_source(device.device_info, entry.data, entry.entry_id)
    adapter = (
        getattr(entry, "title", None)
        or device.device_info.get("name")
        or f"Seeed BLE Proxy ({source})"
    )

    scanner_cls = _create_remote_scanner_class()
    scanner = scanner_cls(source, adapter)

    device_id: str | None = None
    try:
        from homeassistant.helpers import device_registry as dr

        gateway_id = entry.data.get(CONF_DEVICE_ID) or device.device_info.get(
            "device_id"
        )
        if gateway_id:
            dev_reg = dr.async_get(hass)
            dev_entry = dev_reg.async_get_device(identifiers={(DOMAIN, gateway_id)})
            if dev_entry is not None:
                device_id = dev_entry.id
    except Exception:
        device_id = None

    reg_params = inspect.signature(async_register_scanner).parameters
    reg_kwargs: dict[str, Any] = {}
    if "source_domain" in reg_params:
        reg_kwargs["source_domain"] = DOMAIN
    if "source_model" in reg_params and (model := device.device_info.get("model")):
        reg_kwargs["source_model"] = model
    if "source_config_entry_id" in reg_params:
        reg_kwargs["source_config_entry_id"] = entry.entry_id
    if "source_device_id" in reg_params and device_id is not None:
        reg_kwargs["source_device_id"] = device_id

    cleanup_callbacks: list[Callable[[], None]] = []
    cleanup_callbacks.append(async_register_scanner(hass, scanner, **reg_kwargs))
    if hasattr(scanner, "async_setup"):
        unsub_setup = scanner.async_setup()
        if callable(unsub_setup):
            cleanup_callbacks.append(unsub_setup)
    cleanup_callbacks.append(device.add_ble_adv_callback(scanner.async_on_ble_adv))

    _LOGGER.info(
        "Registered native HA Bluetooth proxy scanner: %s (%s)",
        adapter,
        source,
    )

    unloaded = False

    def _unload() -> None:
        nonlocal unloaded
        if unloaded:
            return
        unloaded = True
        for cb in reversed(cleanup_callbacks):
            try:
                cb()
            except Exception as err:
                _LOGGER.debug("Error cleaning up BLE proxy scanner callback: %s", err)

    return _unload
