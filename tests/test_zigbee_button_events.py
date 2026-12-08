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
        event = importlib.import_module(f"{package.__name__}.event")
        zigbee = importlib.import_module(f"{package.__name__}.zigbee")
        return event, zigbee


EVENT, ZIGBEE = load_event_platform()
SOURCE = "zb_AB12_action"
SECOND_SOURCE = "zb_C891_action"


class FakeGateway:
    def __init__(self) -> None:
        self.entities = {}
        self.subdevices = {}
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

    def report(self, state, sequence, source_id=SOURCE, **attributes) -> None:
        for callback in self.state_callbacks:
            callback(
                {
                    "entity_id": source_id,
                    "state": state,
                    "attributes": {"sequence": sequence, **attributes},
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

    async def test_device_can_report_long_press_on_release(self) -> None:
        self.gateway.entities[SOURCE] = {"type": "sensor"}
        await self.setup_platform()
        button, = self.buttons
        await button.async_added_to_hass()

        self.gateway.report("long", 1, press_phase="release")
        self.gateway.report("long", 2)

        self.assertEqual(
            button.events,
            [
                ("long_press_end", {"action": "long", "sequence": 1}),
                ("long_press_start", {"action": "long", "sequence": 2}),
            ],
        )

    async def test_triple_press_has_its_own_press_count(self) -> None:
        self.gateway.entities[SOURCE] = {"type": "sensor"}
        await self.setup_platform()
        button, = self.buttons
        await button.async_added_to_hass()

        self.gateway.report("triple", 1)

        self.assertEqual(
            button.events,
            [("multi_press", {"action": "triple", "press_count": 3, "sequence": 1})],
        )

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

    async def test_devices_keep_their_own_cards_and_existing_entity_ids(self) -> None:
        first_ieee = "00124B0000000011"
        second_ieee = "00124B0000000022"
        battery_source = "zb_AB12_batt"
        self.gateway.subdevices = {
            first_ieee: {"name": "SONOFF SNZB-01P", "model": "SNZB-01P"},
            second_ieee: {"name": "SONOFF SNZB-01P", "model": "SNZB-01P"},
        }
        self.gateway.entities = {
            SOURCE: {"type": "sensor", "subdevice_id": first_ieee},
            SECOND_SOURCE: {"type": "sensor", "subdevice_id": second_ieee},
            battery_source: {"type": "sensor", "subdevice_id": first_ieee},
            "permit_join": {"type": "switch"},
        }
        await self.setup_platform()
        first, second = self.buttons
        first_id = next(iter(first.device_info["identifiers"]))[1]
        second_id = next(iter(second.device_info["identifiers"]))[1]
        self.assertNotEqual(first_id, second_id)
        self.assertEqual(first.device_info["via_device"], (EVENT.DOMAIN, "gateway-1"))
        self.assertEqual(
            ZIGBEE.zigbee_entity_device_info(
                self.gateway, "gateway-1", self.gateway.entities[battery_source]
            )["identifiers"],
            first.device_info["identifiers"],
        )

        registered = {}
        moved = {}

        def register_device(**info):
            identifier = next(iter(info["identifiers"]))[1]
            registered[identifier] = info
            return SimpleNamespace(id=identifier)

        existing_ids = {
            ("sensor", f"gateway-1_{battery_source}"): "sensor.old_battery",
            ("event", f"gateway-1_{SOURCE}"): "event.old_button",
            ("switch", "gateway-1_permit_join"): "switch.gateway_join",
        }
        device_registry = SimpleNamespace(
            async_get=lambda _hass: SimpleNamespace(async_get_or_create=register_device)
        )
        entity_registry = SimpleNamespace(
            async_get=lambda _hass: SimpleNamespace(
                async_get_entity_id=lambda domain, _platform, uid: existing_ids.get((domain, uid)),
                async_get=lambda _id: SimpleNamespace(
                    config_entry_id=self.entry.entry_id, device_id="gateway-1"
                ),
                async_update_entity=lambda entity_id, *, device_id: moved.update({entity_id: device_id}),
            )
        )
        helpers = ModuleType("homeassistant.helpers")
        helpers.device_registry = device_registry
        helpers.entity_registry = entity_registry
        with patch.dict(sys.modules, {"homeassistant.helpers": helpers}):
            ZIGBEE.sync_zigbee_devices(self.hass, self.entry, self.gateway)

        self.assertEqual(set(registered), {"gateway-1", first_id, second_id})
        self.assertEqual(
            moved, {"sensor.old_battery": first_id, "event.old_button": first_id}
        )
