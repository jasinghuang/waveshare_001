#!/usr/bin/env bash
set -euo pipefail

DIR="$(cd "$(dirname "$0")" && pwd)"
FQBN="esp32:esp32:esp32s3:CDCOnBoot=cdc,FlashSize=16M,PSRAM=opi,PartitionScheme=app3M_fat9M_16MB"
PORT="${1:-$(ls /dev/cu.usbmodem* 2>/dev/null | head -n 1 || true)}"

if [[ -z "$PORT" ]]; then
  echo "ERROR: No /dev/cu.usbmodem* port found. Connect the ESP32-S3-Touch-AMOLED-1.75-G via USB-C." >&2
  exit 1
fi

echo "==> Compiling RoundOBD..."
arduino-cli compile --fqbn "$FQBN" --output-dir "$DIR/build" "$DIR"

echo "==> Uploading to $PORT..."
arduino-cli upload -p "$PORT" --fqbn "$FQBN" --input-dir "$DIR/build" "$DIR"

# Workaround: on macOS + ESP32-S3 native USB-Serial/JTAG, esptool's default RTS
# hard-reset can leave boot:0x23 (DOWNLOAD(USB/UART0)) latched until power cycle.
# Issuing a watchdog reset guarantees immediate SPI Flash boot.
ESPTOOL="$(find "$HOME/Library/Arduino15/packages/esp32/tools/esptool_py" -name esptool -type f 2>/dev/null | head -n 1 || true)"
if [[ -n "$ESPTOOL" ]]; then
  echo "==> Booting firmware via watchdog-reset..."
  "$ESPTOOL" --chip esp32s3 --port "$PORT" --before no-reset --after watchdog-reset read-mac >/dev/null 2>&1 || true
fi

echo "==> Done! RoundOBD is now running on $PORT."
