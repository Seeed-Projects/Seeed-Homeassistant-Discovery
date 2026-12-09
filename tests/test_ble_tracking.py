from __future__ import annotations

import asyncio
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
PACKAGE_NAME = "seeed_ha_discovery_ble_tracking_test"


def load_tracking_modules():
    package = ModuleType(PACKAGE_NAME)
    package.__path__ = [str(PACKAGE_PATH)]
    sys.modules[PACKAGE_NAME] = package

    ha = sys.modules.setdefault("homeassistant", ModuleType("homeassistant"))
    helpers = sys.modules.setdefault(
        "homeassistant.helpers", ModuleType("homeassistant.helpers")
    )
    er = ModuleType("homeassistant.helpers.entity_registry")
    helpers.entity_registry = er
    ha.helpers = helpers
    sys.modules["homeassistant.helpers.entity_registry"] = er

    for name in ("const", "ble_tracking", "ble_proxy"):
        full = f"{PACKAGE_NAME}.{name}"
        spec = importlib.util.spec_from_file_location(full, PACKAGE_PATH / f"{name}.py")
        assert spec is not None and spec.loader is not None
        mod = importlib.util.module_from_spec(spec)
        sys.modules[full] = mod
        spec.loader.exec_module(mod)

    return (
        sys.modules[f"{PACKAGE_NAME}.ble_tracking"],
        sys.modules[f"{PACKAGE_NAME}.ble_proxy"],
        er,
    )


BLE_TRACKING, BLE_PROXY, ER_MOD = load_tracking_modules()


class FakeResponse:
    def __init__(self, status: int, body: str) -> None:
        self.status = status
        self._body = body

    async def text(self) -> str:
        return self._body

    async def __aenter__(self):
        return self

    async def __aexit__(self, exc_type, exc, tb):
        return False


class FakeSession:
    def __init__(self, status: int = 200, body: str = "OK") -> None:
        self.status = status
        self.body = body
        self.calls: list[tuple[str, dict[str, str]]] = []

    def post(self, url: str, data=None, timeout=None):
        self.calls.append((url, dict(data or {})))
        return FakeResponse(self.status, self.body)


class BLETrackingTest(unittest.TestCase):
    def test_sanitize_label_handles_long_symbols_and_unicode(self) -> None:
        self.assertEqual(BLE_TRACKING.sanitize_label("   "), "")
        self.assertEqual(BLE_TRACKING.sanitize_label("My-Phone! 01"), "my_phone__01")
        self.assertEqual(BLE_TRACKING.sanitize_label("设备A-123456789012345"), "__a_123456789012")
        self.assertEqual(len(BLE_TRACKING.sanitize_label("abcdefghijklmnopqrst")), 16)

    def test_normalize_target_id_accepts_three_kinds_and_rejects_invalid(self) -> None:
        self.assertEqual(
            BLE_TRACKING.normalize_target_id("AA:BB:CC:DD:EE:FF"),
            "mac:aabbccddee00"[:-2] + "ff",
        )
        self.assertEqual(
            BLE_TRACKING.normalize_target_id("mac:aa-bb-cc-dd-ee-ff"),
            "mac:aabbccddeeff",
        )
        self.assertEqual(
            BLE_TRACKING.normalize_target_id("01122334-4556-6778-899A-ABBCCDDEEFF0"),
            "uuid:0112233445566778899aabbccddeeff0",
        )
        self.assertEqual(
            BLE_TRACKING.normalize_target_id("uuid:01122334-4556-6778-899a-abbccddeeff0"),
            "uuid:0112233445566778899aabbccddeeff0",
        )
        self.assertEqual(
            BLE_TRACKING.normalize_target_id("00112233445566778899AABBCCDDEEFF"),
            "irk:00112233445566778899aabbccddeeff",
        )
        self.assertEqual(
            BLE_TRACKING.normalize_target_id("irk:00112233445566778899aabbccddeeff"),
            "irk:00112233445566778899aabbccddeeff",
        )
        self.assertIsNone(BLE_TRACKING.normalize_target_id(""))
        self.assertIsNone(BLE_TRACKING.normalize_target_id("invalid"))
        self.assertIsNone(BLE_TRACKING.normalize_target_id("mac:12345"))
        self.assertIsNone(BLE_TRACKING.normalize_target_id("irk:01122334-4556-6778-899a-abbccddeeff0"))

    def test_parse_ibeacon_uuid(self) -> None:
        raw_uuid = bytes.fromhex("0112233445566778899aabbccddeeff0")
        payload = b"\x02\x15" + raw_uuid + b"\x00\x01\x00\x02\xc5"
        self.assertEqual(
            BLE_TRACKING.parse_ibeacon_uuid({0x004C: payload}),
            "01122334-4556-6778-899a-abbccddeeff0",
        )
        self.assertIsNone(BLE_TRACKING.parse_ibeacon_uuid({0x004C: b"\x01\x02"}))
        self.assertIsNone(BLE_TRACKING.parse_ibeacon_uuid({0x0059: payload}))

    def test_build_nearby_rows_filters_sorts_and_suggests(self) -> None:
        raw_uuid = bytes.fromhex("aabbccddeeff00112233445566778899")
        infos = [
            SimpleNamespace(
                source="OTHER:SOURCE",
                address="11:22:33:44:55:66",
                name="Ignored",
                rssi=-20,
                manufacturer_data={},
            ),
            SimpleNamespace(
                source="D0:CF:13:E2:22:68",
                address="AA:BB:CC:DD:EE:01",
                name="AA:BB:CC:DD:EE:01",
                rssi=-70,
                manufacturer_data={},
            ),
            SimpleNamespace(
                source="D0:CF:13:E2:22:68",
                address="44:55:66:77:88:99",
                name="",
                rssi=-45,
                manufacturer_data={0x004C: b"\x02\x15" + raw_uuid + b"\x00\x01\x00\x01\xc5"},
            ),
            SimpleNamespace(
                source="D0:CF:13:E2:22:68",
                address="10:20:30:40:50:60",
                name="Desk Sensor",
                rssi=-55,
                manufacturer_data={},
            ),
        ]
        rows = BLE_TRACKING.build_nearby_rows(infos, "D0:CF:13:E2:22:68")
        self.assertEqual(len(rows), 3)
        self.assertEqual([r["rssi"] for r in rows], [-45, -55, -70])
        self.assertEqual(rows[0]["suggest"], "phone")
        self.assertEqual(rows[0]["track_id"], "uuid:aabbccddeeff00112233445566778899")
        self.assertEqual(rows[1]["suggest"], "desk_sensor")
        self.assertEqual(rows[1]["track_id"], "mac:102030405060")
        self.assertEqual(rows[2]["name"], "")
        self.assertEqual(rows[2]["suggest"], "ble_ee01")

    def test_format_nearby_markdown(self) -> None:
        empty_text = BLE_TRACKING.format_nearby_markdown([])
        self.assertIn("No nearby", empty_text)

        md = BLE_TRACKING.format_nearby_markdown(
            [
                {
                    "name": "BeaconA",
                    "address": "11:22:33:44:55:66",
                    "ibeacon": None,
                    "rssi": -41,
                },
                {
                    "name": "",
                    "address": "AA:BB:CC:DD:EE:FF",
                    "ibeacon": "01122334-4556-6778-899a-abbccddeeff0",
                    "rssi": -58,
                },
            ]
        )
        self.assertIn("| Device | Address / iBeacon | Signal |", md)
        self.assertIn("| BeaconA | `11:22:33:44:55:66` | -41 dBm |", md)
        self.assertIn("| iBeacon | `01122334-4556-6778-899a-abbccddeeff0` | -58 dBm |", md)

    def test_firmware_supports_tracking_boundaries(self) -> None:
        self.assertFalse(BLE_TRACKING.firmware_supports_tracking(None))
        self.assertFalse(BLE_TRACKING.firmware_supports_tracking({"version": "2.1.0"}))
        self.assertFalse(
            BLE_TRACKING.firmware_supports_tracking({"ble_proxy": True, "version": "2.0.0"})
        )
        self.assertFalse(
            BLE_TRACKING.firmware_supports_tracking({"ble_proxy": True, "version": "bad"})
        )
        self.assertTrue(
            BLE_TRACKING.firmware_supports_tracking({"ble_proxy": True, "version": "2.1.0"})
        )
        self.assertTrue(
            BLE_TRACKING.firmware_supports_tracking({"ble_proxy": True, "version": "2.2.0"})
        )

    def test_prune_stale_entities_removes_old_keeps_current_and_skips_ir_debug(self) -> None:
        removed_ids: list[str] = []
        reg_entries = [
            SimpleNamespace(
                entity_id="sensor.old_bthome",
                domain="sensor",
                unique_id="D0CF13E22268_bthome_devices",
            ),
            SimpleNamespace(
                entity_id="sensor.proxy_status",
                domain="sensor",
                unique_id="D0CF13E22268_ble_proxy_status",
            ),
            SimpleNamespace(
                entity_id="sensor.ir_debug",
                domain="sensor",
                unique_id="D0CF13E22268_ir_debug_last_tx",
            ),
            SimpleNamespace(
                entity_id="binary_sensor.unrelated",
                domain="binary_sensor",
                unique_id="D0CF13E22268_other",
            ),
        ]

        fake_reg = SimpleNamespace(async_remove=lambda eid: removed_ids.append(eid))
        ER_MOD.async_get = lambda hass: fake_reg
        ER_MOD.async_entries_for_config_entry = lambda reg, entry_id: reg_entries

        entry = SimpleNamespace(entry_id="e1", data={"device_id": "D0CF13E22268"})
        device = SimpleNamespace(
            device_info={"device_id": "D0CF13E22268", "ble_proxy": True},
            entities={"ble_proxy_status": {"id": "ble_proxy_status", "type": "sensor"}},
        )

        pruned = BLE_PROXY.async_prune_stale_entities(SimpleNamespace(), entry, device)
        self.assertEqual(pruned, ["sensor.old_bthome"])
        self.assertEqual(removed_ids, ["sensor.old_bthome"])

    def test_async_save_targets_builds_save_form(self) -> None:
        session = FakeSession(status=200, body="Saved")
        asyncio.run(
            BLE_TRACKING.async_save_targets(
                session,
                "192.168.1.20",
                [
                    {"label": "phone", "id": "uuid:0112233445566778899aabbccddeeff0"},
                    {"label": "keys", "id": "mac:aabbccddeeff"},
                ],
            )
        )
        self.assertEqual(len(session.calls), 1)
        url, form = session.calls[0]
        self.assertEqual(url, "http://192.168.1.20/action")
        self.assertEqual(
            form,
            {
                "save": "1",
                "l0": "phone",
                "i0": "uuid:0112233445566778899aabbccddeeff0",
                "l1": "keys",
                "i1": "mac:aabbccddeeff",
            },
        )

    def test_ble_proxy_manager_controls_end_to_end(self) -> None:
        class HomeAssistantError(Exception):
            pass

        ha = sys.modules.setdefault("homeassistant", ModuleType("homeassistant"))
        exc = sys.modules.setdefault(
            "homeassistant.exceptions", ModuleType("homeassistant.exceptions")
        )
        exc.HomeAssistantError = HomeAssistantError
        ha.exceptions = exc

        const_mod = sys.modules.setdefault(
            "homeassistant.const", ModuleType("homeassistant.const")
        )
        const_mod.CONF_HOST = "host"
        ha.const = const_mod

        reloads: list[str] = []
        created_tasks: list[object] = []

        class FakeRouterSession:
            def __init__(self) -> None:
                self.targets: list[dict[str, str]] = []
                self.scan_payload = (
                    '[{"proto":"Xiaomi","name":"SensorA","id":"AA:BB:CC:DD:EE:01","sug":"sensora","rssi":-38},'
                    '{"proto":"iBeacon","name":"","id":"01122334-4556-6778-899a-abbccddeeff0","sug":"phone","rssi":-49}]'
                )

            def post(self, url: str, data=None, timeout=None):
                d = dict(data or {})
                if d.get("scan") == "1":
                    return FakeResponse(200, self.scan_payload)
                if d.get("list") == "1":
                    import json

                    return FakeResponse(200, json.dumps(self.targets))
                if d.get("save") == "1":
                    next_targets = []
                    for i in range(4):
                        lbl = d.get(f"l{i}")
                        tid = d.get(f"i{i}")
                        if lbl and tid:
                            next_targets.append({"label": lbl, "id": tid})
                    self.targets = next_targets
                    return FakeResponse(200, "Saved")
                return FakeResponse(400, "Bad")

        router = FakeRouterSession()
        aio_mod = ModuleType("homeassistant.helpers.aiohttp_client")
        aio_mod.async_get_clientsession = lambda hass: router
        sys.modules["homeassistant.helpers"].aiohttp_client = aio_mod
        sys.modules["homeassistant.helpers.aiohttp_client"] = aio_mod

        bt_mod = ModuleType("homeassistant.components.bluetooth")
        bt_mod.async_discovered_service_info = lambda hass, connectable=False: []
        sys.modules.setdefault("homeassistant.components", ModuleType("homeassistant.components")).bluetooth = bt_mod
        sys.modules["homeassistant.components.bluetooth"] = bt_mod

        async def _run() -> None:
            def create_task(coro):
                coro.close()
                created_tasks.append(coro)
                return SimpleNamespace(done=lambda: True, cancel=lambda: None)

            hass = SimpleNamespace(
                async_create_task=create_task,
                config_entries=SimpleNamespace(async_reload=lambda eid: reloads.append(eid)),
            )
            entry = SimpleNamespace(entry_id="entry-t3", data={"host": "192.168.1.20"})
            device = SimpleNamespace(device_info={"ble_proxy": True, "version": "2.1.0"})

            mgr = BLE_TRACKING.BLEProxyManager(hass, entry, device, "D0:CF:13:E2:22:68")
            await mgr.async_initialize()

            self.assertEqual(
                mgr.nearby_options(),
                [
                    "SensorA · AA:BB:CC:DD:EE:01",
                    "iBeacon · 01122334-4556-6778-899a-abbccddeeff0",
                ],
            )
            self.assertEqual(mgr.tracked_options(), ["—"])

            # Select second option (iBeacon) and track with default suggested label
            self.assertTrue(
                mgr.select_nearby_option("iBeacon · 01122334-4556-6778-899a-abbccddeeff0")
            )
            await mgr.async_track_selected()
            self.assertEqual(
                mgr.tracked_options(),
                ["phone → uuid:0112233445566778899aabbccddeeff0"],
            )
            self.assertEqual(len(created_tasks), 1)

            # Invalid manual entry raises HomeAssistantError and does not save
            mgr.set_draft_label("badtest")
            mgr.set_draft_manual_id("not-an-id")
            with self.assertRaises(HomeAssistantError):
                await mgr.async_track_manual()

            # Valid manual entry saves and clears drafts
            mgr.set_draft_label("keys")
            mgr.set_draft_manual_id("11:22:33:44:55:66")
            await mgr.async_track_manual()
            self.assertEqual(mgr.draft_label, "")
            self.assertEqual(mgr.draft_manual_id, "")
            self.assertEqual(len(mgr.tracked_targets), 2)

            # Remove selected target removes from firmware
            mgr.select_tracked_option("phone → uuid:0112233445566778899aabbccddeeff0")
            await mgr.async_remove_selected_target()
            self.assertEqual(mgr.tracked_options(), ["keys → mac:112233445566"])

        asyncio.run(_run())

    def test_ble_proxy_entity_platforms_instantiate_cleanly(self) -> None:
        # Install minimal HA stubs required to import select.py, button.py, and text.py
        ha = sys.modules.setdefault("homeassistant", ModuleType("homeassistant"))
        comps = sys.modules.setdefault(
            "homeassistant.components", ModuleType("homeassistant.components")
        )
        ha.components = comps
        const_mod = sys.modules.setdefault("homeassistant.const", ModuleType("homeassistant.const"))
        const_mod.EntityCategory = SimpleNamespace(CONFIG="config")
        const_mod.CONF_HOST = "host"
        ha.const = const_mod

        class _BaseCoordEntity:
            def __init__(self, coordinator) -> None:
                self.coordinator = coordinator

            def async_write_ha_state(self) -> None:
                pass

        for mod_name, cls_name, extra in (
            ("homeassistant.components.select", "SelectEntity", {}),
            ("homeassistant.components.button", "ButtonEntity", {}),
            ("homeassistant.components.text", "TextEntity", {"TextMode": SimpleNamespace(TEXT="text")}),
            ("homeassistant.components.persistent_notification", "async_create", {}),
        ):
            m = ModuleType(mod_name)
            setattr(m, cls_name, type(cls_name, (), {}))
            for k, v in extra.items():
                setattr(m, k, v)
            sys.modules[mod_name] = m
            setattr(comps, mod_name.split(".")[-1], m)

        helpers = sys.modules.setdefault("homeassistant.helpers", ModuleType("homeassistant.helpers"))
        dr = ModuleType("homeassistant.helpers.device_registry")
        dr.DeviceInfo = dict
        helpers.device_registry = dr
        sys.modules["homeassistant.helpers.device_registry"] = dr

        ep = ModuleType("homeassistant.helpers.entity_platform")
        ep.AddConfigEntryEntitiesCallback = object
        helpers.entity_platform = ep
        sys.modules["homeassistant.helpers.entity_platform"] = ep

        uc = ModuleType("homeassistant.helpers.update_coordinator")
        uc.CoordinatorEntity = _BaseCoordEntity
        helpers.update_coordinator = uc
        sys.modules["homeassistant.helpers.update_coordinator"] = uc

        core = sys.modules.setdefault("homeassistant.core", ModuleType("homeassistant.core"))
        core.CALLBACK_TYPE = object
        core.HomeAssistant = object
        core.callback = lambda fn: fn

        ce = sys.modules.setdefault("homeassistant.config_entries", ModuleType("homeassistant.config_entries"))
        ce.ConfigEntry = object

        for sub in ("coordinator", "ir_manager"):
            full = f"{PACKAGE_NAME}.{sub}"
            m = ModuleType(full)
            m.SeeedHACoordinator = object
            m.IRMateManager = object
            sys.modules[full] = m

        created: dict[str, list[object]] = {}
        entry = SimpleNamespace(
            entry_id="e-ui",
            data={"connection_type": "wifi", "device_id": "D0CF13E22268", "host": "192.168.1.20"},
        )
        coordinator = SimpleNamespace(
            device=SimpleNamespace(
                connected=True,
                device_info={"name": "XIAO C5 5G BLE Proxy", "model": "XIAO ESP32-C5", "version": "2.1.0", "ble_proxy": True},
                add_discovery_callback=lambda cb: None,
            )
        )
        mgr = BLE_TRACKING.BLEProxyManager(SimpleNamespace(), entry, coordinator.device, "D0:CF:13:E2:22:68")
        mgr.nearby_rows = [
            {
                "name": "Tag1",
                "address": "11:22:33:44:55:66",
                "rssi": -42,
                "ibeacon": None,
                "track_id": "mac:112233445566",
                "suggest": "tag1",
            }
        ]
        mgr._selected_track_id = "mac:112233445566"
        hass = SimpleNamespace(
            data={
                "seeed_ha_discovery": {
                    "e-ui": {
                        "coordinator": coordinator,
                        "ble_proxy_manager": mgr,
                    }
                }
            }
        )

        for plat in ("select", "button", "text"):
            full = f"{PACKAGE_NAME}.{plat}"
            spec = importlib.util.spec_from_file_location(full, PACKAGE_PATH / f"{plat}.py")
            assert spec is not None and spec.loader is not None
            mod = importlib.util.module_from_spec(spec)
            sys.modules[full] = mod
            spec.loader.exec_module(mod)
            ents: list[object] = []
            asyncio.run(mod.async_setup_entry(hass, entry, lambda items: ents.extend(items)))
            created[plat] = ents

        self.assertEqual(len(created["select"]), 2)
        self.assertEqual(len(created["button"]), 4)
        self.assertEqual(len(created["text"]), 2)
        self.assertEqual(created["select"][0].options, ["Tag1 · 11:22:33:44:55:66"])
        self.assertEqual(created["select"][0].device_info["identifiers"], {("seeed_ha_discovery", "D0CF13E22268")})


if __name__ == "__main__":
    unittest.main()
