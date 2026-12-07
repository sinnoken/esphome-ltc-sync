#!/usr/bin/env python3
"""Assemble the GitHub Pages web flasher site.

Usage: build_flasher.py <input dir> <output dir>
Input: a folder (searched recursively) with manifest-esphome.json, manifest-idf.json and the bins.
Output: index.html (tools/flasher/index.html), the two manifests and exactly the bins they reference.
Manifest paths are relative to the page, so every referenced file must sit next to index.html.
Environment: GITHUB_SERVER_URL / GITHUB_REPOSITORY (links).
"""
import json
import os
import shutil
import sys
from pathlib import Path

MANIFESTS = ["manifest-esphome.json", "manifest-idf.json"]
TEMPLATE = Path(__file__).resolve().parent / "flasher" / "index.html"


def find(src, name):
    hits = sorted(src.rglob(name))
    if not hits:
        sys.exit(f"build_flasher: {name} not found under {src}")
    return hits[0]


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    src, out = Path(sys.argv[1]), Path(sys.argv[2])
    repo = f"{os.environ.get('GITHUB_SERVER_URL', 'https://github.com')}/{os.environ.get('GITHUB_REPOSITORY', 'sinnoken/esphome-ltc-sync')}"
    if out.exists():
        shutil.rmtree(out)
    out.mkdir(parents=True)
    versions, chips = set(), set()
    for m in MANIFESTS:
        mf = find(src, m)
        data = json.loads(mf.read_text(encoding="utf-8"))
        versions.add(data["version"])
        shutil.copy(mf, out / m)
        for build in data["builds"]:
            chips.add(build["chipFamily"])
            for part in build["parts"]:
                p = part["path"]
                if "/" in p or p.startswith("."):
                    sys.exit(f"build_flasher: {m}: path {p!r} must be a plain file name")
                shutil.copy(find(src, p), out / p)
                print(f"{m}: {p} ok")
    if len(versions) != 1:
        sys.exit(f"build_flasher: manifests disagree on version: {sorted(versions)}")
    version = versions.pop()
    html = TEMPLATE.read_text(encoding="utf-8")
    for k, v in {"{{VERSION}}": version, "{{REPO}}": repo, "{{CHIPS}}": ", ".join(sorted(chips))}.items():
        html = html.replace(k, v)
    (out / "index.html").write_text(html, encoding="utf-8")
    (out / ".nojekyll").write_text("")
    for m in MANIFESTS:   # final check against the output folder itself
        for b in json.loads((out / m).read_text())["builds"]:
            for part in b["parts"]:
                assert (out / part["path"]).is_file(), part["path"]
    print(f"site: {out} (version {version})")


if __name__ == "__main__":
    main()
