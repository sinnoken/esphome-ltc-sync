#!/usr/bin/env python3
"""Check the board profiles in boards/*.json.

A profile is a partial settings file (accepted by ltc_params::from_json) that holds only the BOARD
scope parameters (pins and board features) plus "version". Checks:
  - valid JSON object, "version" == 1, no key outside the BOARD scope of ltc_settings.h
  - "pin" present; pins are integers in range; used GPIOs are distinct
  - battery_divider is a number in 1..10
  - the profile that ltc-node.yaml uses as its default (DEFAULT_PROFILE) matches its substitutions
  - the build targets of tools/esphome_target.py name existing profiles
Exit code 1 on any error.
"""
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_PROFILE = "xiao-esp32c3-carrier-v0.4.json"
YAML_KEYS = {"pin": "ltc_pin", "line_pin": "line_pin", "led_pin": "led_pin", "battery_pin": "battery_pin",
             "audio_pin": "audio_pin"}

params = re.findall(r'\{"(\w+)", Scope::(\w+)', (ROOT / "components" / "ltc_gen" / "ltc_settings.h").read_text())
all_keys = {k for k, _ in params}
board_keys = {k for k, sc in params if sc == "BOARD"}
pin_keys = sorted(k for k in board_keys if k.endswith("pin"))

errors = []


def err(name, msg):
    errors.append(f"{name}: {msg}")


def check(path):
    name = path.name
    try:
        d = json.loads(path.read_text(encoding="utf-8"))
    except ValueError as e:
        err(name, f"invalid JSON ({e})")
        return None
    if not isinstance(d, dict):
        err(name, "must be a JSON object")
        return None
    if d.get("version") != 1:
        err(name, 'needs "version": 1')
    for k in d:
        if k == "version":
            continue
        if k not in all_keys:
            err(name, f"unknown key '{k}'")
        elif k not in board_keys:
            err(name, f"'{k}' is not a BOARD key (profiles hold pins and board features only)")
    if "pin" not in d:
        err(name, '"pin" (the LTC output GPIO) is required')
    used = {}
    for k in pin_keys:
        if k not in d:
            continue
        v = d[k]
        if isinstance(v, bool) or not isinstance(v, int):
            err(name, f"{k} must be an integer")
        elif not -1 <= v <= 48 or (k == "pin" and v < 0):
            err(name, f"{k}={v} out of range")
        elif v >= 0:
            if v in used:
                err(name, f"GPIO{v} used by both {used[v]} and {k}")
            used[v] = k
    if "battery_divider" in d:
        try:
            f = float(d["battery_divider"])
            if not 1 <= f <= 10:
                err(name, "battery_divider must be 1..10")
        except (TypeError, ValueError):
            err(name, "battery_divider must be a number")
    return d


profiles = sorted((ROOT / "boards").glob("*.json"))
if not profiles:
    err("boards", "no profiles found")
loaded = {p.name: check(p) for p in profiles}

# the ESPHome YAML defaults must stay equal to the carrier profile
d = loaded.get(DEFAULT_PROFILE)
if d is None:
    err(DEFAULT_PROFILE, "missing (ltc-node.yaml defaults refer to it)")
else:
    text = (ROOT / "ltc-node.yaml").read_text()
    for k, y in YAML_KEYS.items():
        m = re.search(rf"^\s*{y}:\s*GPIO(\d+)", text, re.M)
        if not m:
            err("ltc-node.yaml", f"substitution {y} not found")
        elif d.get(k) != int(m.group(1)):
            err("ltc-node.yaml", f"{y}=GPIO{m.group(1)} differs from {DEFAULT_PROFILE} {k}={d.get(k)}")

# build targets (tools/esphome_target.py) must name existing, valid profiles
sys.path.insert(0, str(ROOT / "tools"))
import esphome_target  # noqa: E402

for t, spec in esphome_target.TARGETS.items():
    prof = spec.get("profile")
    if prof is not None and loaded.get(prof) is None:
        err("esphome_target.py", f"target {t}: profile {prof} missing or invalid")

if errors:
    print("check_boards: " + "\n  ".join(["FAILED"] + errors))
    sys.exit(1)
print(f"check_boards: {len(profiles)} profiles ok ({', '.join(p.name for p in profiles)})")
