#!/usr/bin/env python3
"""Build ltc-node.yaml for one board target (CI, tools/local_ci.sh, by hand).

There is one product YAML; a target only changes its substitutions: the ESPHome
board, the pins from a board profile (boards/*.json, -1 -> none) and first-boot
defaults such as the role.

  python3 tools/esphome_target.py <target> [-s key value ...] <config|compile|run ...> [esphome args]
  python3 tools/esphome_target.py <target> --args     print the esphome command only
  python3 tools/esphome_target.py --list

Runs from the repo root with the local component (-s ltc_source components).
"""
import json
import os
import shlex
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
YAML = "ltc-node.yaml"
# profile key -> ltc-node.yaml substitution (same as tools/check_boards.py)
PIN_SUBS = {"pin": "ltc_pin", "line_pin": "line_pin", "led_pin": "led_pin", "battery_pin": "battery_pin",
            "audio_pin": "audio_pin"}

TARGETS = {
    # the YAML defaults: XIAO ESP32C3 on the carrier PCB (receiver)
    "esp32c3": {},
    # classic ESP32 dev board as the base (was examples/ltc-master.yaml): LTC on
    # GPIO26, nothing else connected; channel 1 makes it stand-alone: without an
    # AP name it broadcasts on its own radio 30 s after boot (override: -s channel N)
    "esp32-base": {
        "board": "esp32dev",
        "profile": "esp32dev-bare.json",
        "subs": {"name": "ltc-base", "friendly_name": "LTC Base", "role": "base", "channel": "1"},
    },
}


def subs(target):
    t = TARGETS[target]
    out = {}
    if "board" in t:
        out["board"] = t["board"]
    if "profile" in t:
        prof = json.loads((ROOT / "boards" / t["profile"]).read_text(encoding="utf-8"))
        for k, s in PIN_SUBS.items():
            if k in prof:
                out[s] = "none" if prof[k] < 0 else f"GPIO{prof[k]}"
    out.update(t.get("subs", {}))
    return out


def command(target, rest, extra=None):
    cmd = ["esphome", "-s", "ltc_source", "components"]
    for k, v in {**subs(target), **(extra or {})}.items():
        cmd += ["-s", k, v]
    return cmd + rest[:1] + [YAML] + rest[1:]


def main(argv):
    if argv[:1] == ["--list"]:
        print(" ".join(TARGETS))
        return 0
    if len(argv) < 2 or argv[0] not in TARGETS:
        print(f"usage: {Path(__file__).name} <{'|'.join(TARGETS)}> <config|compile|run|--args> [args]", file=sys.stderr)
        return 2
    target, rest, extra = argv[0], argv[1:], {}
    while len(rest) >= 3 and rest[0] == "-s":  # override a substitution, e.g. -s channel 6
        extra[rest[1]] = rest[2]
        rest = rest[3:]
    if not rest:
        print("missing esphome command (config / compile / run / --args)", file=sys.stderr)
        return 2
    if rest[0] == "--args":
        print(shlex.join(command(target, ["compile"], extra)))
        return 0
    cmd = command(target, rest, extra)
    os.chdir(ROOT)
    os.execvp(cmd[0], cmd)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
