#!/usr/bin/env python3
"""Capture USB logs on macOS/Linux without requesting a DTR/RTS reset."""
import codecs
import datetime
import os
from pathlib import Path
import select
import sys
import termios
import time

if len(sys.argv) != 2:
    raise SystemExit("Usage: python3 monitor.py /dev/cu.usbmodemXXXX")
path = Path(f"RoundOBD-{datetime.datetime.now():%Y%m%d-%H%M%S}.log")
fd = os.open(sys.argv[1], os.O_RDONLY | os.O_NOCTTY | os.O_NONBLOCK)
previous = termios.tcgetattr(fd)
try:
    settings = termios.tcgetattr(fd)
    settings[0] = settings[1] = settings[3] = 0
    settings[2] = termios.CLOCAL | termios.CREAD | termios.CS8
    settings[4] = settings[5] = termios.B115200
    settings[6][termios.VMIN] = settings[6][termios.VTIME] = 0
    termios.tcsetattr(fd, termios.TCSANOW, settings)
    decoder = codecs.getincrementaldecoder("utf-8")("replace")
    deadline = time.monotonic() + 90
    print(f"Recording for 90 seconds. Ctrl-C stops early. Log: {path.resolve()}", flush=True)
    with path.open("wb") as log:
        while time.monotonic() < deadline:
            if not select.select([fd], [], [], 0.25)[0]:
                continue
            data = os.read(fd, 8192)
            if not data:
                break
            log.write(data)
            log.flush()
            print(decoder.decode(data), end="", flush=True)
except KeyboardInterrupt:
    pass
finally:
    try:
        termios.tcsetattr(fd, termios.TCSANOW, previous)
    except OSError:
        pass
    os.close(fd)
    print(f"\nSaved: {path.resolve()}")
