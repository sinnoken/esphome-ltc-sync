"""Replay the sample logs of tools/hwtest_samples/ through tools/hwtest.py
--simulate (#59): a firmware log text that a hardware test waits for and that
changed breaks CI here, not the hardware run. When a log text changes on
purpose, update the regex in tools/hwtest.py and the sample logs together."""
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SAMPLES = ROOT / "tools" / "hwtest_samples"
OUT = Path(__file__).resolve().parent / "build" / "hwtest"

# (test id, {board: sample log}, expected status)
CASES = [
    ("smoke", {"A": "smoke_A.log", "B": "smoke_B.log"}, "PASS"),
    ("smoke", {"A": "smoke_A.log", "B": "smoke_B_late.log"}, "FAIL"),  # B locks after 71 s
]


def main():
    bad = 0
    used = set()
    for i, (test, logs, want) in enumerate(CASES):
        cmd = [sys.executable, str(ROOT / "tools" / "hwtest.py"), "--test", test, "--out", str(OUT / f"case{i}")]
        for board, f in logs.items():
            cmd += ["--simulate", f"{board}={SAMPLES / f}"]
            used.add(f)
        r = subprocess.run(cmd, capture_output=True, text=True, stdin=subprocess.DEVNULL, timeout=300)
        m = re.search(r"^\S+\s+%s\s+(PASS|WARN|FAIL|SKIP)\b" % re.escape(test), r.stdout, re.M)
        got = m.group(1) if m else f"no result (exit {r.returncode})"
        if got != want:
            bad += 1
            print(f"check_hwtest: {test} with {logs}: expected {want}, got {got}")
            print("\n".join(r.stdout.splitlines()[-30:]))
            print(r.stderr[-2000:])
    unused = sorted(p.name for p in SAMPLES.glob("*.log") if p.name not in used)
    if unused:
        bad += 1
        print(f"check_hwtest: sample logs not replayed by any case: {unused}")
    if bad:
        sys.exit(1)
    print(f"check_hwtest: {len(CASES)} sample replays as expected")


if __name__ == "__main__":
    main()
