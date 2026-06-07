#!/bin/bash
# USB serial full flash burn for PR 2
# Required: ESP32-CAM connected via USB, CH340/CP2102 driver installed
# Usage:   bash tools/burn_via_usb.sh COM5
#          (or COM3/COM6/etc — check Device Manager)

set -e
PORT="${1:-COM5}"
ESPTOOL="C:/Users/Leon/.platformio/packages/tool-esptoolpy/esptool.py"
PYTHON="python"

cd "$(dirname "$0")/.."
WORKTREE_ROOT="$(pwd)"

ARTIFACTS=".pio/build/esp32cam"
BOOTLOADER="$ARTIFACTS/bootloader.bin"
PARTITIONS="$ARTIFACTS/partitions.bin"
FIRMWARE="$ARTIFACTS/firmware.bin"
LITTLEFS="$ARTIFACTS/littlefs.bin"

echo "=== Pre-flight checks ==="
for f in "$BOOTLOADER" "$PARTITIONS" "$FIRMWARE" "$LITTLEFS"; do
    if [ ! -f "$f" ]; then
        echo "ERROR: $f not found. Run: pio run -e esp32cam"
        exit 1
    fi
    echo "  OK: $f ($(stat -c%s "$f") bytes)"
done

echo ""
echo "=== Step 1: Erase flash (CHANGED partition table — full erase required) ==="
echo "Command: $PYTHON $ESPTOOL --chip esp32 --port $PORT erase_flash"
read -p "Press Enter to continue (Ctrl+C to abort)..."

$PYTHON "$ESPTOOL" --chip esp32 --port $PORT erase_flash

echo ""
echo "=== Step 2: Write bootloader, partitions, app, littlefs ==="
$PYTHON "$ESPTOOL" --chip esp32 --port $PORT --baud 460800 \
    --before default_reset \
    --after hard_reset \
    write_flash \
    0x1000   "$BOOTLOADER" \
    0x8000   "$PARTITIONS" \
    0x10000  "$FIRMWARE" \
    0x290000 "$LITTLEFS"

echo ""
echo "=== Done! Device should reboot into new firmware. ==="
echo "Check:  curl http://192.168.1.10/api/sysinfo"
echo "  - 'built' field should be: $(grep -o '[A-Z][a-z]*  *[0-9]\{1,2\} 2026' .pio/build/esp32cam/firmware.elf | head -1)"
echo "  - 'web_version' should be from new littlefs bundle"
echo ""
echo "Then open http://192.168.1.10/panel_settings in browser for full acceptance test."
