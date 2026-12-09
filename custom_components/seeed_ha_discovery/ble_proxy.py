"""Native Home Assistant remote Bluetooth scanner for Seeed Wi-Fi BLE proxy nodes."""

from __future__ import annotations

import logging
import re
from typing import TYPE_CHECKING, Any, Callable

from .const import CONF_DEVICE_ID, CONF_MODEL, DOMAIN, MANUFACTURER

try:
    from homeassistant.core import callback as hass_callback
except ImportError:  # Allow isolated unit tests without full HA core installed

    def hass_callback(func: Any) -> Any:
        return func


def build_wifi_device_info(coordinator: Any, entry: Any):
    """Build Home Assistant DeviceInfo linking entities to the same C5 device card."""
    from homeassistant.helpers.device_registry import DeviceInfo

    device_data = coordinator.device.device_info
    entry_data = entry.data
    info = DeviceInfo(
        identifiers={(DOMAIN, entry_data.get(CONF_DEVICE_ID, ""))},
        name=device_data.get("name", "Seeed HA Device"),
        manufacturer=MANUFACTURER,
        model=entry_data.get(CONF_MODEL, device_data.get("model", "ESP32")),
        sw_version=device_data.get("version", "1.0.0"),
    )
    if host := entry_data.get("host"):
        info["configuration_url"] = f"http://{host}"
    return info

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
            # BaseHaScanner is compiled with Cython in habluetooth, so calling
            # super().__init__ directly with a TypeError fallback avoids
            # introspecting builtin slot wrappers.
            try:
                super().__init__(
                    source,
                    adapter,
                    connector=None,
                    connectable=False,
                    requested_mode=BluetoothScanningMode.ACTIVE,
                    current_mode=BluetoothScanningMode.ACTIVE,
                )
            except TypeError:
                super().__init__(source, adapter, None, False)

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

    reg_kwargs: dict[str, Any] = {
        "source_domain": DOMAIN,
        "source_config_entry_id": entry.entry_id,
    }
    if model := device.device_info.get("model"):
        reg_kwargs["source_model"] = model
    if device_id is not None:
        reg_kwargs["source_device_id"] = device_id

    cleanup_callbacks: list[Callable[[], None]] = []
    try:
        cleanup_callbacks.append(async_register_scanner(hass, scanner, **reg_kwargs))
    except TypeError:
        cleanup_callbacks.append(async_register_scanner(hass, scanner))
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


@hass_callback
def async_prune_stale_entities(
    hass: HomeAssistant, entry: ConfigEntry, device: SeeedHADevice
) -> list[str]:
    """Remove entity registry entries no longer advertised by a BLE proxy node."""
    from homeassistant.helpers import entity_registry as er

    gateway_id = entry.data.get(CONF_DEVICE_ID) or device.device_info.get(
        "device_id", ""
    )
    if not gateway_id:
        return []

    prefix = f"{gateway_id}_"
    ent_reg = er.async_get(hass)
    removed: list[str] = []

    for ent_entry in list(er.async_entries_for_config_entry(ent_reg, entry.entry_id)):
        if ent_entry.domain not in ("sensor", "switch", "event"):
            continue
        unique_id = ent_entry.unique_id or ""
        if not unique_id.startswith(prefix):
            continue
        suffix = unique_id[len(prefix) :]
        if suffix.startswith("ir_debug_") or suffix in device.entities:
            continue
        ent_reg.async_remove(ent_entry.entity_id)
        removed.append(ent_entry.entity_id)

    if removed:
        _LOGGER.info("Pruned %d stale BLE proxy entities: %s", len(removed), removed)
    return removed
