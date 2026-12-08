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
