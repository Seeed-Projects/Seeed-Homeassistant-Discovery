"""Text input platform for configuring BLE proxy tracking labels and IDs."""

from __future__ import annotations

from homeassistant.components.text import TextEntity, TextMode
from homeassistant.config_entries import ConfigEntry
from homeassistant.const import EntityCategory
from homeassistant.core import CALLBACK_TYPE, HomeAssistant, callback
from homeassistant.helpers.device_registry import DeviceInfo
from homeassistant.helpers.entity_platform import AddConfigEntryEntitiesCallback
from homeassistant.helpers.update_coordinator import CoordinatorEntity

from .ble_proxy import build_wifi_device_info
from .ble_tracking import BLEProxyManager
from .const import (
    CONF_CONNECTION_TYPE,
    CONF_DEVICE_ID,
    CONNECTION_TYPE_WIFI,
    DOMAIN,
)
from .coordinator import SeeedHACoordinator


async def async_setup_entry(
    hass: HomeAssistant,
    entry: ConfigEntry,
    async_add_entities: AddConfigEntryEntitiesCallback,
) -> None:
    """Set up text inputs exposed by T3 BLE proxy nodes."""
    if (
        entry.data.get(CONF_CONNECTION_TYPE, CONNECTION_TYPE_WIFI)
        != CONNECTION_TYPE_WIFI
    ):
        return

    entry_data = hass.data[DOMAIN][entry.entry_id]
    manager: BLEProxyManager | None = entry_data.get("ble_proxy_manager")
    if manager is None:
        return

    coordinator: SeeedHACoordinator = entry_data["coordinator"]
    async_add_entities(
        [
            SeeedBLELabelText(coordinator, entry, manager),
            SeeedBLEManualIdText(coordinator, entry, manager),
        ]
    )


class _SeeedBLEProxyText(CoordinatorEntity, TextEntity):
    """Common wiring for BLE proxy text inputs on the Configuration card."""

    _attr_has_entity_name = True
    _attr_entity_category = EntityCategory.CONFIG
    _attr_mode = TextMode.TEXT
    _remove_listener: CALLBACK_TYPE | None = None

    def __init__(
        self,
        coordinator: SeeedHACoordinator,
        entry: ConfigEntry,
        manager: BLEProxyManager,
    ) -> None:
        """Store coordinator, config entry, and BLE proxy manager."""
        super().__init__(coordinator)
        self._entry = entry
        self._manager = manager

    async def async_added_to_hass(self) -> None:
        """Subscribe to manager updates so fields clear after saving."""
        await super().async_added_to_hass()
        self._remove_listener = self._manager.add_update_listener(
            self._handle_manager_update
        )

    async def async_will_remove_from_hass(self) -> None:
        """Detach manager update listener."""
        if self._remove_listener is not None:
            self._remove_listener()
            self._remove_listener = None
        await super().async_will_remove_from_hass()

    @callback
    def _handle_manager_update(self) -> None:
        """Refresh displayed field text in HA."""
        self.async_write_ha_state()

    @property
    def device_info(self) -> DeviceInfo:
        """Attach text input to the parent T3 device card."""
        return build_wifi_device_info(self.coordinator, self._entry)


class SeeedBLELabelText(_SeeedBLEProxyText):
    """Text input for the room-presence tracking label."""

    _attr_name = "Tracking label"
    _attr_icon = "mdi:tag-text-outline"
    _attr_native_max = 16

    def __init__(
        self,
        coordinator: SeeedHACoordinator,
        entry: ConfigEntry,
        manager: BLEProxyManager,
    ) -> None:
        """Initialize the tracking label text entity."""
        super().__init__(coordinator, entry, manager)
        device_id = entry.data.get(CONF_DEVICE_ID, "")
        self._attr_unique_id = f"{device_id}_ble_label_input"

    @property
    def native_value(self) -> str:
        """Return current label draft text."""
        return self._manager.draft_label

    async def async_set_value(self, value: str) -> None:
        """Update draft tracking label."""
        self._manager.set_draft_label(value)


class SeeedBLEManualIdText(_SeeedBLEProxyText):
    """Text input for manual MAC, iBeacon UUID, or 32-hex IRK entry."""

    _attr_name = "Manual BLE ID (MAC / UUID / IRK)"
    _attr_icon = "mdi:identifier"
    _attr_native_max = 64

    def __init__(
        self,
        coordinator: SeeedHACoordinator,
        entry: ConfigEntry,
        manager: BLEProxyManager,
    ) -> None:
        """Initialize the manual BLE ID text entity."""
        super().__init__(coordinator, entry, manager)
        device_id = entry.data.get(CONF_DEVICE_ID, "")
        self._attr_unique_id = f"{device_id}_ble_manual_id_input"

    @property
    def native_value(self) -> str:
        """Return current manual BLE ID draft text."""
        return self._manager.draft_manual_id

    async def async_set_value(self, value: str) -> None:
        """Update draft manual BLE ID."""
        self._manager.set_draft_manual_id(value)
