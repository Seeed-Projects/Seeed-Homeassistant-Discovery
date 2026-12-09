"""Helpers for managing T3 BLE proxy tracking and nearby device views inside HA."""

from __future__ import annotations

import asyncio
import json
import re
from typing import TYPE_CHECKING, Any

if TYPE_CHECKING:
    import aiohttp

TRACK_MIN_FIRMWARE: tuple[int, int, int] = (2, 1, 0)
MAX_TRACKED = 4

_PREFIX_MAC = "mac:"
_PREFIX_UUID = "uuid:"
_PREFIX_IRK = "irk:"
_UUID_DASHED_RE = re.compile(
    r"^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$"
)
_HEX12_RE = re.compile(r"^[0-9a-f]{12}$")
_HEX32_RE = re.compile(r"^[0-9a-f]{32}$")


def firmware_supports_tracking(device_info: dict[str, Any] | None) -> bool:
    """Return True when the device is a BLE proxy with firmware >= 2.1.0."""
    if not isinstance(device_info, dict) or not device_info.get("ble_proxy"):
        return False

    raw_ver = str(device_info.get("version", "")).strip()
    if not raw_ver:
        return False

    parts_raw = raw_ver.split(".")
    if not 1 <= len(parts_raw) <= 3:
        return False

    nums: list[int] = []
    for part in parts_raw:
        if not part.isdigit():
            return False
        nums.append(int(part))
    while len(nums) < 3:
        nums.append(0)

    return (nums[0], nums[1], nums[2]) >= TRACK_MIN_FIRMWARE


def sanitize_label(raw: str) -> str:
    """Normalize a tracker label using the firmware's lowercase rule."""
    cleaned = raw.strip().lower()
    if not cleaned:
        return ""
    out: list[str] = []
    for ch in cleaned:
        if ("a" <= ch <= "z") or ("0" <= ch <= "9"):
            out.append(ch)
        else:
            out.append("_")
        if len(out) >= 16:
            break
    return "".join(out)


def normalize_target_id(raw: str) -> str | None:
    """Normalize a MAC, iBeacon UUID, or 32-hex IRK into firmware prefix form."""
    text = re.sub(r"\s+", "", raw or "").lower()
    if not text:
        return None

    forced: str | None = None
    body = text
    for prefix, kind in (
        (_PREFIX_MAC, "mac"),
        (_PREFIX_UUID, "uuid"),
        (_PREFIX_IRK, "irk"),
    ):
        if text.startswith(prefix):
            forced = kind
            body = text[len(prefix) :]
            break

    if not body:
        return None

    if _UUID_DASHED_RE.fullmatch(body):
        if forced not in (None, "uuid"):
            return None
        return f"uuid:{body.replace('-', '')}"

    if "-" in body:
        # Non-UUID dashed strings (e.g. AA-BB-CC-DD-EE-FF) are only valid as MACs.
        hex_only = body.replace("-", "")
        if _HEX12_RE.fullmatch(hex_only) and forced in (None, "mac"):
            return f"mac:{hex_only}"
        return None

    hex_only = body.replace(":", "")
    if _HEX12_RE.fullmatch(hex_only) and forced in (None, "mac"):
        return f"mac:{hex_only}"

    if _HEX32_RE.fullmatch(hex_only) and ":" not in body:
        if forced == "uuid":
            return f"uuid:{hex_only}"
        if forced in (None, "irk"):
            return f"irk:{hex_only}"

    return None


def parse_ibeacon_uuid(manufacturer_data: dict[int, bytes] | None) -> str | None:
    """Extract lowercase hyphenated iBeacon UUID from Apple manufacturer data."""
    if not isinstance(manufacturer_data, dict):
        return None
    payload = manufacturer_data.get(0x004C)
    if not isinstance(payload, (bytes, bytearray)) or len(payload) < 18:
        return None
    if payload[0] != 0x02 or payload[1] != 0x15:
        return None
    u = bytes(payload[2:18]).hex()
    return f"{u[0:8]}-{u[8:12]}-{u[12:16]}-{u[16:20]}-{u[20:32]}"


def _default_suggest(name: str, address: str, ibeacon: str | None) -> str:
    if name:
        label = sanitize_label(name)
        if any(ch.isalnum() for ch in label):
            return label
    if ibeacon:
        return "phone"
    clean_mac = address.replace(":", "").replace("-", "").lower()
    suffix = clean_mac[-4:] if len(clean_mac) >= 4 else "dev"
    return f"ble_{suffix}"


def build_nearby_rows(service_infos: Any, source: str) -> list[dict[str, Any]]:
    """Filter HA Bluetooth service infos to one proxy source and sort by RSSI."""
    dedup: dict[str, dict[str, Any]] = {}
    for info in service_infos or ():
        if getattr(info, "source", None) != source:
            continue
        address = str(getattr(info, "address", "")).strip().upper()
        if not address:
            continue
        rssi = int(getattr(info, "rssi", -127))
        raw_name = str(getattr(info, "name", "") or "").strip()
        if (
            not raw_name
            or raw_name.upper() == address
            or raw_name.replace("-", ":").upper() == address
        ):
            name = ""
        else:
            name = raw_name

        ibeacon = parse_ibeacon_uuid(getattr(info, "manufacturer_data", None))
        clean_mac = address.replace(":", "").replace("-", "").lower()
        track_id = (
            f"uuid:{ibeacon.replace('-', '')}" if ibeacon else f"mac:{clean_mac}"
        )
        key = ibeacon or address
        row = {
            "name": name,
            "address": address,
            "rssi": rssi,
            "ibeacon": ibeacon,
            "track_id": track_id,
            "suggest": _default_suggest(name, address, ibeacon),
        }
        prev = dedup.get(key)
        if prev is None or rssi > prev["rssi"]:
            dedup[key] = row

    rows = sorted(dedup.values(), key=lambda item: item["rssi"], reverse=True)
    return rows[:30]


def format_nearby_markdown(rows: list[dict[str, Any]]) -> str:
    """Format nearby BLE rows as a Markdown table for the HA options dialog."""
    if not rows:
        return "No nearby BLE devices have been reported yet."

    lines = [
        "| Device | Address / iBeacon | Signal |",
        "| --- | --- | --- |",
    ]
    for row in rows:
        name = str(row.get("name") or "").replace("|", " ").strip()
        ibeacon = row.get("ibeacon")
        addr = str(row.get("address") or "").strip()
        if not name:
            name = "iBeacon" if ibeacon else "BLE Device"
        ident = str(ibeacon or addr)
        rssi = int(row.get("rssi", -127))
        lines.append(f"| {name} | `{ident}` | {rssi} dBm |")
    return "\n".join(lines)


async def async_fetch_targets(
    session: aiohttp.ClientSession, host: str
) -> list[dict[str, str]]:
    """Fetch currently configured tracked targets from the T3 device."""
    url = f"http://{host}/action"
    timeout_kw: dict[str, Any] = {}
    try:
        import aiohttp

        timeout_kw["timeout"] = aiohttp.ClientTimeout(total=10)
    except ImportError:
        pass
    async with session.post(url, data={"list": "1"}, **timeout_kw) as resp:
        text = await resp.text()
        if resp.status != 200:
            raise RuntimeError(f"HTTP {resp.status}: {text}")
    raw = json.loads(text)
    if not isinstance(raw, list):
        return []
    targets: list[dict[str, str]] = []
    for item in raw:
        if isinstance(item, dict):
            label = str(item.get("label", "")).strip()
            target_id = str(item.get("id", "")).strip()
            if label and target_id:
                targets.append({"label": label, "id": target_id})
    return targets[:MAX_TRACKED]


async def async_save_targets(
    session: aiohttp.ClientSession, host: str, targets: list[dict[str, str]]
) -> None:
    """Save tracked targets to the T3 device and trigger its restart."""
    form: dict[str, str] = {"save": "1"}
    for idx, item in enumerate(targets[:MAX_TRACKED]):
        form[f"l{idx}"] = str(item["label"])
        form[f"i{idx}"] = str(item["id"])

    url = f"http://{host}/action"
    timeout_kw: dict[str, Any] = {}
    try:
        import aiohttp

        timeout_kw["timeout"] = aiohttp.ClientTimeout(total=10)
    except ImportError:
        pass
    async with session.post(url, data=form, **timeout_kw) as resp:
        if resp.status != 200:
            body = await resp.text()
            raise RuntimeError(f"HTTP {resp.status}: {body}")


async def async_fetch_firmware_scan(
    session: aiohttp.ClientSession, host: str
) -> list[dict[str, Any]]:
    """Fetch nearby BLE rows directly from the T3 HTTP scan endpoint."""
    url = f"http://{host}/action"
    timeout_kw: dict[str, Any] = {}
    try:
        import aiohttp

        timeout_kw["timeout"] = aiohttp.ClientTimeout(total=10)
    except ImportError:
        pass
    async with session.post(url, data={"scan": "1"}, **timeout_kw) as resp:
        text = await resp.text()
        if resp.status != 200:
            raise RuntimeError(f"HTTP {resp.status}: {text}")
    raw = json.loads(text)
    if not isinstance(raw, list):
        return []

    rows: list[dict[str, Any]] = []
    for item in raw:
        if not isinstance(item, dict):
            continue
        ident = str(item.get("id", "")).strip()
        if not ident:
            continue
        is_ibeacon = item.get("proto") == "iBeacon" or "-" in ident
        ibeacon = ident.lower() if is_ibeacon else None
        address = "" if is_ibeacon else ident.upper()
        name = str(item.get("name", "") or "").strip()
        rssi = int(item.get("rssi", -127))
        track_id = (
            f"uuid:{ibeacon.replace('-', '')}"
            if ibeacon
            else f"mac:{address.replace(':', '').lower()}"
        )
        sug = str(item.get("sug", "")).strip() or _default_suggest(
            name, address, ibeacon
        )
        rows.append(
            {
                "name": name,
                "address": address,
                "rssi": rssi,
                "ibeacon": ibeacon,
                "track_id": track_id,
                "suggest": sug,
            }
        )
    rows.sort(key=lambda item: item["rssi"], reverse=True)
    return rows[:30]


def merge_nearby_rows(
    primary: list[dict[str, Any]], secondary: list[dict[str, Any]]
) -> list[dict[str, Any]]:
    """Merge HA Bluetooth cache rows and firmware HTTP scan rows by track_id."""
    merged: dict[str, dict[str, Any]] = {}
    for src_list in (primary, secondary):
        for item in src_list:
            tid = str(item.get("track_id", "")).strip()
            if not tid:
                continue
            prev = merged.get(tid)
            if prev is None:
                merged[tid] = dict(item)
                continue
            if not prev.get("name") and item.get("name"):
                prev["name"] = item["name"]
            if not prev.get("address") and item.get("address"):
                prev["address"] = item["address"]
            if int(item.get("rssi", -127)) > int(prev.get("rssi", -127)):
                prev["rssi"] = int(item.get("rssi", -127))
    rows = sorted(merged.values(), key=lambda item: int(item.get("rssi", -127)), reverse=True)
    return rows[:30]


def format_nearby_option(row: dict[str, Any]) -> str:
    """Build a stable SelectEntity option label (without live RSSI jitter)."""
    name = str(row.get("name") or "").strip()
    ibeacon = row.get("ibeacon")
    addr = str(row.get("address") or "").strip()
    prefix = name or ("iBeacon" if ibeacon else "BLE")
    ident = str(ibeacon or addr)
    return f"{prefix} · {ident}"


def format_target_option(target: dict[str, str]) -> str:
    """Format one tracked target as a stable SelectEntity option label."""
    return f"{target['label']} → {target['id']}"


class BLEProxyManager:
    """Coordinates device-page controls (nearby scanner + tracking) for a T3 node."""

    def __init__(
        self,
        hass: Any,
        entry: Any,
        device: Any,
        proxy_source: str,
    ) -> None:
        """Initialize the runtime BLE proxy control state."""
        self.hass = hass
        self.entry = entry
        self.device = device
        self.proxy_source = proxy_source
        self._listeners: list[Any] = []

        self.nearby_rows: list[dict[str, Any]] = []
        self._selected_track_id: str | None = None
        self.tracked_targets: list[dict[str, str]] = []
        self._selected_tracked_label: str | None = None
        self.draft_label: str = ""
        self.draft_manual_id: str = ""
        self._reload_task: asyncio.Task[Any] | None = None
        self._fw_rows: list[dict[str, Any]] = []

    def add_update_listener(self, callback: Any):
        """Subscribe an entity to control state updates."""
        self._listeners.append(callback)

        def _remove() -> None:
            if callback in self._listeners:
                self._listeners.remove(callback)

        return _remove

    def _notify_listeners(self) -> None:
        for cb in tuple(self._listeners):
            try:
                cb()
            except Exception:
                pass

    def supports_tracking(self) -> bool:
        """Return True if the connected node firmware supports HA-side tracking."""
        return firmware_supports_tracking(getattr(self.device, "device_info", None))

    def _get_session_and_host(self) -> tuple[Any, str]:
        from homeassistant.const import CONF_HOST
        from homeassistant.helpers.aiohttp_client import async_get_clientsession

        host = str(self.entry.data.get(CONF_HOST, "")).strip()
        return async_get_clientsession(self.hass), host

    async def async_initialize(self) -> None:
        """Warm up nearby scan and tracked target state without blocking setup."""
        await self.async_refresh(include_targets=True)

    async def async_refresh(self, *, include_targets: bool = True) -> None:
        """Refresh nearby BLE devices and tracked targets from HA + device HTTP."""
        ha_rows: list[dict[str, Any]] = []
        try:
            from homeassistant.components.bluetooth import (
                async_discovered_service_info,
            )

            infos = async_discovered_service_info(self.hass, connectable=False)
            ha_rows = build_nearby_rows(infos, self.proxy_source)
        except Exception:
            pass

        fw_rows: list[dict[str, Any]] = []
        session, host = self._get_session_and_host()
        if host:
            try:
                fw_rows = await async_fetch_firmware_scan(session, host)
                self._fw_rows = fw_rows
            except Exception:
                fw_rows = self._fw_rows
        else:
            fw_rows = self._fw_rows

        self.nearby_rows = merge_nearby_rows(ha_rows, fw_rows)
        valid_ids = {row["track_id"] for row in self.nearby_rows}
        if self._selected_track_id not in valid_ids:
            self._selected_track_id = (
                self.nearby_rows[0]["track_id"] if self.nearby_rows else None
            )

        if include_targets and host and self.supports_tracking():
            try:
                self.tracked_targets = await async_fetch_targets(session, host)
            except Exception:
                pass
        valid_labels = {item["label"] for item in self.tracked_targets}
        if self._selected_tracked_label not in valid_labels:
            self._selected_tracked_label = (
                self.tracked_targets[0]["label"] if self.tracked_targets else None
            )

        self._notify_listeners()

    def sync_from_ha_cache(self, *, notify: bool = True) -> None:
        """Merge latest HA Bluetooth advertisements without issuing HTTP requests."""
        ha_rows: list[dict[str, Any]] = []
        try:
            from homeassistant.components.bluetooth import (
                async_discovered_service_info,
            )

            infos = async_discovered_service_info(self.hass, connectable=False)
            ha_rows = build_nearby_rows(infos, self.proxy_source)
        except Exception:
            return
        if not ha_rows and not self._fw_rows:
            return
        self.nearby_rows = merge_nearby_rows(ha_rows, self._fw_rows)
        valid_ids = {row["track_id"] for row in self.nearby_rows}
        if self._selected_track_id not in valid_ids:
            self._selected_track_id = (
                self.nearby_rows[0]["track_id"] if self.nearby_rows else None
            )
        if notify:
            self._notify_listeners()

    def nearby_option_map(self) -> dict[str, dict[str, Any]]:
        """Return mapping from stable dropdown label to nearby row dict."""
        mapping: dict[str, dict[str, Any]] = {}
        for row in self.nearby_rows:
            opt = format_nearby_option(row)
            if opt not in mapping:
                mapping[opt] = row
        return mapping

    def nearby_options(self) -> list[str]:
        """Return SelectEntity options for nearby BLE devices."""
        opts = list(self.nearby_option_map().keys())
        return opts or ["—"]

    def current_nearby_option(self) -> str:
        """Return the currently selected nearby BLE option label."""
        for opt, row in self.nearby_option_map().items():
            if row["track_id"] == self._selected_track_id:
                return opt
        opts = self.nearby_options()
        return opts[0] if opts else "—"

    def selected_nearby_row(self) -> dict[str, Any] | None:
        """Return the row dict for the currently selected nearby BLE device."""
        for row in self.nearby_rows:
            if row["track_id"] == self._selected_track_id:
                return row
        return self.nearby_rows[0] if self.nearby_rows else None

    def select_nearby_option(self, option: str) -> bool:
        """Update the selected nearby BLE device from a dropdown choice."""
        row = self.nearby_option_map().get(option)
        if row is None:
            return False
        self._selected_track_id = row["track_id"]
        self._notify_listeners()
        return True

    def tracked_options(self) -> list[str]:
        """Return SelectEntity options for currently tracked targets."""
        if not self.tracked_targets:
            return ["—"]
        return [format_target_option(item) for item in self.tracked_targets]

    def current_tracked_option(self) -> str:
        """Return the currently selected tracked target option label."""
        for item in self.tracked_targets:
            if item["label"] == self._selected_tracked_label:
                return format_target_option(item)
        return self.tracked_options()[0]

    def select_tracked_option(self, option: str) -> bool:
        """Update the selected tracked target from a dropdown choice."""
        for item in self.tracked_targets:
            if format_target_option(item) == option:
                self._selected_tracked_label = item["label"]
                self._notify_listeners()
                return True
        return False

    def set_draft_label(self, value: str) -> None:
        """Store the user-entered tracking label draft."""
        self.draft_label = value
        self._notify_listeners()

    def set_draft_manual_id(self, value: str) -> None:
        """Store the user-entered MAC / iBeacon UUID / IRK draft."""
        self.draft_manual_id = value
        self._notify_listeners()

    def _schedule_reload(self) -> None:
        async def _delayed_reload() -> None:
            await asyncio.sleep(8.0)
            await self.hass.config_entries.async_reload(self.entry.entry_id)

        if self._reload_task is not None and not self._reload_task.done():
            self._reload_task.cancel()
        self._reload_task = self.hass.async_create_task(_delayed_reload())

    async def _async_commit_targets(self, new_targets: list[dict[str, str]]) -> None:
        session, host = self._get_session_and_host()
        if not host:
            raise ValueError("Missing device host")
        await async_save_targets(session, host, new_targets)
        self.tracked_targets = list(new_targets[:MAX_TRACKED])
        self._selected_tracked_label = (
            self.tracked_targets[0]["label"] if self.tracked_targets else None
        )
        self._notify_listeners()
        self._schedule_reload()

    async def async_track_selected(self) -> None:
        """Add the currently selected nearby BLE device to tracked targets."""
        from homeassistant.exceptions import HomeAssistantError

        if not self.supports_tracking():
            raise HomeAssistantError("Upgrade T3 firmware to v2.1.0+ to manage tracking")

        session, host = self._get_session_and_host()
        if host:
            self.tracked_targets = await async_fetch_targets(session, host)

        if len(self.tracked_targets) >= MAX_TRACKED:
            raise HomeAssistantError(f"Already tracking the maximum of {MAX_TRACKED} devices")

        row = self.selected_nearby_row()
        if row is None:
            raise HomeAssistantError("No nearby BLE device selected. Click Refresh first.")

        final_label = (
            sanitize_label(self.draft_label)
            if self.draft_label.strip()
            else row["suggest"]
        )
        if not final_label:
            raise HomeAssistantError("Enter a valid tracking label")
        if any(t["label"] == final_label for t in self.tracked_targets):
            raise HomeAssistantError(f"Label '{final_label}' is already tracked")

        norm_id = normalize_target_id(row["track_id"])
        if not norm_id:
            raise HomeAssistantError("Selected BLE device has no trackable ID")

        await self._async_commit_targets(
            [*self.tracked_targets, {"label": final_label, "id": norm_id}]
        )
        self.draft_label = ""
        self._notify_listeners()

    async def async_track_manual(self) -> None:
        """Validate draft label + manual ID inputs and save to the T3 node."""
        from homeassistant.exceptions import HomeAssistantError

        if not self.supports_tracking():
            raise HomeAssistantError("Upgrade T3 firmware to v2.1.0+ to manage tracking")

        label = sanitize_label(self.draft_label)
        norm_id = normalize_target_id(self.draft_manual_id)
        if not label:
            raise HomeAssistantError("Enter a tracking label before adding")
        if not norm_id:
            raise HomeAssistantError(
                "Enter a valid MAC (AA:BB:CC:DD:EE:FF), hyphenated iBeacon UUID, or 32-hex IRK"
            )

        session, host = self._get_session_and_host()
        if host:
            self.tracked_targets = await async_fetch_targets(session, host)

        if len(self.tracked_targets) >= MAX_TRACKED:
            raise HomeAssistantError(f"Already tracking the maximum of {MAX_TRACKED} devices")
        if any(t["label"] == label for t in self.tracked_targets):
            raise HomeAssistantError(f"Label '{label}' is already tracked")

        await self._async_commit_targets(
            [*self.tracked_targets, {"label": label, "id": norm_id}]
        )
        self.draft_label = ""
        self.draft_manual_id = ""
        self._notify_listeners()

    async def async_remove_selected_target(self) -> None:
        """Remove the currently selected tracked target from the T3 node."""
        from homeassistant.exceptions import HomeAssistantError

        if not self.supports_tracking():
            raise HomeAssistantError("Upgrade T3 firmware to v2.1.0+ to manage tracking")

        session, host = self._get_session_and_host()
        if host:
            self.tracked_targets = await async_fetch_targets(session, host)

        if not self.tracked_targets:
            raise HomeAssistantError("No tracked BLE devices to remove")

        target_label = self._selected_tracked_label or self.tracked_targets[0]["label"]
        remaining = [t for t in self.tracked_targets if t["label"] != target_label]
        await self._async_commit_targets(remaining)
