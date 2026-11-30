#!/usr/bin/env python3
"""Pull files from the kiosk's SD card over the serial port (firmware: main/serial_cmd.c).

    python tools/sdpull.py COM11 ls /sd/reports
    python tools/sdpull.py COM11 get /sd/reports/2026-11.csv [local_file]
    python tools/sdpull.py COM11 getdir /sd/reports [local_dir]

Needs pyserial (included in the ESP-IDF Python environment).
"""
import os
import sys
import time
import zlib

import serial


def open_port(port):
    s = serial.Serial()
    s.port = port
    s.baudrate = 115200
    s.timeout = 0.5
    s.dtr = False          # do not reset the board when the port opens
    s.rts = False
    s.open()
    time.sleep(0.3)
    s.reset_input_buffer()
    return s


def command(s, cmd, timeout=60):
    s.write((cmd + "\n").encode())
    lines, end = [], time.time() + timeout
    buf = b""
    while time.time() < end:
        buf += s.read(4096)
        while b"\n" in buf:
            raw, buf = buf.split(b"\n", 1)
            line = raw.decode("utf-8", "replace").strip()
            at = line.find("@@")
            if at < 0:
                continue                       # log output
            line = line[at:]                   # may follow an unfinished log line
            lines.append(line)
            if line.startswith("@@END") or line.startswith("@@ERR"):
                return lines
    raise TimeoutError(f"no answer to '{cmd}' (is firmware with serial_cmd running?)")


def do_ls(s, path):
    lines = command(s, f"ls {path}")
    if lines[-1].startswith("@@ERR"):
        raise RuntimeError(lines[-1][6:])
    return [l[5:].rsplit(" ", 1) for l in lines if l.startswith("@@LS ")]


def do_get(s, path, dest):
    for attempt in range(3):
        lines = command(s, f"get {path}")
        if lines[-1].startswith("@@ERR"):
            raise RuntimeError(lines[-1][6:])
        size = int(next(l for l in lines if l.startswith("@@BEGIN"))[8:])
        data = b"".join(bytes.fromhex(l[4:]) for l in lines if l.startswith("@@D "))
        crc = int(lines[-1].split()[1], 16)
        if len(data) == size and zlib.crc32(data) == crc:
            with open(dest, "wb") as f:
                f.write(data)
            print(f"{path} -> {dest} ({size} bytes, CRC ok)")
            return
        print(f"{path}: transfer error, retrying ({attempt + 1})")
    raise RuntimeError(f"{path}: transfer failed")


def main():
    if len(sys.argv) < 4:
        sys.exit(__doc__)
    port, cmd, path = sys.argv[1:4]
    s = open_port(port)
    try:
        if cmd == "ls":
            for name, size in do_ls(s, path):
                print(f"{size:>10}  {name}")
        elif cmd == "get":
            dest = sys.argv[4] if len(sys.argv) > 4 else os.path.basename(path)
            do_get(s, path, dest)
        elif cmd == "getdir":
            out = sys.argv[4] if len(sys.argv) > 4 else os.path.basename(path.rstrip("/"))
            os.makedirs(out, exist_ok=True)
            for name, size in do_ls(s, path):
                if size != "DIR":
                    do_get(s, f"{path.rstrip('/')}/{name}", os.path.join(out, name))
        else:
            sys.exit(__doc__)
    finally:
        s.close()


if __name__ == "__main__":
    main()
