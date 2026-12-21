#!/usr/bin/env python3
"""Draws the wiring diagrams in docs/img/ (SVG + PNG).

    pip install schemdraw matplotlib pillow
    python3 tools/draw_schematics.py
"""

from pathlib import Path

import schemdraw
import schemdraw.elements as elm

OUT = Path(__file__).resolve().parent.parent / "docs" / "img"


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


def draw_bare_xiao(path, backend):
    """One bare XIAO ESP32C3 (no carrier board): every connection it needs, with
    boards/xiao-esp32c3-bare.json. LTC goes straight into a LINE input; GPIO7 is the
    optional audio reference track output (PDM) through an RC low-pass."""
    schemdraw.use(backend)
    with schemdraw.Drawing(show=False) as d:
        d.config(unit=2.4, fontsize=11, bgcolor="white")
        x_in = 9.0
        # LTC -> line-in
        g5 = elm.Dot(open=True).at((0, 0)).label("GPIO5 (D3)\nLTC out", loc="left")
        d += g5
        d += elm.Line().right().tox(x_in).at(g5.center)
        d += elm.Dot(open=True).label("Tip (L)", loc="right")
        gnd = elm.Dot(open=True).at((0, -1.6)).label("GND", loc="left")
        d += gnd
        d += elm.Line().right().tox(x_in).at(gnd.center)
        d += elm.Dot(open=True).label("Sleeve (GND)", loc="right")
        d += elm.Label().at((x_in + 0.2, 1.3)).label("recorder / PC  LINE-IN", halign="left")
        # GPIO6 not connected
        g6 = elm.Dot(open=True).at((0, -3.2)).label("GPIO6 (D4)", loc="left")
        d += g6
        d += elm.Label().at((0.4, -3.2)).label("not connected (line tap, carrier board only)", halign="left")
        # GPIO7 PDM -> RC low-pass -> headphones / scope (optional)
        g7 = elm.Dot(open=True).at((0, -5.0)).label("GPIO7 (D5)\naudio PDM\n(optional)", loc="left")
        d += g7
        r = elm.Resistor().right().at(g7.center).label("1 kΩ")
        d += r
        n = elm.Dot()
        d += n
        d += elm.Capacitor().down().at(n.center).label("100 nF", loc="bottom")
        d += elm.Ground()
        d += elm.Line().right().tox(x_in).at(n.center)
        d += elm.Dot(open=True).label("headphones / scope\n(tip; sleeve to GND)\naudio test AU only", loc="right")
        # board-level notes
        d += elm.Label().at((-2.6, -9.6)).label(
            "XIAO ESP32C3, no carrier board (boards/xiao-esp32c3-bare.json).\n"
            "U.FL antenna: REQUIRED (no antenna on the board).  USB-C: power + serial log.\n"
            "LINE input only (3.3 V p-p square wave). NEVER a camera MIC input or anything with plug-in power.\n"
            "No battery divider: set low_battery_cutoff: 0 and low_battery_warning: 0 in ltc_gen:.\n"
            "No LED, no USB detect pin. Two boards in one recorder: second GPIO5 to Ring (R), shared GND.",
            halign="left",
        )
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
    only = set(sys.argv[1:])  # optional: names to draw, e.g. bare-xiao
    for name, fn in (
        ("ltc-output", draw_output),
        ("mic-passthrough", draw_passthrough),
        ("audio-reference", draw_audio_reference),
        ("audio-l-tap", draw_audio_l_tap),
        ("dev-test", draw_dev_test),
        ("bare-xiao", draw_bare_xiao),
    ):
        if only and name not in only:
            continue
        fn(OUT / f"{name}.svg", "svg")
        fn(OUT / f"{name}.png", "matplotlib")
        flatten_white(OUT / f"{name}.png")
        print("wrote", OUT / f"{name}.svg", OUT / f"{name}.png")


if __name__ == "__main__":
    main()
