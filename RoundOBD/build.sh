#!/usr/bin/env bash
set -euo pipefail
DIR="$(cd "$(dirname "$0")" && pwd)"
FQBN="esp32:esp32:esp32s3:CDCOnBoot=cdc,FlashSize=16M,PSRAM=opi,PartitionScheme=app3M_fat9M_16MB"
python3 - "$DIR" <<'PY'
from pathlib import Path
import sys, time
import subprocess, shutil
root = Path(sys.argv[1])
(root / "build_info.h").write_text(f"#pragma once\n#define FW_BUILD_EPOCH {int(time.time())}UL\n")
properties = subprocess.check_output(["arduino-cli", "compile", "--fqbn",
    "esp32:esp32:esp32s3", "--show-properties", str(root)], text=True)
platform = Path(next(line.split("=",1)[1] for line in properties.splitlines()
                     if line.startswith("runtime.platform.path=")))
if platform.name != "3.3.10":
    raise SystemExit("RoundOBD requires Arduino-ESP32 3.3.10")
source = platform / "libraries" / "BLE"
local = root / "build" / "deps" / "BLE"
shutil.copytree(source, local, dirs_exist_ok=True)
shutil.copy2(root / "patches" / "arduino_ble_client" / "BLEClient.cpp", local / "src" / "BLEClient.cpp")
PY
arduino-cli compile --fqbn "$FQBN" --library "$DIR/build/deps/BLE" --output-dir "$DIR/build" "$DIR"
printf '\nFirmware: %s\nFlash address: 0x0\n' "$DIR/build/RoundOBD.ino.merged.bin"
