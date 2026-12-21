#!/usr/bin/env python3
"""Draws the wiring diagrams in docs/img/ (SVG + PNG).

    pip install schemdraw matplotlib pillow
    python3 tools/draw_schematics.py
"""

import ast
from pathlib import Path

import schemdraw
import schemdraw.elements as elm

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "docs" / "img"
PCB = ROOT / "hardware" / "pcb" / "ltc_node_pcb.py"


def output_stage(d, x0=0.0, y0=0.0, tip_label="Tip → camera / recorder", ground=True):
    """Two resistor taps + shunt + DC block. Returns (node, tip, ground) anchors."""
    g5 = elm.Dot(open=True).at((x0, y0)).label("GPIO5 (D3)\nmic tap", loc="left")
    d += g5
    r1 = elm.Resistor().right().at(g5.center).label("R1 220 kΩ")
    d += r1
    n = elm.Dot().at(r1.end)
    d += n
    g6 = elm.Dot(open=True).at((x0, y0 - 2.4)).label("GPIO6 (D4)\nline tap", loc="left")
    d += g6
    r2 = elm.Resistor().right().at(g6.center).label("R2 4.7 kΩ")
    d += r2
    p = elm.Dot().at(r2.end)
    d += p
    d += elm.Line().up().toy(n.center).at(p.center)
    # DC block to the jack tip, drawn well to the right
    d += elm.Line().right(1.0).at(n.center)
    c1 = elm.Capacitor().right().label("C1 1 µF")
    d += c1
    d += elm.Line().right(2.2)
    tip = elm.Dot(open=True).label(tip_label, loc="right")
    d += tip
    # shunt to ground: R3 with C2 in parallel
    r3 = elm.Resistor().down().at(p.center).label("R3 1 kΩ", loc="top")
    d += r3
    d += elm.Line().right(2.0).at(p.center)
    c2 = elm.Capacitor().down().label("C2 22 nF", loc="bottom")
    d += c2
    d += elm.Line().left().tox(r3.end).at(c2.end)
    gnd = elm.Dot().at(r3.end)
    d += gnd
    if ground:
        d += elm.Ground().at(gnd.center)
    return n, tip, gnd


def draw_output(path, backend):
    schemdraw.use(backend)
    with schemdraw.Drawing(show=False) as d:
        d.config(unit=2.4, fontsize=11, bgcolor="white")
        n, tip, gnd = output_stage(d)
        # sleeve
        s = elm.Dot(open=True).at((tip.center[0], gnd.center[1])).label("Sleeve (GND)", loc="right")
        d += s
        d += elm.Line().left().tox(gnd.center).at(s.center)
        d += elm.Label().at((-2.0, gnd.center[1] - 1.6)).label(
            "mic : only GPIO5 drives, GPIO6 floats → ≈ 15 mV p-p\n"
            "line: only GPIO6 drives, GPIO5 floats → ≈ 0.6 V p-p (≈ -10 dBV)\n"
            "C2: time constant ≈ 22 µs, 10–90 % rise ≈ 48 µs. Ring can carry other audio.",
            halign="left",
        )
        d.save(str(path), dpi=200) if backend == "matplotlib" else d.save(str(path))


def draw_passthrough(path, backend):
    schemdraw.use(backend)
    with schemdraw.Drawing(show=False) as d:
        d.config(unit=2.4, fontsize=11, bgcolor="white")
        n, tip, gnd = output_stage(d, x0=0.0, y0=0.0, tip_label="Tip  (OUT jack)", ground=False)
        xo = tip.center[0]
        # output jack ring / sleeve, input jack on the far left
        y_ring, y_sl = 2.2, gnd.center[1] - 1.6
        xin = -4.2
        rin = elm.Dot(open=True).at((xin, y_ring)).label("Ring  (IN jack)\nfrom microphone", loc="left")
        d += rin
        d += elm.Line().right().tox(xo).at(rin.center)
        d += elm.Dot(open=True).at((xo, y_ring)).label("Ring  (OUT jack)\nmic audio, passive", loc="right")
        tin = elm.Dot(open=True).at((xin, y_ring - 1.0)).label("Tip  (IN jack)\nnot connected", loc="left")
        d += tin
        sin = elm.Dot(open=True).at((xin, y_sl)).label("Sleeve  (IN jack)", loc="left")
        d += sin
        d += elm.Line().right().tox(xo).at(sin.center)
        d += elm.Dot(open=True).at((xo, y_sl)).label("Sleeve  (OUT jack)", loc="right")
        # single ground point: shunt ground and ESP32 GND meet the sleeve here only
        d += elm.Line().down().toy(y_sl).at(gnd.center)
        star = elm.Dot().at((gnd.center[0], y_sl))
        d += star
        d += elm.Label().at((gnd.center[0] + 0.2, y_sl - 0.35)).label("single ground point\n(ESP32 GND joins here only)", halign="left", valign="top")
        d.save(str(path), dpi=200) if backend == "matplotlib" else d.save(str(path))


def draw_audio_reference(path, backend):
    """Audio reference mode (planned): PDM output injected into the Ring line
    through 470 kΩ, sharing it with the microphone passthrough."""
    schemdraw.use(backend)
    with schemdraw.Drawing(show=False) as d:
        d.config(unit=2.4, fontsize=11, bgcolor="white")
        g = elm.Dot(open=True).at((0, 0)).label("GPIO (PDM)\npin TBD", loc="left")
        d += g
        ra = elm.Resistor().right().at(g.center).label("1.8 kΩ")
        d += ra
        n1 = elm.Dot().at(ra.end)
        d += n1
        d += elm.Capacitor().down().at(n1.center).label("10 nF", loc="bottom")
        d += elm.Ground()
        rb = elm.Resistor().right().at(n1.center).label("18 kΩ")
        d += rb
        n2 = elm.Dot().at(rb.end)
        d += n2
        d += elm.Capacitor().down().at(n2.center).label("1 nF", loc="bottom")
        d += elm.Ground()
        d += elm.Capacitor().right().at(n2.center).label("1 µF\nDC block")
        d += elm.Resistor().right().label("470 kΩ")
        d += elm.Line().up(2.4)
        j = elm.Dot()
        d += j
        # Ring line: microphone in -> out, untouched
        y_ring = j.center[1]
        x_out = j.center[0] + 4.0
        rin = elm.Dot(open=True).at((-2.2, y_ring)).label("Ring  (IN jack)\nfrom microphone", loc="left")
        d += rin
        d += elm.Line().right().tox(x_out).at(rin.center)
        d += elm.Dot(open=True).at((x_out, y_ring)).label(
            "Ring  (OUT jack)\nmic + reference audio\n→ camera input (≈ 2 kΩ bias)", loc="right")
        d += elm.Label().at((-2.2, -4.6)).label(
            "Two RC stages ≈ 8.8 kHz each, both before the 470 kΩ.\n"
            "Level ≈ 3.3 V × 2.2 kΩ / 470 kΩ ≈ 15 mV p-p (depends on the camera input).\n"
            "PDM pin high-impedance → Ring is the plain microphone passthrough.\n"
            "Sleeve and the L-channel LTC stage are unchanged (see ltc-output / mic-passthrough).",
            halign="left",
        )
        d.save(str(path), dpi=200) if backend == "matplotlib" else d.save(str(path))


def draw_audio_l_tap(path, backend):
    """Audio reference mode (planned): a third tap on the L-channel LTC node so
    the L channel can carry broadcast track 1 instead of LTC (mode 2)."""
    schemdraw.use(backend)
    with schemdraw.Drawing(show=False) as d:
        d.config(unit=2.4, fontsize=11, bgcolor="white")
        x_node = 9.6
        taps = (
            ("GPIO5 (D3)\nLTC mic tap", [("R1 220 kΩ", 9.6)], 0.0),
            ("GPIO6 (D4)\nLTC line tap", [("R2 4.7 kΩ", 9.6)], -2.4),
        )
        ends = []
        for label, _, y in taps:
            g = elm.Dot(open=True).at((0, y)).label(label, loc="left")
            d += g
            r = elm.Resistor().right().at(g.center).label(_[0][0])
            d += r
            d += elm.Line().right().tox(x_node)
            ends.append(d.here)
        # audio tap: first RC stage, then 220 kΩ into the node
        y = -4.8
        g = elm.Dot(open=True).at((0, y)).label("GPIO (SDM)\npin TBD\naudio track 1", loc="left")
        d += g
        d += elm.Resistor().right().at(g.center).label("1.8 kΩ")
        n1 = elm.Dot()
        d += n1
        d += elm.Capacitor().down().at(n1.center).label("10 nF", loc="bottom")
        d += elm.Ground()
        d += elm.Resistor().right().at(n1.center).label("220 kΩ")
        d += elm.Line().right().tox(x_node)
        ends.append(d.here)
        # join the taps into one node
        top = elm.Dot().at((x_node, 0.0))
        d += top
        d += elm.Line().down().toy(-4.8).at(top.center)
        d += elm.Dot().at((x_node, -2.4))
        d += elm.Dot().at((x_node, -4.8))
        # DC block to Tip
        d += elm.Line().right(1.0).at(top.center)
        d += elm.Capacitor().right().label("C1 1 µF")
        d += elm.Line().right(1.4)
        d += elm.Dot(open=True).label("Tip (OUT jack)\nLTC or audio track 1", loc="right")
        # shunt R3 // C2
        d += elm.Line().down(1.2).at((x_node, -4.8))
        jn = elm.Dot()
        d += jn
        d += elm.Resistor().down().at(jn.center).label("R3 1 kΩ", loc="top")
        d += elm.Ground()
        d += elm.Line().right(1.8).at(jn.center)
        d += elm.Capacitor().down().label("C2 22 nF", loc="bottom")
        d += elm.Ground()
        d += elm.Label().at((-2.2, -11.2)).label(
            "Software drives one pin, the others are high-impedance:\n"
            "  mode 1: GPIO5 (LTC mic) or GPIO6 (LTC line)\n"
            "  mode 2: SDM pin (track 1); R3 // C2 forms the second filter stage (≈ 7 kHz)\n"
            "Same R3 / C2 / C1 as the LTC output; only 1.8 kΩ, 10 nF and 220 kΩ are new.",
            halign="left",
        )
        d.save(str(path), dpi=200) if backend == "matplotlib" else d.save(str(path))


def draw_dev_test(path, backend):
    """Development / functional tests only: no parts at all. GPIO straight into
    a LINE input (never a mic input with plug-in power)."""
    schemdraw.use(backend)
    with schemdraw.Drawing(show=False) as d:
        d.config(unit=2.4, fontsize=11, bgcolor="white")
        x_in = 9.0
        a = elm.Dot(open=True).at((0, 0)).label("XIAO A\nGPIO5 (D3)", loc="left")
        d += a
        d += elm.Line().right().tox(x_in).at(a.center)
        d += elm.Dot(open=True).label("Tip  (L)", loc="right")
        b = elm.Dot(open=True).at((0, -2.0)).label("XIAO B\nGPIO5 (D3)", loc="left")
        d += b
        d += elm.Line().right().tox(x_in).at(b.center)
        d += elm.Dot(open=True).label("Ring  (R)", loc="right")
        ga = elm.Dot(open=True).at((0, -4.0)).label("XIAO A  GND", loc="left")
        d += ga
        gb = elm.Dot(open=True).at((0, -5.4)).label("XIAO B  GND", loc="left")
        d += gb
        j = elm.Dot().at((4.5, -4.0))
        d += elm.Line().right().tox(j.center).at(ga.center)
        d += j
        d += elm.Line().right().tox(4.5).at(gb.center)
        d += elm.Line().up().toy(j.center).at((4.5, -5.4))
        d += elm.Line().right().tox(x_in).at(j.center)
        d += elm.Dot(open=True).label("Sleeve (GND)", loc="right")
        d += elm.Label().at((x_in + 0.2, 1.4)).label("recorder / PC  LINE-IN", halign="left")
        d += elm.Label().at((-2.6, -7.2)).label(
            "Functional tests only: no resistors or capacitors; noise, S/N and level are not considered.\n"
            "LINE input only (3.3 V p-p square wave; clipping does not matter for LTC decoding).\n"
            "NEVER a camera MIC input or anything with plug-in power: its 2-5 V bias would drive the GPIO.\n"
            "Power both boards from the same computer / USB hub so the grounds are common.\n"
            "One board only: use Tip, leave Ring open.  Audio mode: PDM / SDM pin in place of GPIO5.",
            halign="left",
        )
        d.save(str(path), dpi=200) if backend == "matplotlib" else d.save(str(path))


# ---------------------------------------------------------------------------
# per-version wiring diagrams: one complete diagram per board profile
# ---------------------------------------------------------------------------
def box(d, x0, y0, x1, y1, title=None, dashed=False, title_loc="top"):
    """Rectangle from four lines, optional title above (or inside) it."""
    ls = "--" if dashed else "-"
    for a, b in (((x0, y0), (x1, y0)), ((x1, y0), (x1, y1)), ((x1, y1), (x0, y1)), ((x0, y1), (x0, y0))):
        d += elm.Line().at(a).to(b).linestyle(ls).linewidth(1.2 if dashed else 2)
    if title:
        if title_loc == "top":
            d += elm.Label().at((x0, max(y0, y1) + 0.35)).label(title, halign="left", valign="bottom")
        else:
            d += elm.Label().at((x0 + 0.3, max(y0, y1) - 0.3)).label(title, halign="left", valign="top")


def xiao(d, pins, top, bottom, x=0.0, width=5.2, name="Seeed XIAO\nESP32C3",
         antenna="U.FL antenna\nREQUIRED (none on the board)", usb="USB-C\npower in\n+ charging\n+ serial log"):
    """A board (default XIAO ESP32C3) as a box whose right edge is x; pins: [(y, label)] on
    that edge. Antenna drawn on top (antenna=None: none), USB-C noted on the left.
    Returns {label: (x, y)}."""
    box(d, x - width, top, x, bottom)
    d += elm.Label().at((x - width / 2, top - 0.5)).label(name, valign="top", fontsize=12)
    out = {}
    for y, label in pins:
        d += elm.Dot(open=True).at((x, y))
        d += elm.Label().at((x - 0.25, y)).label(label, halign="right")
        out[label] = (x, y)
    if antenna:
        ax = x - width + 1.0
        d += elm.Line().at((ax, top)).up(0.8)
        d += elm.Antenna().label(antenna, loc="right", ofst=(0.3, 0))
    d += elm.Label().at((x - width - 0.3, (top + bottom) / 2)).label(usb, halign="right")
    return out


def pcb_netlist(rev, path=PCB):
    """Parts and nets of carrier board version rev ("v0.4", "v0.5"), read from the PCB
    generator's source (ast only, so shapely is not needed): top-level statements, with
    `if AUDIO_FOOTPRINTS:` blocks taken only from v0.5 on. Returns ({ref: value}, {net: [ref.pin]})."""
    audio = rev != "v0.4"

    def statements(body):
        for st in body:
            if isinstance(st, ast.If) and getattr(st.test, "id", "") == "AUDIO_FOOTPRINTS":
                yield from statements(st.body if audio else st.orelse)
            elif not isinstance(st, (ast.FunctionDef, ast.ClassDef)):
                yield st

    values, pinnets = {}, {}
    nodes = [n for st in statements(ast.parse(path.read_text()).body) for n in ast.walk(st)]
    for node in nodes:
        if isinstance(node, ast.Assign) and any(getattr(t, "id", "") == "xiao_nets" for t in node.targets):
            pinnets["U1"] = ast.literal_eval(node.value)
    for node in nodes:
        if isinstance(node, ast.Assign) and isinstance(node.targets[0], ast.Subscript) \
                and getattr(node.targets[0].value, "id", "") == "xiao_nets":
            pinnets["U1"][ast.literal_eval(node.targets[0].slice)] = ast.literal_eval(node.value)
        if not (isinstance(node, ast.Call) and isinstance(node.func, ast.Name)
                and node.args and isinstance(node.args[0], ast.Constant)):
            continue  # skips the generic place() call inside r0603()
        if node.func.id == "r0603":
            ref, value, _, _, _, n1, n2 = (ast.literal_eval(a) for a in node.args[:7])
            values[ref], pinnets[ref] = value, {"1": n1, "2": n2}
        elif node.func.id == "place":
            ref, value = ast.literal_eval(node.args[0]), ast.literal_eval(node.args[1])
            values[ref] = value
            if ref != "U1":
                pinnets[ref] = ast.literal_eval(node.args[7])
    nets = {}
    for ref, pins in pinnets.items():
        for pin, net in pins.items():
            if net:
                nets.setdefault(net, []).append(f"{ref}.{pin}")
    return values, {k: sorted(v) for k, v in nets.items()}


# The carrier diagrams below are drawn by hand from these net lists. If
# ltc_node_pcb.py changes, the check fails: redraw, or add a new hardware
# version with its own profile and diagram.
CARRIER_V04_NETS = {
    "BAT+": ["J3.1", "SW1.1"],
    "BSENSE": ["R8.2", "R9.1", "U1.2"],
    "GND": ["C2.1", "D1.1", "J1.S", "J2.S", "J3.2", "R3.1", "R5.1", "R9.2", "U1.13", "U1.22"],
    "LED_A": ["D1.2", "R7.2"],
    "LED_DRV": ["R7.1", "U1.8"],
    "LTC_LINE": ["R2.2", "U1.5"],
    "LTC_MIC": ["R1.2", "U1.4"],
    "NODE": ["C1.2", "C2.2", "R1.1", "R2.1", "R3.2"],
    "RING": ["J1.R", "J2.R"],
    "TIP_OUT": ["C1.1", "J1.T"],
    "VBAT": ["R8.1", "SW1.2", "U1.21"],
    "VBUS": ["R4.2", "U1.14"],
    "VBUS_SENSE": ["R4.1", "R5.2", "U1.11"],
}
# v0.5 = v0.4 + the (unfitted) audio reference track network on GPIO7 -> RING
CARRIER_V05_NETS = {
    **CARRIER_V04_NETS,
    "AUDIO_PDM": ["R10.2", "U1.6"],
    "AUD_RC1": ["C3.2", "R10.1", "R11.2"],
    "AUD_RC2": ["C4.2", "C5.2", "R11.1"],
    "AUD_INJ": ["C5.1", "R12.2"],
    "GND": sorted(CARRIER_V04_NETS["GND"] + ["C3.1", "C4.1"]),
    "RING": ["J1.R", "J2.R", "R12.1"],
}
CARRIER_NETS = {"v0.4": CARRIER_V04_NETS, "v0.5": CARRIER_V05_NETS}


def nice(value):
    """'220k' -> '220 kΩ', '22nF' -> '22 nF', '1uF' -> '1 µF', '330' -> '330 Ω'."""
    for suf, unit in (("nF", " nF"), ("uF", " µF"), ("pF", " pF")):
        if value.endswith(suf):
            return value[: -len(suf)] + unit
    if value[-1] in "kM":
        return value[:-1] + " " + value[-1] + "Ω"
    if value.replace(".", "").isdigit():
        return value + " Ω"
    return value


def jack(d, x, ys, title):
    """3.5 mm jack: terminals [(y, name, note)] at x, dashed box to the right."""
    for y, name, note in ys:
        d += elm.Dot(open=True).at((x, y)).label(f"{name}  {note}" if note else name, loc="right", ofst=(0.15, 0))
    top, bot = max(y for y, _, _ in ys) + 0.7, min(y for y, _, _ in ys) - 0.7
    box(d, x - 0.4, top, x + 7.6, bot, title=title, dashed=True)


def draw_wiring_bare(path, backend):
    """Bare XIAO ESP32C3 (no carrier board), profile boards/xiao-esp32c3-bare.json:
    only the connections the board itself has. No test-only parts."""
    schemdraw.use(backend)
    with schemdraw.Drawing(show=False) as d:
        d.config(unit=2.4, fontsize=11, bgcolor="white")
        d += elm.Label().at((-7.5, 5.2)).label(
            "Bare XIAO ESP32C3, no carrier board  ·  profile xiao-esp32c3-bare",
            halign="left", fontsize=14)
        pins = xiao(d, [(0.0, "D3  GPIO5"), (-1.6, "GND"), (-3.4, "D4  GPIO6"), (-5.0, "D5  GPIO7"),
                        (-6.8, "D7  GPIO20")],
                    top=1.4, bottom=-8.4)
        xj = 7.0
        d += elm.Line().at(pins["D3  GPIO5"]).right().tox(xj)
        d += elm.Label().at((1.2, 0.35)).label("LTC, 3.3 V p-p", halign="left", valign="bottom")
        d += elm.Line().at(pins["GND"]).right().tox(xj)
        jack(d, xj, [(0.0, "Tip", "LTC"), (-1.6, "Sleeve", "GND")],
             "3.5 mm plug → recorder / PC  LINE input")
        d += elm.Label().at((0.6, -3.4)).label("not connected (line tap: carrier board only)", halign="left")
        d += elm.Line().at(pins["D5  GPIO7"]).right(1.2)
        d += elm.Dot(open=True)
        d += elm.Label().at((1.6, -5.0)).label(
            "audio reference track output (optional, see audio test);\nnothing connected for LTC", halign="left")
        # optional lock LED (same as the carrier board): D7 -> 330 ohm -> LED -> GND
        d += elm.Line().at(pins["D7  GPIO20"]).right(0.8)
        d += elm.Resistor().right().label("330 Ω")
        d += elm.LED().right().label("LED", loc="bottom")
        d += elm.Line().right(0.6)
        d += elm.Ground()
        d += elm.Label().at((8.4, -6.8)).label(
            "optional lock LED (the C3 has no user LED);\nESPHome: led_pin GPIO20 is the default;\nnative with the bare profile: set led_pin 20", halign="left")
        d += elm.Label().at((-7.5, -9.6)).label(
            "LINE inputs only. NEVER a camera MIC input or anything with plug-in power:\n"
            "its 2–5 V bias would be driven into the GPIO (use the carrier board for cameras).\n"
            "No battery divider: set low_battery_cutoff: 0 and low_battery_warning: 0 under ltc_gen:.\n"
            "No USB detect pin, no mic passthrough; the lock LED on D7 is optional.  Profile: boards/xiao-esp32c3-bare.json.",
            halign="left", valign="top")
        d.save(str(path), dpi=200) if backend == "matplotlib" else d.save(str(path))


def draw_wiring_carrier_v04(path, backend):
    """Carrier board hw-carrier-v0.4 (hardware/pcb/ltc_node_pcb.py --rev v0.4), profile
    boards/xiao-esp32c3-carrier-v0.4.json: every part and net on the PCB."""
    draw_carrier(path, backend, "v0.4")


def draw_wiring_carrier_v05(path, backend):
    """Carrier board hw-carrier-v0.5: v0.4 plus the unfitted audio reference track
    network on GPIO7, profile boards/xiao-esp32c3-carrier-v0.5.json."""
    draw_carrier(path, backend, "v0.5")


def draw_carrier(path, backend, rev):
    values, nets = pcb_netlist(rev)
    if nets != CARRIER_NETS[rev]:
        raise SystemExit(f"{PCB.name} {rev}: nets differ from CARRIER_NETS[{rev!r}]; redraw the carrier diagram\n{nets}")
    audio = rev != "v0.4"
    dy = -2.0 if audio else 0.0  # room under the GPIO7 row for the audio network
    v = {k: nice(x) for k, x in values.items()}
    schemdraw.use(backend)
    with schemdraw.Drawing(show=False) as d:
        d.config(unit=2.4, fontsize=11, bgcolor="white")
        d += elm.Label().at((-8.0, 10.6)).label(
            f"Carrier board hw-carrier-{rev}  ·  profile xiao-esp32c3-carrier-{rev}",
            halign="left", fontsize=14)
        d += elm.Label().at((-8.0, 9.9)).label(
            f"nets from hardware/pcb/ltc_node_pcb.py{' --rev v0.4' if rev == 'v0.4' else ''}"
            "  ·  every ground symbol is the same GND net (ground pour)",
            halign="left", valign="top")
        y5, y6, y7 = 0.0, -2.4, -6.8
        y3, y20, y10, y5v, yvb, ygnd, ybm = (y + dy for y in (-9.4, -12.6, -15.4, -17.8, -20.6, -22.4, -23.8))
        pins = xiao(d, [(y5, "D3  GPIO5"), (y6, "D4  GPIO6"), (y7, "D5  GPIO7"), (y3, "D1  GPIO3"),
                        (y20, "D7  GPIO20"), (y10, "D10  GPIO10"), (y5v, "5V  (VBUS)"),
                        (yvb, "BAT+ pad\n(under module)"), (ygnd, "GND"), (ybm, "BAT− pad\n(under module)")],
                    top=1.6, bottom=-24.8 + dy, width=5.6)

        # ---- output stage: R1 mic tap, R2 line tap, R3 // C2 shunt, C1 DC block
        xn = 4.4
        d += elm.Line().at(pins["D3  GPIO5"]).right(0.8)
        d += elm.Resistor().right().label(f"R1 {v['R1']}\nmic tap")
        d += elm.Line().right().tox(xn)
        node = elm.Dot()
        d += node
        d += elm.Line().at(pins["D4  GPIO6"]).right(0.8)
        d += elm.Resistor().right().label(f"R2 {v['R2']}\nline tap")
        d += elm.Line().right().tox(xn)
        p = elm.Dot()
        d += p
        d += elm.Line().at(p.center).up().toy(y5)
        d += elm.Resistor().down().at(p.center).label(f"R3 {v['R3']}", loc="top")
        d += elm.Ground()
        d += elm.Line().at(p.center).right(2.2)
        d += elm.Capacitor().down().label(f"C2 {v['C2']}", loc="bottom")
        d += elm.Ground()
        d += elm.Line().at(node.center).right(1.0)
        d += elm.Capacitor().right().label(f"C1 {v['C1']}\nDC block")
        xj = 13.0
        d += elm.Line().right().tox(xj)

        # ---- jacks: J1 OUT to camera, J2 IN from microphone; Ring passes straight through
        yr1, ys1 = 2.0, -1.6
        yt2, ys2, yr2 = 7.0, 5.8, 4.4
        jack(d, xj, [(yr1, "Ring (R)", "mic audio, passed through"), (y5, "Tip (L)", "LTC"),
                     (ys1, "Sleeve", "GND")], "J1  OUT → camera  (3.5 mm TRS, CUI SJ1-3533NG)")
        jack(d, xj, [(yt2, "Tip", "not connected"), (ys2, "Sleeve", "GND"), (yr2, "Ring", "from microphone")],
             "J2  IN ← microphone  (3.5 mm TRS, CUI SJ1-3533NG)")
        xb = xj - 1.6
        d += elm.Line().at((xj, yr2)).left().tox(xb)
        d += elm.Line().down().toy(yr1)
        d += elm.Line().right().tox(xj)
        d += elm.Line().at((xj, ys2)).left(0.8)
        d += elm.Ground()
        d += elm.Line().at((xj, ys1)).left(0.8)
        d += elm.Ground()
        d += elm.Label().at((xb - 0.2, (yr1 + yr2) / 2)).label(
            "RING: copper only,\ncamera plug-in power\nreaches the mic", halign="right")

        if not audio:
            # ---- GPIO7: reserved audio output, nothing on the v0.4 PCB
            d += elm.Line().at(pins["D5  GPIO7"]).right(0.8)
            d += elm.Dot(open=True)
            d += elm.Label().at((1.2, y7)).label(
                "audio reference track output (audio_pin, optional)\n"
                "v0.4 PCB: pad NOT connected, no parts.  The planned passive network\n"
                "(not fitted unless audio is used): docs/dev/audio-reference.md",
                halign="left")
        else:
            # ---- GPIO7: audio reference track (PDM) -> 2 RC stages -> 1 uF -> 470k -> RING, NOT fitted
            d += elm.Line().at(pins["D5  GPIO7"]).right(0.8)
            d += elm.Resistor().right().label(f"R10 {v['R10']}")
            a1 = elm.Dot()
            d += a1
            d += elm.Capacitor().down().at(a1.center).label(f"C3 {v['C3']}", loc="bottom")
            d += elm.Ground()
            d += elm.Resistor().right().at(a1.center).label(f"R11 {v['R11']}")
            a2 = elm.Dot()
            d += a2
            d += elm.Capacitor().down().at(a2.center).label(f"C4 {v['C4']}", loc="bottom")
            d += elm.Ground()
            d += elm.Capacitor().right().at(a2.center).label(f"C5 {v['C5']}")
            d += elm.Resistor().right().label(f"R12 {v['R12']}")
            d += elm.Line().up().toy(yr1)
            d += elm.Line().right().tox(xb)
            d += elm.Dot()
            d += elm.Label().at((a2.center[0] + 2.2, y7 - 1.0)).label(
                "audio reference track (audio_pin, optional): footprints only,\n"
                "R10–R12 and C3–C5 NOT fitted (do-not-place); fit them to use audio.\n"
                "Unfitted: R12 is open, Ring = plain mic passthrough (as v0.4).\n"
                "Circuit: docs/dev/audio-reference.md", halign="left", valign="top")

        # ---- battery divider VBAT/2 -> GPIO3
        xd = 4.4
        d += elm.Line().at(pins["D1  GPIO3"]).right().tox(xd)
        bs = elm.Dot()
        d += bs
        d += elm.Resistor().right().at(bs.center).label(f"R8 {v['R8']}")
        d += elm.Line().right(0.6)
        d += elm.Dot(open=True).label("VBAT", loc="right")
        d += elm.Resistor().down().at(bs.center).label(f"R9 {v['R9']}", loc="bottom")
        d += elm.Ground()
        d += elm.Label().at((7.0, y3 - 1.3)).label("battery voltage ÷ 2 (ADC)", halign="left")

        # ---- lock LED
        d += elm.Line().at(pins["D7  GPIO20"]).right(0.8)
        d += elm.Resistor().right().label(f"R7 {v['R7']}")
        d += elm.LED().right().label(f"D1 {v['D1']}\nlock LED")
        d += elm.Ground().right()

        # ---- USB power detect 5V/2 -> GPIO10
        d += elm.Line().at(pins["D10  GPIO10"]).right().tox(xd)
        vs = elm.Dot()
        d += vs
        d += elm.Resistor().right().at(vs.center).label(f"R5 {v['R5']}")
        d += elm.Ground().right()
        d += elm.Resistor().down().at(vs.center).toy(y5v).label(f"R4 {v['R4']}", loc="bottom")
        d += elm.Dot()
        d += elm.Line().at(pins["5V  (VBUS)"]).right().tox(xd)
        d += elm.Label().at((7.4, y10 - 1.2)).label("USB power present: 5 V ÷ 2", halign="left")

        # ---- battery: J3 -> SW1 -> BAT+ pad (VBAT)
        d += elm.Line().at(pins["BAT+ pad\n(under module)"]).right(1.6)
        vb = elm.Dot().label("VBAT\n(to R8)", loc="bottom")
        d += vb
        d += elm.Line().right(0.6)
        d += elm.Switch().right().label("SW1 power\n(slide, pin 3 n.c.)")
        d += elm.Line().right(0.8).label("BAT+", loc="top")
        xj3 = d.here[0] + 0.8
        d += elm.Line().right().tox(xj3)
        d += elm.Dot(open=True).label("1  +", loc="right")
        yj2 = yvb - 1.4
        d += elm.Dot(open=True).at((xj3, yj2)).label("2  −", loc="right")
        d += elm.Line().at((xj3, yj2)).left(0.8)
        d += elm.Ground()
        box(d, xj3 - 0.4, yvb + 0.8, xj3 + 5.2, yj2 - 0.8,
            title="J3  battery, JST-PH 2.0\n1-cell LiPo (1000 mAh 503450)", dashed=True)
        d += elm.Line().at(pins["GND"]).right(0.8)
        d += elm.Ground()
        d += elm.Line().at(pins["BAT− pad\n(under module)"]).right(0.8)
        d += elm.Ground()

        unused = "D0 GPIO2, D2 GPIO4, " + ("" if audio else "D5 GPIO7, ") + "D6 GPIO21, D8 GPIO8, D9 GPIO9, 3V3"
        d += elm.Label().at((-8.0, -26.6 + dy)).label(
            "mic : only GPIO5 drives, GPIO6 high-impedance → ≈ 15 mV p-p into the camera mic input\n"
            "line: only GPIO6 drives, GPIO5 high-impedance → ≈ 0.6 V p-p (≈ -10 dBV)\n"
            "SW1 sits between the battery and the XIAO charger: charging needs SW1 ON. Check the battery's +/− before plugging in.\n"
            f"Unused XIAO pins: {unused}.\n"
            f"Profile boards/xiao-esp32c3-carrier-{rev}.json: pin 5, line_pin 6, led_pin 20, battery_pin 3 (divider 2.0), audio_pin 7.",
            halign="left", valign="top")
        d.save(str(path), dpi=200) if backend == "matplotlib" else d.save(str(path))

def draw_wiring_c6zero(path, backend):
    """PLANNED (#42): Waveshare ESP32-C6-Zero, bare. Pins from Waveshare's pinout image
    (wiki File:ESP32-C6-Zero_Pin.png). Proposed assignment avoids the strapping pins
    GPIO8/9/15 and the USB pins GPIO12/13; the firmware does not support this board yet."""
    schemdraw.use(backend)
    with schemdraw.Drawing(show=False) as d:
        d.config(unit=2.4, fontsize=11, bgcolor="white")
        d += elm.Label().at((-7.5, 5.6)).label(
            "PLANNED, not supported yet (#42): Waveshare ESP32-C6-Zero, bare",
            halign="left", fontsize=14)
        d += elm.Label().at((-7.5, 4.9)).label(
            "pin numbers from Waveshare's pinout; the GPIO assignment is a proposal", halign="left")
        pins = xiao(d, [(0.0, "GP18"), (-1.6, "GND"), (-3.4, "GP19"), (-5.0, "GP20"), (-6.8, "GP8")],
                    top=1.4, bottom=-8.4, name="Waveshare\nESP32-C6-Zero",
                    antenna="on-board ceramic antenna\n(no U.FL)", usb="USB-C\npower in\n+ serial log\n(no battery charger)")
        xj = 7.0
        d += elm.Line().at(pins["GP18"]).right().tox(xj)
        d += elm.Label().at((1.2, 0.35)).label("LTC, 3.3 V p-p (proposed pin)", halign="left", valign="bottom")
        d += elm.Line().at(pins["GND"]).right().tox(xj)
        jack(d, xj, [(0.0, "Tip", "LTC"), (-1.6, "Sleeve", "GND")],
             "3.5 mm plug → recorder / PC  LINE input")
        d += elm.Label().at((0.6, -3.4)).label("line tap (proposed): not connected on a bare board", halign="left")
        d += elm.Line().at(pins["GP20"]).right(1.2)
        d += elm.Dot(open=True)
        d += elm.Label().at((1.6, -5.0)).label("audio reference track output (proposed, optional)", halign="left")
        d += elm.Label().at((0.6, -6.8)).label(
            "on-board WS2812 RGB LED (DIN = GP8, nothing to wire):\nthe lock LED needs a WS2812 driver (RMT), not yet written",
            halign="left")
        d += elm.Label().at((-7.5, -9.6)).label(
            "LINE inputs only. NEVER a camera MIC input or anything with plug-in power.\n"
            "Do not use GP8 / GP9 (BOOT) / GP15 (strapping) or GP12 / GP13 (USB) for LTC.\n"
            "Chip / flash: the wiki says ESP32-C6FH4 (4 MB), the product page ESP32-C6FH8 (8 MB): check the marking.\n"
            "No battery charger, no battery divider: low_battery_cutoff: 0, low_battery_warning: 0.",
            halign="left", valign="top")
        d.save(str(path), dpi=200) if backend == "matplotlib" else d.save(str(path))


def draw_wiring_base_pcm1808(path, backend):
    """PLANNED (#43): base = bare XIAO ESP32C3 + PCM1808 I2S ADC module (line-in capture).
    The module has its own crystal and is the I2S master (48 kHz, 24 bit, 256 Fs); the C3
    receives as I2S slave. Proposed pins; the firmware does not capture audio yet."""
    schemdraw.use(backend)
    with schemdraw.Drawing(show=False) as d:
        d.config(unit=2.4, fontsize=11, bgcolor="white")
        d += elm.Label().at((-7.5, 5.6)).label(
            "PLANNED, not supported yet (#43): base = XIAO ESP32C3 + PCM1808 I2S ADC module (line-in)",
            halign="left", fontsize=14)
        d += elm.Label().at((-7.5, 4.9)).label(
            "module = I2S master with its own crystal (48 kHz / 24 bit / 256 Fs); C3 = I2S slave receiver; proposed pins",
            halign="left")
        ys = {"BCK": 0.0, "LRCK": -1.6, "DATA": -3.2, "GND": -4.8, "5V": -6.4}
        pins = xiao(d, [(ys["BCK"], "D2  GPIO4"), (ys["LRCK"], "D5  GPIO7"), (ys["DATA"], "D10  GPIO10"),
                        (ys["GND"], "GND"), (ys["5V"], "5V")],
                    top=1.4, bottom=-8.0, usb="USB-C\npower in\n(base: always\npowered)\n+ serial log")
        xm = 8.0
        for (src, name, note) in [("D2  GPIO4", "BCK", "out"), ("D5  GPIO7", "LRCK", "out"),
                                  ("D10  GPIO10", "DATA", "out"), ("GND", "GND", ""),
                                  ("5V", "5V pad", "(+ near USB) — or the module's USB-C, not both")]:
            d += elm.Line().at(pins[src]).right().tox(xm)
            d += elm.Dot(open=True).label(f"{name}  {note}" if note else name, loc="right", ofst=(0.15, 0))
        d += elm.Dot(open=True).at((xm, 1.6)).label("MCK  out: not connected (slave needs no MCLK)",
                                                     loc="right", ofst=(0.15, 0))
        box(d, xm - 0.4, 2.4, xm + 10.4, -7.2, title="PCM1808 module (I2S master, own crystal)", dashed=True)
        d += elm.Label().at((xm + 4.0, -8.2)).label(
            "3.5 mm stereo line in ← mixer / recorder line out\n(max 3 Vpp: consumer -10 dBV fits; pro +4 dBu needs a pad)",
            halign="center", valign="top")
        d += elm.Label().at((-7.5, -10.2)).label(
            "The ADC clock is independent of the base's clock (tens of ppm): the base must measure the capture rate\n"
            "and resample or time-stamp (like DacClock on the receiver).  Avoid the strapping pins GPIO2 / 8 / 9.\n"
            "On a base GPIO7 is free (bases do not play the reference track). Optional: LTC on D3, lock LED on D7 as on the bare board.",
            halign="left", valign="top")
        d.save(str(path), dpi=200) if backend == "matplotlib" else d.save(str(path))


def flatten_white(path):
    """schemdraw's matplotlib backend saves a transparent PNG; put it on white
    so it stays readable in dark mode."""
    from PIL import Image

    im = Image.open(path).convert("RGBA")
    bg = Image.new("RGBA", im.size, "white")
    Image.alpha_composite(bg, im).convert("RGB").save(path)


def main():
    import sys
    OUT.mkdir(parents=True, exist_ok=True)
    only = set(sys.argv[1:])  # optional: names to draw, e.g. wiring-xiao-esp32c3-bare
    for name, fn in (
        ("ltc-output", draw_output),
        ("mic-passthrough", draw_passthrough),
        ("audio-reference", draw_audio_reference),
        ("audio-l-tap", draw_audio_l_tap),
        ("dev-test", draw_dev_test),
        # one complete diagram per board profile (boards/<profile>.json); a new
        # hardware version adds a new entry, old ones stay
        ("wiring-xiao-esp32c3-bare", draw_wiring_bare),
        ("wiring-xiao-esp32c3-carrier-v0.4", draw_wiring_carrier_v04),
        ("wiring-xiao-esp32c3-carrier-v0.5", draw_wiring_carrier_v05),
        ("wiring-esp32-c6-zero", draw_wiring_c6zero),
        ("wiring-xiao-esp32c3-base-pcm1808", draw_wiring_base_pcm1808),
    ):
        if only and name not in only:
            continue
        fn(OUT / f"{name}.svg", "svg")
        fn(OUT / f"{name}.png", "matplotlib")
        flatten_white(OUT / f"{name}.png")
        print("wrote", OUT / f"{name}.svg", OUT / f"{name}.png")


if __name__ == "__main__":
    main()
