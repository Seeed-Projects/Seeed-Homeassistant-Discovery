#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
SUITE_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
REPO_ROOT="$(cd "$SUITE_DIR/.." && pwd)"
FLASHER_SUITE_DIR="$REPO_ROOT/docs/flasher/firmware/XIAO_ESP32C5_Suite"
IDF_CACHE="${D4_IDF_BUILD_PATH:-$HOME/.cache/xiao-c5-idf-builds}"
IDF_EXPORT="${IDF_EXPORT_SCRIPT:-$HOME/esp/esp-idf/export.sh}"

BUILD_ITEMS=(
  "firmware/t1-zigbee-5g-gateway:t1-zb5g"
  "firmware/t1-zigbee-usb-coord:t1-zbcoord"
  "firmware/t2-thread-usb-rcp:t2-rcp"
  "firmware/t3-ble-5g-proxy:t3-ble"
  "firmware/t4-thread-5g-otbr:t4-otbr"
  "firmware/t5-espnow-5g-bridge:t5-espnow"
  "firmware/t6-zigbee-repeater:t6-zbrep"
  "firmware/t7-thread-repeater:t7-threp"
  "firmware/t8-wifi-csi-motion:t8-csi"
  "firmware/t9-rf-spectrum-doctor:t9-spectrum"
  "examples/espnow-5g-button:espnow-btn"
)

if [[ "${1:-}" == "--build" ]]; then
  SUITE_LINK="$HOME/.cache/xiao-c5-suite-src"
  ln -sfn "$SUITE_DIR" "$SUITE_LINK"
  # shellcheck disable=SC1090
  source "$IDF_EXPORT" >/dev/null 2>&1
  for pair in "${BUILD_ITEMS[@]}"; do
    rel_src="${pair%%:*}"
    bname="${pair##*:}"
    echo "=== Building $rel_src -> $IDF_CACHE/$bname ==="
    idf.py -C "$SUITE_LINK/$rel_src" -B "$IDF_CACHE/$bname" -DIDF_TARGET=esp32c5 build
    (cd "$IDF_CACHE/$bname" && python -m esptool --chip esp32c5 merge-bin -o firmware.factory.bin @flash_args)
  done
fi

ROLES=(
  "T1_Zigbee_5G_Gateway|$IDF_CACHE/t1-zb5g/firmware.factory.bin|XIAO C5 5G Zigbee 3.0 Direct Gateway|20|seeed_ha_discovery|1.0.10"
  "T1_Zigbee_USB_Coord|$IDF_CACHE/t1-zbcoord/firmware.factory.bin|XIAO C5 USB Zigbee 3.0 Coordinator|0|"
  "T2_Thread_USB_RCP|$IDF_CACHE/t2-rcp/firmware.factory.bin|XIAO C5 USB Thread Spinel RCP|0|"
  "T3_BLE_5G_Proxy|$IDF_CACHE/t3-ble/firmware.factory.bin|XIAO C5 5G Bluetooth Proxy|20|seeed_ha_discovery|2.1.2"
  "T4_Thread_5G_OTBR|$IDF_CACHE/t4-otbr/firmware.factory.bin|XIAO C5 5G Thread Border Router|20|seeed_ha_discovery|1.0.3"
  "T5_ESPNOW_5G_Bridge|$IDF_CACHE/t5-espnow/firmware.factory.bin|XIAO C5 5G ESP-NOW Bridge|20|seeed_ha_discovery|1.1.4"
  "T6_Zigbee_Repeater|$IDF_CACHE/t6-zbrep/firmware.factory.bin|XIAO C5 Zigbee 3.0 Range Extender|0|"
  "T7_Thread_Repeater|$IDF_CACHE/t7-threp/firmware.factory.bin|XIAO C5 Thread Range Extender|20|seeed_ha_discovery|1.1.0"
  "T8_WiFi_CSI_Motion|$IDF_CACHE/t8-csi/firmware.factory.bin|XIAO C5 Sensorless Wi-Fi Wave Motion|20|seeed_ha_discovery|1.0.4"
  "T9_RF_Spectrum_Doctor|$IDF_CACHE/t9-spectrum/firmware.factory.bin|XIAO C5 Dual-Band RF Spectrum Doctor|20|seeed_ha_discovery|1.0.2"
  "ESPNOW_5G_Button|$IDF_CACHE/espnow-btn/firmware.factory.bin|XIAO C5 5G ESP-NOW Wireless Button|0||1.1.1"
)

mkdir -p "$FLASHER_SUITE_DIR"

for entry in "${ROLES[@]}"; do
  IFS='|' read -r folder bin_src title improv_wait ha_domain version <<< "$entry"
  if [[ ! -f "$bin_src" ]]; then
    echo "Missing binary for $folder: $bin_src (run with --build first)" >&2
    exit 1
  fi

  dest_dir="$FLASHER_SUITE_DIR/$folder"
  mkdir -p "$dest_dir"
  cp "$bin_src" "$dest_dir/firmware.factory.bin"
  bin_hash="$(shasum -a 256 "$dest_dir/firmware.factory.bin" | cut -c1-8)"

  domain_line=""
  if [[ -n "$ha_domain" ]]; then
    domain_line="  \"home_assistant_domain\": \"$ha_domain\","
  fi

  cat > "$dest_dir/manifest.json" <<EOF
{
  "name": "$title",
  "version": "${version:-1.0.0}",
$domain_line
  "funding_url": "https://www.seeedstudio.com/",
  "new_install_prompt_erase": true,
  "new_install_improv_wait_time": $improv_wait,
  "builds": [
    {
      "chipFamily": "ESP32-C5",
      "parts": [
        { "path": "firmware.factory.bin?v=$bin_hash", "offset": 0 }
      ]
    }
  ]
}
EOF
  printf "Synced %-24s <- %s (%s)\n" "$folder" "$(basename "$bin_src")" "$(du -h "$dest_dir/firmware.factory.bin" | awk '{print $1}')"
done
