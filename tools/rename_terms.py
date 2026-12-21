#!/usr/bin/env python3
"""Terminology rename for issue #51: AP (any TSF source), base / receiver.

Re-runnable and idempotent: run from anywhere, it works on the repo that contains
this file.  `--check` only reports what would change (exit 1 if anything would).

Passes, in order (each one is marked CODE / STRING / DOC below):
  1. PHRASES   exact text (option lists, strings, comments)           STRING
  2. IDENTS    word-boundary identifier mapping (explicit table)      CODE
  3. PROSE     wording rules ("the hotspot" -> "the AP", master -> base) STRING + DOC
  4. PATCHES   compatibility code the passes cannot express           CODE
  5. hwtest.py regexes accept both old and new log texts              STRING
  6. README.md: only a short explicit list of phrases                 DOC

Lines that contain the marker `compat-alias` are never touched by passes 1-3: they are
the alias handling for old names (`source: hotspot`, `hotspot_ssid`, `node` / `master`).

Compatibility guarantees
  - `source: hotspot` stays accepted (YAML schema, parse_source(), settings file,
    HA select set action, native console); the canonical name is now `ap`.
  - YAML key `hotspot_ssid` stays accepted next to the new `ap_ssid` (both given = error);
    the settings key `hotspot_ssid` resolves to `ap_ssid` in find_param().
  - Role::NODE / Role::MASTER and Source::HOTSPOT keep their numeric values (0 / 1 / 0),
    so a stored enum value still loads; the flash key "ltc_gen_ssid" is unchanged
    (only the C++ constant keys::HOTSPOT_SSID becomes keys::AP_SSID).
  - `node` / `master` role names stay accepted (already were).
  - Kconfig symbols are renamed (LTC_ROLE_BASE, LTC_SOURCE_AP, LTC_AP_SSID): an old
    sdkconfig that set the old symbols falls back to the new defaults.

Manual steps after merge: none expected.  If a patch reports "NOT FOUND", the
surrounding code changed: re-apply that one by hand (see the PATCHES table).
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CHECK = "--check" in sys.argv
MARK = "compat-alias"

# ---------------------------------------------------------------- scope
CODE_SUFFIX = {".h", ".cpp", ".py", ".yaml", ".yml", ".projbuild", ".txt", ".defaults", ".cmake", ".sh"}
DOC_SUFFIX = {".md"}
SKIP_PARTS = {"build", ".git", "hwtest_samples", "managed_components", "__pycache__"}
PATCH_ONLY = ["CLAUDE.md"]  # only PATCHES apply (the Terminology section keeps the word "hotspot")


def files():
    out = []
    for r in ["components/ltc_gen", "firmware/idf", "test", "examples", "docs/manual", "docs/dev"]:
        for p in sorted((ROOT / r).rglob("*")):
            if p.is_file() and not (set(p.parts) & SKIP_PARTS) and p.suffix in CODE_SUFFIX | DOC_SUFFIX:
                if p.name in ("decisions.md", "sdkconfig"):
                    continue  # decisions.md is a historical record
                out.append(p)
    for n in ["tools/hwtest.py", "ltc-node.yaml"]:
        out.append(ROOT / n)
    return out


# ---------------------------------------------------------------- 1. PHRASES (STRING)
PHRASES = [
    # option lists / error texts (the value is `ap`, not the prose word)
    ('"auto|hotspot|espnow|wifi"', '"auto|ap|espnow|wifi"'),
    ("auto, hotspot, espnow or wifi", "auto, ap, espnow or wifi"),
    ('options: ["auto", "hotspot", "espnow", "wifi"]', 'options: ["auto", "ap", "espnow", "wifi"]'),
    ("source hotspot / espnow / auto", "source ap / espnow / auto"),
    ("role must be node or master", "role must be receiver or base"),
    ("# per node, NOT synced; restarts to apply. hotspot: phone hotspot beacons;",
     "# per node, NOT synced; restarts to apply. ap: AP beacons (a phone hotspot is one);"),
    ("auto (hotspot, else a base), phone hotspot beacons,", "auto (AP, else a base), AP beacons,"),
    ("Source: phone hotspot '%s'", "Source: AP '%s'"),
    ("// NODE = receiver (follows the hotspot / a base), MASTER = base (the",
     "// RECEIVER = receiver (follows the AP / a base), BASE = base (the"),
    ('time source "hotspot" / "espnow" / "wifi"', 'time source "ap" / "espnow" / "wifi"'),
    ("ESP-NOW (node and master) needs", "ESP-NOW (receiver and base) needs"),
    ("the phone hotspot's beacon TSF (default)", "the AP's beacon TSF (default; a phone hotspot is one)"),
    ("Beacon frames of the phone hotspot:", "Beacon frames of the AP:"),
    ("Name of the phone hotspot (max 32 bytes)", "Name of the AP, e.g. a phone hotspot (max 32 bytes)"),
    ('"phone hotspot name; empty = learned while online"', '"AP name (e.g. the phone hotspot\'s); empty = learned while online"'),
    ('f == Follow::BASE ? "base (ESP-NOW)" : "hotspot"', 'f == Follow::BASE ? "base (ESP-NOW)" : "AP"'),
    ("hotspot: passively capture the beacons of a phone hotspot (no password needed).",
     "ap: passively capture the beacons of an AP, e.g. a phone hotspot (no password needed)."),
    ('bool "receiver (node)"', 'bool "receiver"'),
    ('bool "base (master)"', 'bool "base"'),
    ('bool "hotspot"', 'bool "ap"'),
    ("(2.4 GHz? hotspot screen open?)", "(2.4 GHz? phone hotspot screen open?)"),
    ("source: hotspot without wifi needs hotspot_ssid", "source: ap without wifi needs ap_ssid"),
    ("following a non-hotspot AP (router)", "following a router"),
]

# ---------------------------------------------------------------- 2. IDENTS (CODE)
# Explicit mapping.  hs_ssid_ / hs_ssid_len_ are the raw char buffer (ap_ssid_ is the std::string).
IDENTS = {
    "Role::MASTER": "Role::BASE",
    "Role::NODE": "Role::RECEIVER",
    "Role.MASTER": "Role.BASE",  # __init__.py enum access
    "Role.NODE": "Role.RECEIVER",
    "Source.HOTSPOT": "Source.AP",
    "Source::HOTSPOT": "Source::AP",
    "Follow::HOTSPOT": "Follow::AP",
    "master_timebase_": "base_timebase_",
    "base_tsf_shared_": "base_on_ap_shared_",
    "base_tsf_": "base_on_ap_",
    "hotspot_ssid_": "ap_ssid_",
    "hotspot_ssid": "ap_ssid",
    "set_hotspot_ssid": "set_ap_ssid",
    "CONF_HOTSPOT_SSID": "CONF_AP_SSID",
    "HOTSPOT_SSID": "AP_SSID",  # keys::HOTSPOT_SSID (flash key string unchanged)
    "hs_channel_known_": "ap_channel_known_",
    "hs_bssid_known_": "ap_bssid_known_",
    "hs_bssid_": "ap_bssid_",
    "hs_ssid_len_": "ap_ssid_raw_len_",
    "hs_ssid_": "ap_ssid_raw_",
    "hears_hotspot_": "hears_ap_",
    "hotspot_find_channel_": "ap_find_channel_",
    "LTC_SOURCE_HOTSPOT": "LTC_SOURCE_AP",
    "LTC_ROLE_NODE": "LTC_ROLE_RECEIVER",
    "LTC_ROLE_MASTER": "LTC_ROLE_BASE",
    "S_ROLE_MASTER": "S_ROLE_BASE",
    "LTC_HOTSPOT_SSID": "LTC_AP_SSID",
}
# CONFIG_LTC_* (Kconfig symbols as seen from C) follow the same names.
IDENTS.update({"CONFIG_" + k: "CONFIG_" + v for k, v in list(IDENTS.items()) if k.startswith("LTC_")})
# Deliberately NOT renamed: Scope::NODE (settings tier "per device"), I2S_ROLE_MASTER (ESP-IDF),
# the flash key string "ltc_gen_ssid", file names ltc-master*.yaml, the entity name "Master timecode".
_ident_re = re.compile(r"(?<![\w])(" + "|".join(sorted(map(re.escape, IDENTS), key=len, reverse=True)) + r")(?!\w)")


def idents(line):
    if "hotspot_password" in line or "!secret hotspot_" in line:
        return line  # names of keys in the user's local secrets.yaml, not ours
    return _ident_re.sub(lambda m: IDENTS[m.group(1)], line)


# ---------------------------------------------------------------- 3. PROSE (STRING + DOC)
PROTECT = [
    re.compile(r"(?:\b(?:phone|Phone|PHONE|mobile|personal|Personal|iPhone|Android)(?:'s)? (?:hotspot|HOTSPOT|Hotspot)\b)"),
    re.compile(r"hotspot screen"),
    re.compile(r"[\w./-]*(?:hotspot|ltc-master)[\w./-]*\.yaml\b"),
    re.compile(r"ltc-master(?:-wifi)?\b"),
    re.compile(r"I2S master|I2S_ROLE_MASTER"),
    re.compile(r"[`\"]?\bnode\b[`\"]? ?(?:/|or|and) ?[`\"]?\bmaster\b[`\"]?"),
    re.compile(r"Master timecode"),
    re.compile(r"\]\([^)\s]*#[\w-]+\)|doc=\"#[\w-]+\""),  # link anchors: fixlinks.py repairs them
]
PROSE = [  # (pattern, replacement) applied in order
    (r"(?<=source: )hotspot\b", "ap"),
    (r"(?<=選成 )hotspot\b", "ap"),
    (r"(?<=Time Source = )hotspot\b", "ap"),
    (r"(?<=source )hotspot\b", "ap"),
    (r"(?<=auto \| )hotspot\b", "ap"),
    (r"(?<=auto / )hotspot\b", "ap"),
    (r"`hotspot`", "`ap`"),
    (r"\b(a|A) (?:hotspot|Hotspot)\b", lambda m: "an AP" if m.group(1) == "a" else "An AP"),
    (r"\bHOTSPOT\b", "AP"),
    (r"\b[Hh]otspots\b", "APs"),
    (r"\b[Hh]otspot\b", "AP"),
    (r"\bMasters\b", "Bases"),
    (r"\bmasters\b", "bases"),
    (r"\bMaster\b", "Base"),
    (r"\bmaster\b", "base"),
]
_prose = [(re.compile(p), r) for p, r in PROSE]


def prose(text, is_code):
    held = []

    def hold(m):
        held.append(m.group(0))
        return "\x00%d\x00" % (len(held) - 1)

    for p in PROTECT:
        text = p.sub(hold, text)
    if is_code:  # a quoted "hotspot" / "master" in code is option-value handling (aliases), done by PATCHES
        text = re.sub(r"([\"'])(?:hotspot|master)\1", hold, text)
    for p, r in _prose:
        text = p.sub(r, text)
    return re.sub(r"\x00(\d+)\x00", lambda m: held[int(m.group(1))], text)


def per_line(text, fn):
    return "".join(ln if MARK in ln else fn(ln) for ln in text.splitlines(keepends=True))


# ---------------------------------------------------------------- 4. PATCHES (CODE; applied to the renamed text)
# (file, old, new).  `new` must not contain `old` (idempotency).
PATCHES = [
    # --- YAML schema
    ("components/ltc_gen/__init__.py", 'CONF_AP_SSID = "ap_ssid"\n',
     'CONF_AP_SSID = "ap_ssid"\nCONF_HOTSPOT_SSID = "hotspot_ssid"  # compat-alias: old name of ap_ssid, still accepted\n'),
    ("components/ltc_gen/__init__.py",
     'SOURCES = {"hotspot": Source.AP, "espnow": Source.ESPNOW, "wifi": Source.WIFI, "auto": Source.AUTO}\n',
     'SOURCES = {"ap": Source.AP, "espnow": Source.ESPNOW, "wifi": Source.WIFI, "auto": Source.AUTO}\n'
     'SOURCES["hotspot"] = Source.AP  # compat-alias: old name of source ap\n'),
    ("components/ltc_gen/__init__.py", 'cv.Optional(CONF_SOURCE, default="hotspot")', 'cv.Optional(CONF_SOURCE, default="ap")'),
    ("components/ltc_gen/__init__.py", "            cv.Optional(CONF_AP_SSID): cv.ssid,\n",
     "            cv.Optional(CONF_AP_SSID): cv.ssid,\n"
     "            cv.Optional(CONF_HOTSPOT_SSID): cv.ssid,  # compat-alias: old name of ap_ssid\n"),
    ("components/ltc_gen/__init__.py", "def _final_validate(config):\n    full = fv.full_config.get()\n",
     "def _final_validate(config):\n    full = fv.full_config.get()\n"
     "    if CONF_AP_SSID in config and CONF_HOTSPOT_SSID in config:  # compat-alias\n"
     "        raise cv.Invalid(\"use ap_ssid only (hotspot_ssid is its old name)\")  # compat-alias\n"),
    ("components/ltc_gen/__init__.py",
     'if config[CONF_SOURCE] == "hotspot" and "wifi" not in full and CONF_AP_SSID not in config:',
     'if config[CONF_SOURCE] in ("ap", "hotspot") and "wifi" not in full and CONF_AP_SSID not in config and CONF_HOTSPOT_SSID not in config:  # compat-alias'),
    ("components/ltc_gen/__init__.py",
     "    if CONF_AP_SSID in config:\n        cg.add(var.set_ap_ssid(config[CONF_AP_SSID]))\n",
     "    ap_ssid = config.get(CONF_AP_SSID, config.get(CONF_HOTSPOT_SSID))  # compat-alias: old key\n"
     "    if ap_ssid is not None:\n        cg.add(var.set_ap_ssid(ap_ssid))\n"),
    # --- params: enum values keep their numbers (stored values still load)
    ("components/ltc_gen/ltc_params.h", "enum class Role : uint8_t { NODE = 0, MASTER = 1 };",
     "enum class Role : uint8_t { RECEIVER = 0, BASE = 1 };"),
    ("components/ltc_gen/ltc_params.h", "enum class Source : uint8_t { HOTSPOT = 0,", "enum class Source : uint8_t { AP = 0,"),
    ("components/ltc_gen/ltc_device.h", "enum class Follow : uint8_t { NONE, HOTSPOT, BASE };",
     "enum class Follow : uint8_t { NONE, AP, BASE };"),
    ("components/ltc_gen/ltc_params.h", '  if (s == "hotspot") *src = Source::AP;',
     '  if (s == "ap" || s == "hotspot") *src = Source::AP;  // compat-alias: "hotspot" is the old name'),
    ("components/ltc_gen/ltc_params.h", 's == Source::AUTO ? "auto" : "hotspot";', 's == Source::AUTO ? "auto" : "ap";'),
    # --- settings key alias
    ("components/ltc_gen/ltc_settings.h", "    if (key == p.key) return &p;\n",
     '    if (key == p.key || (key == "hotspot_ssid" && std::string(p.key) == "ap_ssid")) return &p;  // compat-alias: old key\n'),
    # --- tests
    ("test/check_params.py", '          "always_online"}  # older form of power_mode, still accepted by the YAML schema',
     '          "always_online",  # older form of power_mode, still accepted by the YAML schema\n'
     '          "hotspot_ssid"}  # compat-alias: old name of ap_ssid'),
    ("test/test_params.cpp", '  CHECK(parse_source("espnow", &so)',
     '  CHECK(parse_source("ap", &so) && so == Source::AP && parse_source("hotspot", &so) && so == Source::AP &&  // compat-alias\n'
     '        std::string(source_name(Source::AP)) == "ap" && find_param("hotspot_ssid") == find_param("ap_ssid"),  // compat-alias\n'
     '        "ap source and the old hotspot names");  // compat-alias\n'
     '  CHECK(parse_source("espnow", &so)'),
    # --- docs
    ("CLAUDE.md", "(code still says `MASTER` / `NODE` until #51)", "(code: `Role::BASE` / `Role::RECEIVER`)"),
    ("docs/manual/usage.md", "## Recommended modes\n",
     "## Terms\n\n"
     "- **AP**: any Wi-Fi access point whose beacons carry the TSF used as the time reference. A phone hotspot is one kind of AP, "
     "a router another. Each AP has its own independent TSF, so a group must use one AP. Option `source: ap` "
     "(the old name `hotspot` and the YAML key `hotspot_ssid` still work; the new key is `ap_ssid`). <!-- compat-alias -->\n"
     "- **base** / **receiver**: the two roles (`role: base` / `role: receiver`; the old names `master` / `node` still work). <!-- compat-alias -->\n"
     "- **online**: connected to the AP (the online phase of the hybrid power mode).\n\n"
     "## Recommended modes\n"),
]

# ---------------------------------------------------------------- 5. hwtest.py (STRING)
RAW = re.compile(r'(?<![\w"])r"((?:[^"\\]|\\.)*)"')


def cjk(text):  # 熱點 -> AP, with a space next to CJK text; phone-side wording keeps 熱點
    def sub(m):
        a, b = m.string[:m.start()][-1:], m.string[m.end():][:1]
        cj = lambda c: "\u4e00" <= c <= "\u9fff"
        return (" " if a and cj(a) else "") + "AP" + (" " if b and cj(b) else "")
    return re.sub(r"(?<![手機行動個人開關閉])熱點(?!畫面|設定)", sub, text)


def hwtest(text):
    """Log-matching regexes (raw strings) accept the old and the new log texts."""
    def raw(s):
        s = re.sub(r"(?<!ap\|)\bhotspot\b", "(?:AP|ap|hotspot)", s)
        s = re.sub(r"(?<!base\|)\bmaster\b", "(?:base|master)", s)
        return 'r"' + s + '"'

    def other(t):
        return cjk(per_line(t, lambda l: prose(idents(l), False)))

    out, last = [], 0
    for m in RAW.finditer(text):
        out.append(other(text[last:m.start()]))
        out.append(raw(idents(m.group(1))))
        last = m.end()
    out.append(other(text[last:]))
    return "".join(out)


# ---------------------------------------------------------------- 6. README.md (DOC, explicit list; review the result)
README = [
    ("用手機熱點或一顆 ESP32 master 當時間基準", "用 AP（手機熱點或路由器）或一顆 ESP32 base 當時間基準"),
    ("熱點與 ESP-NOW 對時", "AP 與 ESP-NOW 對時"),
    ("node 上線時會學到熱點名稱", "node 上線時會學到 AP 名稱"),
    ("聽得到熱點就用熱點，沒有才用基地台", "聽得到 AP 就用 AP，沒有才用基地台"),
    ("`source: hotspot`（預設，手機熱點 beacon 的 TSF", "`source: ap`（預設，AP（例如手機熱點）beacon 的 TSF"),
    ("`source: hotspot`、`resync_interval", "`source: ap`、`resync_interval"),
    ("hotspot_ssid:", "ap_ssid:"),
]


# ---------------------------------------------------------------- 7. link anchors of renamed headings (DOC)
ANCHORS = {
    "#14-receiver-auto-hotspot-and-base-switching": "#14-receiver-auto-ap-and-base-switching",
    "#16-base-keep-the-timeline-after-the-hotspot-disappears": "#16-base-keep-the-timeline-after-the-ap-disappears",
    "#15-base-act-as-clock-without-a-hotspot-switch-when-the-hotspot-appears-whole-group-jumps-once":
        "#15-base-act-as-clock-without-an-ap-switch-when-the-ap-appears-whole-group-jumps-once",
    "#20-time-of-day-as-timecode-hotspot-mode": "#20-time-of-day-as-timecode-ap-mode",
}


# ---------------------------------------------------------------- driver
def transform(rel, text, is_code):
    t = text
    if rel == "tools/hwtest.py":
        t = hwtest(t)
    elif rel not in PATCH_ONLY:
        for a, b in PHRASES:
            t = "".join(ln if MARK in ln else ln.replace(a, b) for ln in t.splitlines(keepends=True))
        t = per_line(t, idents)
        t = per_line(t, lambda l: prose(l, is_code))
    for f, a, b in PATCHES:
        if f == rel and a in t and b not in t:
            t = t.replace(a, b, 1)
    for a, b in ANCHORS.items():
        t = t.replace(a, b)
    return t


def main():
    changed, targets = 0, [(p, p.suffix in CODE_SUFFIX) for p in files()]
    targets += [(ROOT / n, False) for n in PATCH_ONLY]
    for p, is_code in targets:
        rel = p.relative_to(ROOT).as_posix()
        old = p.read_text(encoding="utf-8")
        new = transform(rel, old, is_code)
        if new != old:
            changed += 1
            print("change", rel)
            if not CHECK:
                p.write_text(new, encoding="utf-8")
    p = ROOT / "README.md"
    old = p.read_text(encoding="utf-8")
    new = old
    for a, b in README:
        new = new.replace(a, b)
    if new != old:
        changed += 1
        print("change README.md (explicit phrase list only)")
        if not CHECK:
            p.write_text(new, encoding="utf-8")
    missing = []
    if not CHECK:
        for f, a, b in PATCHES:
            if b not in (ROOT / f).read_text(encoding="utf-8"):
                missing.append((f, a[:70]))
    for f, a in missing:
        print("PATCH NOT FOUND:", f, repr(a))
    print("files changed:", changed)
    sys.exit(1 if (CHECK and changed) or missing else 0)


if __name__ == "__main__":
    main()
