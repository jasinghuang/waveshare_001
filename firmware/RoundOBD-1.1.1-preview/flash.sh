#!/usr/bin/env bash
set -euo pipefail
DIR="$(cd "$(dirname "$0")" && pwd)"
PORT="${1:-}"
if [[ -z "$PORT" ]]; then
  shopt -s nullglob
  ports=(/dev/cu.usbmodem* /dev/ttyACM*)
  if [[ ${#ports[@]} != 1 ]]; then
    echo "Connect the board and specify its port: ./flash.sh /dev/cu.usbmodemXXXX" >&2
    exit 1
  fi
  PORT="${ports[0]}"
fi
IMAGE="$DIR/RoundOBD-1.1.1-preview-ESP32S3-175G-full.bin"
if [[ ! -f "$IMAGE" ]]; then echo "Missing firmware: $IMAGE" >&2; exit 1; fi
if command -v esptool >/dev/null 2>&1; then
  FLASHER=(esptool)
elif python3 -c 'import esptool' >/dev/null 2>&1; then
  FLASHER=(python3 -m esptool)
else
  ESPTOOL="$(find "$HOME/Library/Arduino15/packages/esp32/tools/esptool_py" -type f -name esptool 2>/dev/null | head -n 1 || true)"
  if [[ -z "$ESPTOOL" ]]; then
    echo "Install esptool >=5 in a Python environment, or use the Arduino-ESP32 bundled esptool." >&2
    exit 1
  fi
  FLASHER=("$ESPTOOL")
fi
printf 'Writing full 16MB image to %s. Existing flash settings/files will be replaced.\n' "$PORT"
"${FLASHER[@]}" --chip esp32s3 --port "$PORT" --baud 921600 --after watchdog-reset write-flash 0x0 "$IMAGE"
echo "Flash command completed. Check the screen and serial boot log."
