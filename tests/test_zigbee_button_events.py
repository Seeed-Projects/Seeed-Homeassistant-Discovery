from __future__ import annotations

import importlib
from pathlib import Path
import sys
from types import ModuleType, SimpleNamespace
import unittest
from unittest.mock import patch


class FakeCoordinatorEntity:
    def __class_getitem__(cls, _type):
        return cls

    def __init__(self, coordinator) -> None:
        self.coordinator = coordinator
        self.events = []
        self.remove_callbacks = []
        self.writes = 0

    async def async_added_to_hass(self) -> None:
        pass

    def async_on_remove(self, callback) -> None:
        self.remove_callbacks.append(callback)

    def async_write_ha_state(self) -> None:
        self.writes += 1


class FakeEventEntity:
    def _trigger_event(self, event_type, data) -> None:
        self.events.append((event_type, data))


def load_event_platform():
    package = ModuleType("seeed_ha_discovery_event_test")
    package.__path__ = [
        str(Path(__file__).parents[1] / "custom_components" / "seeed_ha_discovery")
    ]
    replacements = {
        "homeassistant.components.event": {
            "EventDeviceClass": SimpleNamespace(BUTTON="button"),
            "EventEntity": FakeEventEntity,
        },
        "homeassistant.config_entries": {"ConfigEntry": object},
        "homeassistant.core": {"HomeAssistant": object, "callback": lambda fn: fn},
        "homeassistant.helpers.device_registry": {"DeviceInfo": dict},
        "homeassistant.helpers.entity_platform": {"AddConfigEntryEntitiesCallback": object},
        "homeassistant.helpers.update_coordinator": {
            "CoordinatorEntity": FakeCoordinatorEntity,
        },
        f"{package.__name__}.coordinator": {"SeeedHACoordinator": object},
    }
    modules = {package.__name__: package}
    for name, values in replacements.items():
        module = ModuleType(name)
        module.__dict__.update(values)
        modules[name] = module
    with patch.dict(sys.modules, modules):
        return importlib.import_module(f"{package.__name__}.event")


EVENT = load_event_platform()
SOURCE = "zb_AB12_action"
SECOND_SOURCE = "zb_C891_action"


class FakeGateway:
    def __init__(self) -> None:
        self.entities = {}
        self.device_info = {"name": "XIAO C5 5G Zigbee Gateway"}
        self.connected = True
        self.discovery_callbacks = []
        self.state_callbacks = []

    def add_discovery_callback(self, callback):
        self.discovery_callbacks.append(callback)
        return lambda: self.discovery_callbacks.remove(callback)

    def add_state_callback(self, callback):
        self.state_callbacks.append(callback)
        return lambda: self.state_callbacks.remove(callback)

    def report(self, state, sequence, source_id=SOURCE) -> None:
        for callback in self.state_callbacks:
            callback(
                {
                    "entity_id": source_id,
                    "state": state,
                    "attributes": {"sequence": sequence},
                }
            )


class ZigbeeButtonEventTest(unittest.IsolatedAsyncioTestCase):
    async def asyncSetUp(self) -> None:
        self.gateway = FakeGateway()
        self.coordinator = SimpleNamespace(device=self.gateway)
        self.unload_callbacks = []
        self.entry = SimpleNamespace(
            entry_id="example_entry",
            data={EVENT.CONF_DEVICE_ID: "gateway-1"},
            async_on_unload=self.unload_callbacks.append,
        )
        self.hass = SimpleNamespace(
            data={EVENT.DOMAIN: {self.entry.entry_id: {"coordinator": self.coordinator}}}
        )
        self.buttons = []

    async def setup_platform(self) -> None:
        await EVENT.async_setup_entry(self.hass, self.entry, self.buttons.extend)

    async def test_identical_double_presses_are_individual_events(self) -> None:
        self.gateway.entities[SOURCE] = {
            "name": "SNZB-01P AB12 Action",
            "type": "sensor",
            "state": "double",
            "attributes": {"sequence": 10},
        }
        await self.setup_platform()
        button, = self.buttons
        await button.async_added_to_hass()
        self.assertEqual(button.events, [])

        for sequence in (11, 12, 13):
            self.gateway.report("double", sequence)

        self.assertEqual(
            button.events,
            [
                ("multi_press", {"action": "double", "press_count": 2, "sequence": sequence})
                for sequence in (11, 12, 13)
            ],
        )
        self.assertEqual(button.writes, 3)

    async def test_buttons_paired_later_receive_only_their_own_reports(self) -> None:
        await self.setup_platform()
        self.assertEqual(self.buttons, [])
        self.gateway.entities = {
            SOURCE: {"type": "sensor"},
            SECOND_SOURCE: {"type": "sensor"},
            "zb_CD34_batt": {"type": "sensor"},
            "push_action": {"type": "sensor"},
        }
        for callback in self.gateway.discovery_callbacks:
            callback({})
            callback({})
        first, second = self.buttons
        await first.async_added_to_hass()
        await second.async_added_to_hass()

        self.gateway.report("single", 1)
        self.gateway.report("unavailable", 2)
        self.gateway.report("long", 3, SECOND_SOURCE)

        self.assertEqual(first.events, [("single_press", {"action": "single", "sequence": 1})])
        self.assertEqual(second.events, [("long_press_start", {"action": "long", "sequence": 3})])
        self.assertNotEqual(first._attr_unique_id, second._attr_unique_id)

        first.remove_callbacks[0]()
        self.unload_callbacks[0]()
        self.assertEqual(self.gateway.discovery_callbacks, [])
        self.gateway.report("double", 4)
        self.assertEqual(first.writes, 1)
