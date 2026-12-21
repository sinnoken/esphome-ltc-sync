#!/usr/bin/env python3
"""Release job helper: ESP Web Tools manifests and the release notes.

Reads the built firmware from dist/<artifact>/ (as downloaded by the release workflow) and writes
  dist/manifest-esphome.json, dist/manifest-idf.json   (https://esphome.github.io/esp-web-tools/)
  notes.md                                             (closed issues of the milestone named like the tag + asset list)
Environment: TAG (required), GITHUB_TOKEN (GitHub API, for the milestone), GITHUB_SERVER_URL / GITHUB_REPOSITORY.
There is no CHANGELOG.md: each user-visible change is a closed issue in the tag's milestone.
Adding a chip needs no change here as long as it is in CHIP_FAMILY.
"""
import json
import os
import re
import sys
import urllib.request
from pathlib import Path

# chip (file names, build matrix) -> chipFamily of ESP Web Tools
CHIP_FAMILY = {"esp32c3": "ESP32-C3", "esp32s3": "ESP32-S3", "esp32": "ESP32"}
# platform -> (file name suffix of the flashable image written at offset 0, manifest name)
PLATFORMS = {
    "esphome": (".factory.bin", "LTC node (ESPHome)"),
    "idf": (".bin", "LTC node (native ESP-IDF)"),
}
ROOT = Path(os.environ.get("RELEASE_ROOT", "."))
DIST = ROOT / "dist"


def find_images(platform, tag):
    """{chip: file name} of the image to flash at offset 0 for one platform."""
    suffix = PLATFORMS[platform][0]
    out = {}
    for f in sorted(DIST.rglob(f"ltc-node-{platform}-*-{tag}{suffix}")):
        m = re.fullmatch(rf"ltc-node-{platform}-(\w+)-{re.escape(tag)}{re.escape(suffix)}", f.name)
        if m:
            out[m.group(1)] = f.name
    return out


# label -> section of the release notes, in this order; an issue goes into the first section it matches
SECTIONS = [("bug", "Fixes"), ("enhancement", "New and changed"), ("hw-test", "Verified on hardware"),
            ("needs-decision", "Decisions"), ("documentation", "Documentation"), ("internal", "Internal")]


def api(path):
    """GET from the GitHub REST API (all pages)."""
    base = os.environ.get("GITHUB_API_URL", "https://api.github.com")
    repo = os.environ.get("GITHUB_REPOSITORY", "sinnoken/esphome-ltc-sync")
    out, page = [], 1
    while True:
        sep = "&" if "?" in path else "?"
        req = urllib.request.Request(f"{base}/repos/{repo}/{path}{sep}per_page=100&page={page}",
                                     headers={"Accept": "application/vnd.github+json"})
        if os.environ.get("GITHUB_TOKEN"):
            req.add_header("Authorization", f"Bearer {os.environ['GITHUB_TOKEN']}")
        with urllib.request.urlopen(req, timeout=30) as r:
            data = json.load(r)
        out += data
        if len(data) < 100:
            return out
        page += 1


def milestone_section(tag):
    """Notes from the milestone named like the tag (v0.5.0-rc2 falls back to v0.5.0)."""
    ms = api("milestones?state=all")
    m = next((x for x in ms if x["title"] == tag), None) or \
        next((x for x in ms if x["title"] == re.sub(r"-.*$", "", tag)), None)
    if not m:
        sys.exit(f"release_notes: no milestone named {tag}")
    issues = [i for i in api(f"issues?milestone={m['number']}&state=closed")
              if "pull_request" not in i and i.get("state_reason") != "not_planned"]
    lines = [f"## {tag}", ""]  # the milestone description is a planning note, not for users
    done = set()
    for label, title in SECTIONS + [(None, "Other")]:
        part = [i for i in issues if i["number"] not in done and
                (label is None or label in {l["name"] for l in i["labels"]})]
        if not part:
            continue
        lines += [f"### {title}", ""]
        for i in sorted(part, key=lambda i: i["number"]):
            lines.append(f"- {i['title']} (#{i['number']})")
            done.add(i["number"])
        lines.append("")
    open_n = m.get("open_issues", 0)
    if open_n:
        lines += [f"_{open_n} issue(s) of this milestone are still open._", ""]
    return "\n".join(lines)


def main():
    tag = os.environ["TAG"]
    repo = f"{os.environ.get('GITHUB_SERVER_URL', 'https://github.com')}/{os.environ.get('GITHUB_REPOSITORY', 'sinnoken/esphome-ltc-sync')}"
    images = {p: find_images(p, tag) for p in PLATFORMS}
    for platform, per_chip in images.items():
        unknown = set(per_chip) - set(CHIP_FAMILY)
        if unknown:
            sys.exit(f"release_notes: chip(s) {sorted(unknown)} missing from CHIP_FAMILY")
        manifest = {
            "name": PLATFORMS[platform][1],
            "version": tag,
            "new_install_prompt_erase": True,
            "builds": [{"chipFamily": CHIP_FAMILY[chip], "parts": [{"path": name, "offset": 0}]}
                       for chip, name in sorted(per_chip.items())],
        }
        if not manifest["builds"]:
            sys.exit(f"release_notes: no {platform} image found in dist/")
        (DIST / f"manifest-{platform}.json").write_text(json.dumps(manifest, indent=2) + "\n")

    if "--manifests-only" in sys.argv:  # the Pages job: no release notes, no GitHub API
        return
    notes = [milestone_section(tag), "", "## Firmware files", "",
             "The firmware depends only on the chip; function, role, power mode and pins are settings. "
             "Pick the file for your chip, then apply the board profile of your hardware "
             f"([boards/README.md]({repo}/blob/{tag}/boards/README.md)).", "",
             "| Chip | ESPHome (first flash / OTA) | Native ESP-IDF (offset 0x0 / app only) |", "|---|---|---|"]
    for chip in sorted(set(images["esphome"]) | set(images["idf"]), key=lambda c: list(CHIP_FAMILY).index(c) if c in CHIP_FAMILY else 99):
        e = f"`ltc-node-esphome-{chip}-{tag}.factory.bin`, `.ota.bin`" if chip in images["esphome"] else "-"
        i = f"`ltc-node-idf-{chip}-{tag}.bin`, `.app.bin`" if chip in images["idf"] else "-"
        notes.append(f"| {CHIP_FAMILY.get(chip, chip)} | {e} | {i} |")
    notes += ["", "- `manifest-esphome.json` / `manifest-idf.json`: [ESP Web Tools](https://esphome.github.io/esp-web-tools/) manifests listing these images per chip.",
              f"- Docs: [README]({repo}/blob/{tag}/README.md) (flashing), [docs/manual/flashing.md]({repo}/blob/{tag}/docs/manual/flashing.md), [docs/dev/models.md]({repo}/blob/{tag}/docs/dev/models.md), "
              f"[boards/]({repo}/tree/{tag}/boards) (board profiles), [firmware/idf/README.md]({repo}/blob/{tag}/firmware/idf/README.md).",
              "- Hardware (PCB, enclosure) is released separately with `hw-*` tags."]
    (ROOT / "notes.md").write_text("\n".join(notes) + "\n", encoding="utf-8")
    print("\n".join(notes))


if __name__ == "__main__":
    main()
