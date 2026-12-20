#!/usr/bin/env zsh
set -e
export PATH="/opt/homebrew/bin:$PATH"
source "$HOME/esp/esp-idf/export.sh"

PORT="${1:-/dev/cu.usbmodem1101}"
cd "$(dirname "$0")"

idf.py set-target esp32s3
idf.py build
idf.py -p "$PORT" flash

# Work around macOS native USB-Serial/JTAG leaving chip in boot:0x23 DOWNLOAD mode
python -m esptool --chip esp32s3 --port "$PORT" --before no-reset --after watchdog-reset read_mac >/dev/null 2>&1 || true
echo "=== RoundOBD-IDF flashed and booted cleanly on $PORT ==="
