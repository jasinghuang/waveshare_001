#!/usr/bin/env python3
"""Copy RoundOBD TF log snapshots over native USB CDC on macOS/Linux."""
import argparse
import glob
import os
from pathlib import Path
import re
import select
import shutil
import termios
import time
import tty
import zlib

def pull(port, directory):
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    old = termios.tcgetattr(fd)
    buf = bytearray()

    deadline = time.monotonic()+12

    def fill():
        if time.monotonic()>deadline:
            raise TimeoutError("Check board version and USB connection, then rerun to resume")
        if not select.select([fd], [], [], 5)[0]:
            raise TimeoutError("USB response timed out")
        data = os.read(fd, 65536)
        if not data:
            raise OSError("USB disconnected")
        buf.extend(data)

    def line():
        while b'\n' not in buf:
            fill()
        n = buf.index(10) + 1
        data = bytes(buf[:n]).strip()
        del buf[:n]
        return data

    def cmd(request):
        os.write(fd, ("log export " + request + "\n").encode())

    try:
        tty.setraw(fd)
        termios.tcflush(fd, termios.TCIFLUSH)
        cmd("list")
        files = {}
        while True:
            msg = line()
            m = re.fullmatch(rb'@FILE (\d{8}_\d{6}_[0-9a-f]{8}_\d+\.jsonl) (\d+)', msg)
            if m:
                files[m[1].decode()] = int(m[2])
            if msg.startswith(b'@ERROR') or msg.startswith(b'@BUSY'):
                raise RuntimeError(msg)
            if msg.startswith(b'@LIST '):
                if len(files) != int(msg.split()[1]):
                    raise ValueError("Incomplete directory listing")
                break
        print(len(files), "files,", sum(files.values()), "snapshot bytes", flush=True)
        directory.mkdir(parents=True, exist_ok=True)
        for name, size in sorted(files.items(), reverse=True):
            dest = directory / name
            if dest.exists() and dest.stat().st_size == size:
                continue
            part = dest.with_suffix(".part")
            if dest.exists() and dest.stat().st_size < size and not part.exists():
                shutil.copyfile(dest, part)
            with part.open("ab") as out:
                retries = 0
                while out.tell() < size:
                    start = out.tell()
                    # Bounded requests allow a failed checksum to retry from the last verified byte.
                    end = min(size, start + 256*1024)
                    deadline = time.monotonic()+20
                    cmd(f"{name} {start} {end}")
                    while True:
                        msg = line()
                        if msg == b'@BUSY':
                            time.sleep(0.08)
                            break
                        if msg.startswith(b'@END '):
                            break
                        if msg.startswith(b'@ERROR'):
                            raise RuntimeError(msg)
                        m = re.fullmatch(rb'@DATA (\d+) (\d+) ([0-9a-f]{8})', msg)
                        if not m:
                            continue
                        offset, count = int(m[1]), int(m[2])
                        if count > 2048:
                            raise ValueError("Invalid USB frame length")
                        while len(buf) < count:
                            fill()
                        data = bytes(buf[:count])
                        del buf[:count]
                        if offset == out.tell() and offset + count <= end and zlib.crc32(data) == int(m[3], 16):
                            out.write(data)
                    retries = retries+1 if out.tell()==start else 0
                    if retries > 10:
                        raise OSError("Transfer stalled at " + str(start))
                if out.tell() != size:
                    raise ValueError("Snapshot size mismatch")
            part.replace(dest)
            print(name, size, flush=True)
    finally:
        try:
            termios.tcsetattr(fd, termios.TCSANOW, old)
        finally:
            os.close(fd)

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port")
    parser.add_argument("directory", type=Path)
    args = parser.parse_args()
    ports = glob.glob("/dev/cu.usbmodem*") + glob.glob("/dev/ttyACM*")
    if not args.port and len(ports) != 1:
        parser.error("Specify the board with --port")
    pull(args.port or ports[0], args.directory)
