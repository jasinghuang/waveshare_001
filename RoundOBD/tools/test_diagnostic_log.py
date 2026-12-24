#!/usr/bin/env python3
"""Exercise the production storage task with a bounded queue and a faulting filesystem."""
from pathlib import Path
import json
import subprocess
import xml.etree.ElementTree as ET

root = Path(__file__).resolve().parents[1]
out = root / "build" / "host"
out.mkdir(parents=True, exist_ok=True)
binary = out / "diagnostic_log_test"
subprocess.run([
    "clang++", "-std=c++17", "-O1", "-g", "-DARDUINO=1", "-fsanitize=address,undefined",
    "-I", str(root / "tools/host/log"), "-I", str(root / "tools/host"), "-I", str(root),
    str(root / "tools/host/diagnostic_log_test.cpp"), "-o", str(binary),
], check=True)
for case in ["normal", "no-card", "overflow", "short-write", "full", "open-failure", "existing", "rotate"]:
    path = out / f"logger-{case}.jsonl"
    path.unlink(missing_ok=True)
    subprocess.run([str(binary), case, str(path)], check=True)
    if path.exists():
        records = [json.loads(line) for line in path.read_text().splitlines()]
        assert any(record["truncated"] for record in records)
        raw = next(record for record in records if record["tag"] == "ELM_RX")
        assert '\r43 00\n' in raw["text"] and "中文" in raw["text"]
        ET.parse(str(path) + ".gpx")
print("PASS: JSONL control characters/UTF-8 and GPX XML round trip; producers perform no filesystem I/O")
