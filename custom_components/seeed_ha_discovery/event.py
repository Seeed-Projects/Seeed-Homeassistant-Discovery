"""Forward Zigbee button reports as individual Home Assistant events."""

from __future__ import annotations

from typing import Any

from homeassistant.components.event import EventDeviceClass, EventEntity
from homeassistant.config_entries import ConfigEntry
from homeassistant.core import HomeAssistant, callback
from homeassistant.helpers.device_registry import DeviceInfo
from homeassistant.helpers.entity_platform import AddConfigEntryEntitiesCallback
from homeassistant.helpers.update_coordinator import CoordinatorEntity

from .const import CONF_DEVICE_ID, DOMAIN
from .coordinator import SeeedHACoordinator
from .zigbee import zigbee_entity_device_info

_BUTTON_ACTIONS = {
    "single": ("single_press", None),
    "double": ("multi_press", 2),
    "triple": ("multi_press", 3),
    "long": ("long_press_start", None),
    "hold": ("long_press_start", None),
}


async def async_setup_entry(
    hass: HomeAssistant,
    entry: ConfigEntry,
    async_add_entities: AddConfigEntryEntitiesCallback,
) -> None:
    """Register the buttons currently present and those paired later."""
    coordinator: SeeedHACoordinator = hass.data[DOMAIN][entry.entry_id]["coordinator"]
    known_ids: set[str] = set()

    @callback
    def add_buttons(_discovery: dict[str, Any]) -> None:
        buttons = []
        for source_id, config in coordinator.device.entities.items():
            if (
                source_id not in known_ids
                and source_id.startswith("zb_")
                and source_id.endswith("_action")
                and config.get("type") == "sensor"
            ):
                known_ids.add(source_id)
                buttons.append(
                    SeeedZigbeeButtonEvent(coordinator, entry, source_id, config)
                )
        if buttons:
            async_add_entities(buttons)

    entry.async_on_unload(coordinator.device.add_discovery_callback(add_buttons))
    add_buttons({})


class SeeedZigbeeButtonEvent(CoordinatorEntity[SeeedHACoordinator], EventEntity):
    """Publish each action report, including consecutive identical gestures."""

    _attr_has_entity_name = True
    _attr_device_class = EventDeviceClass.BUTTON
    _attr_event_types = ["single_press", "multi_press", "long_press_start", "long_press_end"]

    def __init__(
        self,
        coordinator: SeeedHACoordinator,
        entry: ConfigEntry,
        source_id: str,
        config: dict[str, Any],
    ) -> None:
        super().__init__(coordinator)
        self._source_id = source_id
        self._config = config
        self._gateway_id = (
            entry.data.get(CONF_DEVICE_ID)
            or coordinator.device.device_info.get("device_id")
            or entry.entry_id
        )
        name = str(config.get("name") or source_id).removesuffix(" Action")
        self._attr_name = f"{name} Button"
        self._attr_unique_id = f"{self._gateway_id}_{source_id}"

    @property
    def device_info(self) -> DeviceInfo:
        device = self.coordinator.device
        config = device.entities.get(self._source_id, self._config)
        return zigbee_entity_device_info(device, self._gateway_id, config) or DeviceInfo(
            identifiers={(DOMAIN, self._gateway_id)},
            name=device.device_info.get("name", "Seeed Zigbee Gateway"),
        )

    @property
    def available(self) -> bool:
        return self.coordinator.device.connected

    async def async_added_to_hass(self) -> None:
        await super().async_added_to_hass()
        self.async_on_remove(
            self.coordinator.device.add_state_callback(self._handle_button_report)
        )

    @callback
    def _handle_button_report(self, report: dict[str, Any]) -> None:
        if report.get("entity_id") != self._source_id:
            return
        gesture = report.get("state")
        if not isinstance(gesture, str) or gesture not in _BUTTON_ACTIONS:
            return

        event_type, press_count = _BUTTON_ACTIONS[gesture]
        event_data: dict[str, str | int] = {"action": gesture}
        if press_count is not None:
            event_data["press_count"] = press_count
        attributes = report.get("attributes")
        if isinstance(attributes, dict):
            if gesture == "long" and attributes.get("press_phase") == "release":
                event_type = "long_press_end"
            sequence = attributes.get("sequence")
            if type(sequence) is int:
                event_data["sequence"] = sequence

        self._trigger_event(event_type, event_data)
        self.async_write_ha_state()
