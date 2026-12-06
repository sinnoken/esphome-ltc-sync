import re, sys, statistics as st
ansi = re.compile(r"\x1b\[[0-9;]*m")
rows = {}
temps = []
for line in open(sys.argv[1], errors="replace"):
    line = ansi.sub("", line)
    m = re.search(r"RX round=(\d+) case=(\d+) rate=(\S+) size=(\d+) pps=(\d+) rx=(\d+) expect=(\d+) loss=([0-9.]+)% goodput=([0-9.]+)kbps pkt/s=([0-9.]+) rssi_avg=([-0-9.]+)", line)
    if m:
        k = (int(m.group(2)), m.group(3), int(m.group(4)), int(m.group(5)))
        rows.setdefault(k, []).append((float(m.group(8)), float(m.group(9)), float(m.group(10)), float(m.group(11)), int(m.group(1))))
    t = re.search(r"TEMP ([0-9.]+)", line)
    if t: temps.append(float(t.group(1)))
print("| case | rate | size B | pace | rounds | loss % (min-max) | goodput kbps (avg) | pkt/s | RSSI |")
for k in sorted(rows):
    v = rows[k]
    loss = [x[0] for x in v]; gp = [x[1] for x in v]; pps = [x[2] for x in v]; rs = [x[3] for x in v]
    pace = "flood" if k[3] == 0 else f"{k[3]} pps"
    print(f"| {k[0]} | {k[1]} | {k[2]} | {pace} | {len(v)} | {st.mean(loss):.2f} ({min(loss):.2f}-{max(loss):.2f}) | {st.mean(gp):.0f} | {st.mean(pps):.0f} | {st.mean(rs):.0f} |")
if temps: print(f"RX temp: first {temps[0]} last {temps[-1]} max {max(temps)}")
