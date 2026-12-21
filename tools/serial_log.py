#!/usr/bin/env python3
"""Record the USB serial logs of several boards at once, with host timestamps.

    python3 tools/serial_log.py SECONDS PORT [PORT ...]
    python3 tools/serial_log.py 600 /dev/cu.usbmodem12201 /dev/cu.usbmodem12401

Writes log_A.txt, log_B.txt, ... (appends). Each line starts with the host
time in seconds. Host timestamps carry USB / OS latency (ms level): use them to
see *what* happened, not to measure timing between boards (see
docs/dev/functional-tests.md). Opening the port may reset an ESP32-C3 (USB
Serial/JTAG); the boot log is then captured too.
"""
import sys
import threading
import time

import serial  # pip install pyserial


def run(port, tag, dur):
    s = serial.Serial()
    s.port = port
    s.baudrate = 115200
    s.timeout = 0.2
    s.dtr = False
    s.rts = False
    s.open()
    end = time.time() + dur
    buf = b""
    with open(f"log_{tag}.txt", "a") as f:
        while time.time() < end:
            buf += s.read(4096)
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                f.write(f"{time.time():.3f} {line.decode(errors='replace').rstrip()}\n")
                f.flush()
    s.close()


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    dur = float(sys.argv[1])
    ports = sys.argv[2:]
    ts = [threading.Thread(target=run, args=(p, chr(ord("A") + i), dur)) for i, p in enumerate(ports)]
    for t in ts:
        t.start()
    for t in ts:
        t.join()


if __name__ == "__main__":
    main()
