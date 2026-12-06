#!/usr/bin/env python3
"""Summarise espnow_proto logs (tests A3 / A4) over all rounds.

    python3 protosum.py log_A.txt log_B.txt

Prints one markdown row per case: airtime (TX, mean of rounds), unrecovered
audio packets per loss model (RX, mean of rounds, %), added latency, sync std.
"""
import re
import statistics as st
import sys
from collections import defaultdict

ANSI = re.compile(r"\x1b\[[0-9;]*m")


def lines(path):
    for line in open(path, errors="replace"):
        yield ANSI.sub("", line)


def main(tx_log, rx_log):
    air = defaultdict(list)
    for line in lines(tx_log):
        m = re.search(r"TXP round=\d+ case=(\d+) (\S+) (\S+) (\S+) size=(\d+).*airtime ([0-9.]+)%", line)
        if m:
            air[int(m.group(1))].append(float(m.group(6)))
    rows = {}
    loss = defaultdict(lambda: defaultdict(list))
    sync = defaultdict(list)
    lat = {}
    names = []
    for line in lines(rx_log):
        m = re.search(r"RXP case=(\d+) added latency ([0-9.]+) ms", line)
        if m:
            lat[int(m.group(1))] = float(m.group(2))
            continue
        m = re.search(r"RXP round=\d+ case=(\d+) (\S+) (\S+) (\S+) size=(\d+) .*unrecovered packets of \d+: (.*) \| sync hw std ([0-9.]+)", line)
        if not m:
            continue
        c = int(m.group(1))
        rows[c] = (m.group(2), m.group(3), m.group(4), int(m.group(5)))
        for name, pct in re.findall(r"(\w+) \d+ \(([0-9.]+)%\)", m.group(6)):
            loss[c][name].append(float(pct))
            if name not in names:
                names.append(name)
        sync[c].append(float(m.group(7)))
    head = "| stream | protection | rate | size B | airtime % | " + " | ".join(f"{n} %" for n in names) + " | +latency ms | sync std µs | rounds |"
    print(head)
    print("|" + "---|" * (head.count("|") - 1))
    for c in sorted(rows):
        prof, mode, rate, size = rows[c]
        a = f"{st.mean(air[c]):.1f}" if air.get(c) else "—"
        ls = " | ".join(f"{st.mean(loss[c][n]):.2f}" if loss[c][n] else "—" for n in names)
        n = len(sync[c])
        print(f"| {prof} | {mode} | {rate} | {size} | {a} | {ls} | {lat.get(c, 0):.1f} | {st.mean(sync[c]):.1f} | {n} |")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2])
