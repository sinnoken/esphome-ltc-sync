"""Summarise an espnow_bench RX log (R2 / R2b): python3 bwsum.py log_B.txt"""
import re, sys, statistics as st
ansi = re.compile(r"\x1b\[[0-9;]*m")
rows = {}
temps = []
for line in open(sys.argv[1], errors="replace"):
    line = ansi.sub("", line)
    m = re.search(r"RX round=(\d+) case=(\d+) rate=(\S+) size=(\d+) pps=(\d+) rx=(\d+) expect=(\d+) loss=([0-9.]+)% goodput=([0-9.]+)kbps pkt/s=([0-9.]+) rssi_avg=([-0-9.]+)", line)
    if m:
        # R2b fields (absent in old logs): TX power limit and burst-length histogram
        x = re.search(r"txp=(-?\d+) bursts=(\d+)/(\d+)/(\d+)/(\d+) maxgap=(\d+)", line)
        txp = int(x.group(1)) if x else 0
        bursts = [int(x.group(i)) for i in range(2, 6)] if x else None
        maxgap = int(x.group(6)) if x else None
        k = (int(m.group(2)), m.group(3), int(m.group(4)), int(m.group(5)), txp)
        rows.setdefault(k, []).append(dict(loss=float(m.group(8)), gp=float(m.group(9)), pps=float(m.group(10)),
                                           rssi=float(m.group(11)), rx=int(m.group(6)), bursts=bursts, maxgap=maxgap))
    t = re.search(r"TEMP ([0-9.]+)", line)
    if t: temps.append(float(t.group(1)))
print("| case | rate | size B | pace | TX dBm | rounds | loss % (min-max) | goodput kbps | pkt/s | RSSI | bursts 1/2/3-5/6+ | max gap |")
print("|---|---|---|---|---|---|---|---|---|---|---|---|")
for k in sorted(rows):
    v = rows[k]
    loss = [r["loss"] for r in v]
    pace = "flood" if k[3] == 0 else f"{k[3]} pps"
    txp = "default" if k[4] == 0 else str(k[4])
    if all(r["bursts"] is not None for r in v):
        b = [sum(r["bursts"][i] for r in v) for i in range(4)]
        bs, mg = "/".join(map(str, b)), str(max(r["maxgap"] for r in v))
    else:
        bs, mg = "-", "-"
    print(f"| {k[0]} | {k[1]} | {k[2]} | {pace} | {txp} | {len(v)} | {st.mean(loss):.2f} ({min(loss):.2f}-{max(loss):.2f}) "
          f"| {st.mean(r['gp'] for r in v):.0f} | {st.mean(r['pps'] for r in v):.0f} | {st.mean(r['rssi'] for r in v):.0f} | {bs} | {mg} |")
if temps: print(f"RX temp: first {temps[0]} last {temps[-1]} max {max(temps)}")
