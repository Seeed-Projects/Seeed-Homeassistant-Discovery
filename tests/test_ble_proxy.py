from __future__ import annotations

import importlib.util
from pathlib import Path
import sys
from types import ModuleType, SimpleNamespace
import unittest


PACKAGE_PATH = (
    Path(__file__).parents[1]
    / "custom_components"
    / "seeed_ha_discovery"
)
PACKAGE_NAME = "seeed_ha_discovery_ble_proxy_test"


class FakeBaseHaRemoteScanner:
    def __init__(
        self,
        source: str,
        adapter: str,
        connector=None,
        connectable: bool = False,
        requested_mode=None,
        current_mode=None,
    ) -> None:
        self.source = source
        self.adapter = adapter
        self.connector = connector
        self.connectable = connectable
        self.requested_mode = requested_mode
        self.current_mode = current_mode
        self.setup_called = False
        self.unsetup_called = False
        self.raw_events = []
        self.parsed_events = []

    def async_setup(self):
        self.setup_called = True

        def _unsetup() -> None:
            self.unsetup_called = True

        return _unsetup

    def _async_on_raw_advertisement(
        self, address, rssi, raw, details, monotonic_time
    ) -> None:
        self.raw_events.append((address, rssi, raw, details, monotonic_time))

    def _async_on_advertisement(
        self,
        address,
        rssi,
        local_name,
        service_uuids,
        service_data,
        manufacturer_data,
        tx_power,
        details,
        monotonic_time,
    ) -> None:
        self.parsed_events.append(
            (
                address,
                rssi,
                local_name,
                service_uuids,
                service_data,
                manufacturer_data,
                tx_power,
                details,
                monotonic_time,
            )
        )


def install_stubs():
    registered = []
    unregistered = []

    class FakeScanningMode:
        PASSIVE = "passive"
        ACTIVE = "active"

    bdt = ModuleType("bluetooth_data_tools")
    bdt.monotonic_time_coarse = lambda: 123.45
    bdt.parse_advertisement_data_tuple = lambda tup: (
        "DemoSensor",
        ["0000fcd2-0000-1000-8000-00805f9b34fb"],
        {"0000fcd2-0000-1000-8000-00805f9b34fb": tup[0]},
        {},
        -59,
    )
    sys.modules["bluetooth_data_tools"] = bdt

    ha = sys.modules.setdefault("homeassistant", ModuleType("homeassistant"))
    comps = sys.modules.setdefault(
        "homeassistant.components", ModuleType("homeassistant.components")
    )
    bt = ModuleType("homeassistant.components.bluetooth")
    bt.BaseHaRemoteScanner = FakeBaseHaRemoteScanner
    bt.BluetoothScanningMode = FakeScanningMode

    def fake_register(
        hass,
        scanner,
        connection_slots=None,
        source_domain=None,
        source_model=None,
        source_config_entry_id=None,
        source_device_id=None,
    ):
        registered.append(
            {
                "scanner": scanner,
                "source_domain": source_domain,
                "source_model": source_model,
                "source_config_entry_id": source_config_entry_id,
                "source_device_id": source_device_id,
            }
        )

        def _unreg() -> None:
            unregistered.append(scanner.source)

        return _unreg

    bt.async_register_scanner = fake_register
    comps.bluetooth = bt
    ha.components = comps
    sys.modules["homeassistant.components.bluetooth"] = bt

    helpers = sys.modules.setdefault(
        "homeassistant.helpers", ModuleType("homeassistant.helpers")
    )
    dr = ModuleType("homeassistant.helpers.device_registry")
    dr.async_get = lambda hass: SimpleNamespace(
        async_get_device=lambda identifiers: SimpleNamespace(id="ha-dev-42")
    )
    helpers.device_registry = dr
    ha.helpers = helpers
    sys.modules["homeassistant.helpers.device_registry"] = dr

    return registered, unregistered


def load_ble_proxy():
    package = ModuleType(PACKAGE_NAME)
    package.__path__ = [str(PACKAGE_PATH)]
    sys.modules[PACKAGE_NAME] = package

    for name in ("const", "ble_proxy"):
        full = f"{PACKAGE_NAME}.{name}"
        spec = importlib.util.spec_from_file_location(full, PACKAGE_PATH / f"{name}.py")
        assert spec is not None and spec.loader is not None
        mod = importlib.util.module_from_spec(spec)
        sys.modules[full] = mod
        spec.loader.exec_module(mod)
    return sys.modules[f"{PACKAGE_NAME}.ble_proxy"]


class FakeDevice:
    def __init__(self) -> None:
        self.device_info = {
            "device_id": "D0CF13E22268",
            "mac": "d0:cf:13:e2:22:68",
            "name": "XIAO C5 5G BLE Proxy",
            "model": "XIAO ESP32-C5",
            "ble_proxy": True,
        }
        self.callbacks = []

    def add_ble_adv_callback(self, cb):
        self.callbacks.append(cb)

        def _remove() -> None:
            if cb in self.callbacks:
                self.callbacks.remove(cb)

        return _remove


class BLEProxyTest(unittest.TestCase):
    def test_parse_ble_adv_batch_accepts_compact_and_filters_invalid(self) -> None:
        install_stubs()
        ble_proxy = load_ble_proxy()

        batch = ble_proxy.parse_ble_adv_batch(
            {
                "type": "ble_adv",
                "advs": [
                    ["a4:c1:38:77:e3:9b", -42, 0, "0201060b094c59575344"],
                    {"address": "11:22:33:44:55:66", "rssi": -65, "addr_type": 1, "raw": "020106"},
                    ["invalid-mac", -40, 0, "020106"],
                    ["11:22:33:44:55:66", True, 0, "020106"],
                    ["11:22:33:44:55:66", -50, 0, "zzzz"],
                    ["11:22:33:44:55:66", -50, 0, ""],
                ],
            }
        )

        self.assertEqual(len(batch), 2)
        self.assertEqual(
            batch[0],
            ("A4:C1:38:77:E3:9B", -42, 0, bytes.fromhex("0201060b094c59575344")),
        )
        self.assertEqual(
            batch[1],
            ("11:22:33:44:55:66", -65, 1, bytes.fromhex("020106")),
        )

    def test_setup_forwards_raw_advertisements_and_unloads_cleanly(self) -> None:
        registered, unregistered = install_stubs()
        ble_proxy = load_ble_proxy()

        device = FakeDevice()
        entry = SimpleNamespace(
            entry_id="entry-ble-1",
            title="Living Room C5 BLE",
            data={"device_id": "D0CF13E22268"},
        )
        hass = SimpleNamespace()

        unload = ble_proxy.async_setup_ble_proxy(hass, entry, device)

        self.assertEqual(len(registered), 1)
        scanner = registered[0]["scanner"]
        self.assertEqual(scanner.source, "D0:CF:13:E2:22:68")
        self.assertEqual(scanner.adapter, "Living Room C5 BLE")
        self.assertEqual(scanner.connectable, False)
        self.assertTrue(scanner.setup_called)
        self.assertEqual(registered[0]["source_domain"], "seeed_ha_discovery")
        self.assertEqual(registered[0]["source_device_id"], "ha-dev-42")
        self.assertEqual(len(device.callbacks), 1)

        device.callbacks[0](
            {
                "type": "ble_adv",
                "advs": [["aa:bb:cc:dd:ee:ff", -51, 1, "0201060303d2fc"]],
            }
        )
        self.assertEqual(len(scanner.raw_events), 1)
        self.assertEqual(
            scanner.raw_events[0],
            (
                "AA:BB:CC:DD:EE:FF",
                -51,
                bytes.fromhex("0201060303d2fc"),
                {"address_type": 1},
                123.45,
            ),
        )

        unload()
        unload()  # idempotent
        self.assertTrue(scanner.unsetup_called)
        self.assertEqual(unregistered, ["D0:CF:13:E2:22:68"])
        self.assertEqual(len(device.callbacks), 0)

    def test_fallback_parsed_advertisement_path(self) -> None:
        registered, _ = install_stubs()
        bt = sys.modules["homeassistant.components.bluetooth"]

        class MinimalLegacyScanner:
            def __init__(self, source, adapter, connector=None, connectable=False):
                self.source = source
                self.adapter = adapter
                self.connectable = connectable
                self.parsed_events = []

            def _async_on_advertisement(self, *args):
                self.parsed_events.append(args)

        bt.BaseHaRemoteScanner = MinimalLegacyScanner
        ble_proxy = load_ble_proxy()

        device = FakeDevice()
        entry = SimpleNamespace(
            entry_id="entry-ble-2",
            title="Study C5 BLE",
            data={"device_id": "D0CF13E22268"},
        )
        unload = ble_proxy.async_setup_ble_proxy(SimpleNamespace(), entry, device)
        scanner = registered[0]["scanner"]
        device.callbacks[0](
            {"type": "ble_adv", "advs": [["10:20:30:40:50:60", -60, 0, "020106"]]}
        )

        self.assertEqual(len(scanner.parsed_events), 1)
        self.assertEqual(scanner.parsed_events[0][0], "10:20:30:40:50:60")
        self.assertEqual(scanner.parsed_events[0][2], "DemoSensor")
        unload()

    def test_cython_slot_wrapper_and_legacy_register_signature(self) -> None:
        registered = []
        install_stubs()
        bt = sys.modules["homeassistant.components.bluetooth"]

        class LegacyRegisterScanner(FakeBaseHaRemoteScanner):
            pass

        def legacy_register(hass, scanner):
            registered.append(scanner)
            return lambda: None

        bt.BaseHaRemoteScanner = LegacyRegisterScanner
        bt.async_register_scanner = legacy_register
        ble_proxy = load_ble_proxy()

        device = FakeDevice()
        entry = SimpleNamespace(
            entry_id="entry-ble-3",
            title="Hallway C5 BLE",
            data={"device_id": "D0CF13E22268"},
        )
        unload = ble_proxy.async_setup_ble_proxy(SimpleNamespace(), entry, device)
        self.assertEqual(len(registered), 1)
        self.assertEqual(registered[0].source, "D0:CF:13:E2:22:68")
        unload()


if __name__ == "__main__":
    unittest.main()
