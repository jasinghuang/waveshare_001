#!/usr/bin/env python3
"""Render the actual firmware UI on macOS and run its host-side state/geometry tests."""
from pathlib import Path
import subprocess
from PIL import Image, ImageDraw

root = Path(__file__).resolve().parents[1]
out = root / "build" / "host"
out.mkdir(parents=True, exist_ok=True)
source = (root / "RoundOBD.ino").read_text()
(out / "ui_generated.inc").write_text(source[source.index("static constexpr int CX"):source.index("void setup()")])
subprocess.run(["clang++", "-std=c++17", "-O2", "-fsanitize=address,undefined",
                "-I", str(root / "tools" / "host"), "-I", str(root), "-I", str(out),
                str(root / "tools" / "host" / "preview.cpp"), "-x", "c++", str(root / "aa_fonts.c"),
                "-o", str(out / "preview")], check=True)
subprocess.run([str(out / "preview"), str(out)], check=True)
subprocess.run([str(out / "preview"), "--layout"], check=True)
subprocess.run(["clang++", "-std=c++17", "-O2", "-fsanitize=address,undefined",
                "-I", str(root / "tools" / "host" / "ble"), "-I", str(root / "tools" / "host"),
                "-I", str(root), str(root / "tools" / "host" / "ble_test.cpp"),
                "-o", str(out / "ble_test")], check=True)
subprocess.run([str(out / "ble_test")], check=True)
subprocess.run(["clang++", "-std=c++17", "-O2", "-fsanitize=address,undefined",
                "-I", str(root / "tools" / "host" / "transport"), "-I", str(root / "tools" / "host"),
                "-I", str(root), str(root / "tools" / "host" / "transport_test.cpp"),
                "-o", str(out / "transport_test")], check=True)
subprocess.run([str(out / "transport_test")], check=True)
hardware = (root / "hw_sys.cpp").read_text()
(out / "gps_transport_generated.inc").write_text(
    hardware[hardware.index("static std::atomic<uint32_t> sGpsPolls"):hardware.index("static double nmeaToDeg")]
    + hardware[hardware.index("enum class GpsIoResult"):hardware.index("// ES8311 + NS4150B PCM")])
subprocess.run(["clang++", "-std=c++17", "-O2", "-fsanitize=address,undefined",
                "-I", str(root / "tools" / "host"), "-I", str(root), "-I", str(out),
                str(root / "tools" / "host" / "gps_transport_test.cpp"),
                "-o", str(out / "gps_transport_test")], check=True)
subprocess.run([str(out / "gps_transport_test")], check=True)
subprocess.run(["python3", str(root / "tools" / "test_diagnostic_log.py")], check=True)
paths = sorted(out.glob("*.ppm"))
sheet = Image.new("RGB", (1300, ((len(paths) + 4) // 5) * 292), "#17191b")
for i, path in enumerate(paths):
    im = Image.open(path)
    im.save(path.with_suffix(".png"))
    im = im.resize((240, 240))
    mask = Image.new("L", im.size)
    ImageDraw.Draw(mask).ellipse((0, 0, 239, 239), fill=255)
    x, y = (i % 5) * 260 + 10, (i // 5) * 292 + 8
    sheet.paste(im, (x, y), mask)
    ImageDraw.Draw(sheet).text((x + 42, y + 246), path.stem, fill="white")
sheet.save(out / "contact-sheet.png")
print(out / "contact-sheet.png")
