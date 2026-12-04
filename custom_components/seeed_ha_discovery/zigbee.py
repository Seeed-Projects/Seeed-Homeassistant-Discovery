"""Associate gateway entities with their physical Zigbee devices."""

from __future__ import annotations

import re
from typing import TYPE_CHECKING, Any

from .const import CONF_DEVICE_ID, DOMAIN

if TYPE_CHECKING:
    from homeassistant.config_entries import ConfigEntry
    from homeassistant.core import HomeAssistant
    from homeassistant.helpers.device_registry import DeviceInfo

    from .device import SeeedHADevice


_IEEE_ADDRESS = re.compile(r"[0-9a-fA-F]{16}")


def _subdevice_info(
    gateway_id: str, source_id: str, child: dict[str, Any]
) -> DeviceInfo | None:
    if not _IEEE_ADDRESS.fullmatch(source_id) or int(source_id, 16) == 0:
        return None
    info: DeviceInfo = {
        "identifiers": {(DOMAIN, f"{gateway_id}:zigbee:{source_id.lower()}")},
        "via_device": (DOMAIN, gateway_id),
        "name": child.get("name") or f"Zigbee {source_id[-4:].upper()}",
    }
    if model := child.get("model"):
        info["model"] = model
    if manufacturer := child.get("manufacturer"):
        info["manufacturer"] = manufacturer
    return info


def zigbee_entity_device_info(
    device: SeeedHADevice, gateway_id: str, config: dict[str, Any]
) -> DeviceInfo | None:
    source_id = config.get("subdevice_id")
    if not gateway_id or not isinstance(source_id, str) or source_id not in device.subdevices:
        return None
    return _subdevice_info(gateway_id, source_id, device.subdevices[source_id])


def sync_zigbee_devices(
    hass: HomeAssistant, entry: ConfigEntry, device: SeeedHADevice
) -> None:
    """Create child devices and move existing entities by their unchanged unique IDs."""
    from homeassistant.helpers import device_registry as dr, entity_registry as er

    gateway_id = entry.data.get(CONF_DEVICE_ID, "")
    if not gateway_id or not device.subdevices:
        return

    devices = dr.async_get(hass)
    devices.async_get_or_create(
        config_entry_id=entry.entry_id,
        identifiers={(DOMAIN, gateway_id)},
        name=device.device_info.get("name", "Seeed Zigbee Gateway"),
    )
    child_ids = {}
    for source_id, child in device.subdevices.items():
        if info := _subdevice_info(gateway_id, source_id, child):
            child_ids[source_id] = devices.async_get_or_create(
                config_entry_id=entry.entry_id, **info
            ).id

    entities = er.async_get(hass)
    for source_id, config in device.entities.items():
        subdevice_id = config.get("subdevice_id")
        if not isinstance(subdevice_id, str):
            continue
        child_id = child_ids.get(subdevice_id)
        domain = config.get("type")
        if not child_id or domain not in ("sensor", "switch"):
            continue
        domains = (domain, "event") if source_id.endswith("_action") else (domain,)
        unique_id = f"{gateway_id}_{source_id}"
        for entity_domain in domains:
            entity_id = entities.async_get_entity_id(entity_domain, DOMAIN, unique_id)
            if entity_id and (existing := entities.async_get(entity_id)):
                if existing.config_entry_id == entry.entry_id and existing.device_id != child_id:
                    entities.async_update_entity(entity_id, device_id=child_id)
