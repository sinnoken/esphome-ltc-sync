"""Run the shared validation vectors (parity_vectors.txt) through the ESPHome
schema helpers of components/ltc_gen/__init__.py (#59); test_params.cpp runs
the same file through ltc_params.h / ltc_settings.h.

ESPHome itself is not needed: __init__.py is loaded with a stand-in for the
esphome package (only the pure helpers are called, never the schema)."""
import importlib.util
import re
import sys
import types
from pathlib import Path

HERE = Path(__file__).resolve().parent
COMP = HERE.parent / "components" / "ltc_gen"


class Invalid(Exception):
    pass


class _Stub:
    """Anything ESPHome: attributes and calls give another stub (named after the attribute)."""

    def __init__(self, name="stub"):
        self._name = name

    def __getattr__(self, k):
        if k.startswith("__"):
            raise AttributeError(k)
        return _Stub(k)

    def __call__(self, *a, **kw):
        return _Stub(self._name)


class _Module(types.ModuleType):
    def __getattr__(self, k):
        if k.startswith("__"):
            raise AttributeError(k)
        return _Stub(k)


def _load_init():
    mods = {n: _Module(n) for n in ("esphome", "esphome.pins", "esphome.codegen", "esphome.components",
                                     "esphome.config_validation", "esphome.const", "esphome.final_validate")}
    cv = mods["esphome.config_validation"]
    cv.Invalid = Invalid
    cv.string = lambda v: v if isinstance(v, str) else str(v)
    const = mods["esphome.const"]
    for c in ("CHANNEL", "ID", "PIN", "TEMPERATURE", "TIME_ID"):
        setattr(const, "CONF_" + c, c.lower())
    for n, mod in mods.items():  # `import esphome.x as y` looks up the package attribute
        if n != "esphome":
            setattr(mods["esphome"], n.split(".")[1], mod)
    saved = {n: sys.modules.get(n) for n in mods}
    sys.modules.update(mods)
    try:
        spec = importlib.util.spec_from_file_location("ltc_gen_schema", COMP / "__init__.py")
        m = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(m)
    finally:
        for n, v in saved.items():
            if v is None:
                sys.modules.pop(n, None)
            else:
                sys.modules[n] = v
    return m


def _run(m, kind, args):
    """Result of one vector as text (ERR = rejected)."""
    try:
        if kind == "timecode":
            fps, text = args
            return str(m._start_frames(m._timecode(text), m._fps(fps)))
        (text,) = args[:1]
        if kind == "utc_offset":
            return str(m._utc_offset(text))
        if kind == "fps":
            return str(m.FPS[m._fps(text)])
        if kind == "role":
            if text not in m.ROLES:
                return "ERR"
            return "base" if m._is_base({m.CONF_ROLE: text}) else "receiver"
        if kind == "source":
            if text not in m.SOURCES:
                return "ERR"
            name = m.SOURCES[text]._name.lower()  # Source.AP / Source.AUTO
            # _validate_config turns the old "wifi" into ap + power_mode: always_online
            return name + "+always_online" if text == "wifi" else name
        if kind == "power_mode":
            return str(m.POWER_MODES[text]) if text in m.POWER_MODES else "ERR"
        if kind == "audio":
            return m._audio(text)
        if kind == "duration":
            key, ms = args
            m._check_ms(key, int(ms))
            return "OK"
        if kind == "length":
            key, n = args
            assert key == m.CONF_SYNC_GROUP, key
            return "OK" if 1 <= int(n) <= m.SYNC_GROUP_MAX else "ERR"
        if kind == "pins":
            pins = {k: int(v) for k, v in (p.split("=") for p in text.split(","))}
            m._check_pins(pins)
            return "OK"
    except Invalid:
        return "ERR"
    raise ValueError(f"unknown vector kind {kind}")


def main():
    m = _load_init()
    n = bad = 0
    for ln, line in enumerate((HERE / "parity_vectors.txt").read_text().splitlines(), 1):
        if not line.strip() or line.startswith("#"):
            continue
        f = line.split("|")
        kind, args, want = f[0], f[1:-1], f[-1]
        got = _run(m, kind, args)
        n += 1
        if got != want:
            bad += 1
            print(f"check_parity: line {ln} {line!r}: __init__.py gives {got}")
    # the C++ table's limits are the schema's
    table = (COMP / "ltc_settings.h").read_text()
    for key, (lo, hi) in m.LIMITS_MS.items():
        row = re.search(r'\{"%s", Scope::\w+, Kind::DURATION, nullptr, (\d+), (\d+),' % key, table)
        if row is None:
            continue  # ESPHome-only option (online_idle_timeout)
        tlo, thi = int(row.group(1)), int(row.group(2))
        if (0 if key in m.ZERO_OK else lo, hi) != (tlo, thi):
            bad += 1
            print(f"check_parity: {key}: __init__.py {lo}..{hi}, ltc_settings.h {tlo}..{thi}")
    if bad:
        sys.exit(1)
    print(f"check_parity: {n} vectors match")


if __name__ == "__main__":
    main()
