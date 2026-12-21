# Board profiles

The firmware depends only on the **chip** (C3, later S3 / classic ESP32); features, roles, power modes and pins are all configuration.
A **board profile** is "the pins and on-board features of this piece of hardware": the hardware (PCB) is released separately with `hw-*` tags,
and the board profile connects the hardware version to the firmware.

## Contents

A profile contains only the keys in the `components/ltc_gen/ltc_settings.h` parameter table whose scope is `BOARD`, plus `"version": 1`:

| key | Description |
|---|---|
| `pin` | LTC output GPIO (mic tap), required |
| `line_pin` | GPIO of the line tap; -1 = none (without it `output_level: line` cannot be selected) |
| `pps_pin` | one pulse per second (for measurement); -1 = not used |
| `led_pin` | lock LED; -1 = none |
| `battery_pin` | ADC GPIO of the battery divider; -1 = none |
| `battery_divider` | battery voltage = ADC voltage × this value (1..10, written as a string, for example `"2.0"`) |
| `audio_pin` | audio reference track output (PDM); -1 = none |

The file is a **partial profile**: the format is the same as the native firmware's `export`, and `ltc_params::from_json` reads it directly;
keys that are not written stay unchanged. JSON cannot hold comments, so all explanations are in this README. One GPIO cannot be given to two functions;
avoid strapping pins (GPIO2, 8, 9 on the C3).

## Existing profiles

| File | Hardware | Pins | Wiring diagram |
|---|---|---|---|
| `xiao-esp32c3-carrier-v0.5.json` | XIAO ESP32C3 plus the [carrier PCB](../hardware/README.md) `hw-carrier-v0.5` (current, not yet prototyped) | same pins as v0.4; audio_pin GPIO7 (D5) is now routed to the audio reference track network, whose 6 parts are footprints only (not fitted: fit them to use audio) | [wiring-xiao-esp32c3-carrier-v0.5.png](../docs/img/wiring-xiao-esp32c3-carrier-v0.5.png) |
| `xiao-esp32c3-carrier-v0.4.json` | XIAO ESP32C3 plus the [carrier PCB](../hardware/README.md) `hw-carrier-v0.4` (superseded by v0.5, never ordered) | pin GPIO5 (D3), line_pin GPIO6 (D4), led_pin GPIO20 (D7), battery_pin GPIO3 (D1, divider 2.0), audio_pin GPIO7 (D5, no parts on v0.4), pps not used | [wiring-xiao-esp32c3-carrier-v0.4.png](../docs/img/wiring-xiao-esp32c3-carrier-v0.4.png) |
| `xiao-esp32c3-bare.json` | XIAO only, perfboard wiring ([docs/manual/hardware.md](../docs/manual/hardware.md), [component-free wiring](../docs/dev/verify.md#component-free-wiring-for-development-functional-tests-only)) | pin GPIO5, line_pin GPIO6 (used when switching to line in functional tests), audio_pin GPIO7, everything else -1: no LED, no battery divider | [wiring-xiao-esp32c3-bare.png](../docs/img/wiring-xiao-esp32c3-bare.png) |
| `esp32dev-bare.json` | classic ESP32 dev board (`esp32dev`) as the base, replaces `examples/ltc-master.yaml`: LTC on GPIO26 only, everything else -1 (no line tap, LED, battery or audio output); build target `esp32-base` | — |

**One profile, one wiring diagram.** A new hardware version adds a new profile and a new `docs/img/wiring-<profile>.png` (drawn by `tools/draw_schematics.py`); the profiles and diagrams of older versions stay.

The defaults of `ltc-node.yaml` and of the native firmware's Kconfig both equal `xiao-esp32c3-carrier-v0.5.json` (same pins as v0.4; `check_boards.py` compares against v0.5).
`tools/check_boards.py` (run by CI) checks: only BOARD keys, `pin` is present, no duplicate GPIOs, values are in range,
and the default pins of `ltc-node.yaml` match the carrier profile.

## How to use

### Native ESP-IDF firmware

Use `import` in the serial console, then save and reboot (the profile is stored in NVS, and pins take effect only after a reboot):

```text
ltc> import "{\"version\": 1, \"pin\": 5, \"line_pin\": 6, \"pps_pin\": -1, \"led_pin\": 20, \"battery_pin\": 3, \"battery_divider\": \"2.0\"}"
ltc> show
ltc> save
ltc> restart
```

The `import` JSON goes inside double quotes, and the `"` inside must be escaped (`\"`); the limit is about 1000 characters per line, and all profiles are within it.
You can also squeeze the profile content into one line and paste it.

### ESPHome firmware

Replace the pins in `substitutions` at the top of `ltc-node.yaml` with the values from the profile (`pin` → `ltc_pin`):

```yaml
substitutions:
  ltc_pin: GPIO5        # pin
  line_pin: GPIO6       # line_pin          (if there is none, delete this line and the matching line in ltc_gen)
  led_pin: GPIO20       # led_pin
  battery_pin: GPIO3    # battery_pin
```

A pin that is -1 in the profile is written as `none` (not connected; `battery_pin: none` also drops the battery entities).
For another chip also change `board` (the ESPHome board, e.g. `esp32dev` for a classic ESP32).
`battery_divider` and `pps_pin` are in the `ltc_gen:` block of `ltc-node.yaml` (`battery_divider: 2.0`).
The defaults are already the carrier board; change them only when moving to another board.

**Build targets** (`tools/esphome_target.py`, also used by CI): a target is `ltc-node.yaml` plus the substitutions
for one board, taken from its profile, so there is no separate YAML per board:

```bash
python3 tools/esphome_target.py --list                 # esp32c3 esp32-base
python3 tools/esphome_target.py esp32-base compile     # classic ESP32 base: board esp32dev, esp32dev-bare.json, role base, channel 1
python3 tools/esphome_target.py esp32-base --args      # print the esphome command (to use the substitutions elsewhere)
```

The `esp32-base` target sets `channel: 1` (override: `python3 tools/esphome_target.py esp32-base -s channel 6 compile`),
which makes it a stand-alone base: without an AP name it switches off Wi-Fi 30 s after boot and broadcasts on its own
radio on that channel, like the former `examples/ltc-master.yaml`. With `-s channel 0` (not set) a base without an AP
name keeps Wi-Fi and keeps trying to connect (Home Assistant, OTA and the setup portal stay reachable).

## Adding a board

1. Copy the closest JSON, then change the file name (`<module>-<board>-v<version>.json`) and the values.
2. Run `python3 tools/check_boards.py`.
3. To build it with ESPHome, add a target to `TARGETS` in `tools/esphome_target.py` and to the CI matrix `target:` in `.github/workflows/ci.yml` (only if its chip or role differs from an existing target).
4. Add a `draw_wiring_*` function and entry for `wiring-<profile>` in `tools/draw_schematics.py`, run it, and add a row (with the diagram link) to the table above; when releasing the hardware (`hw-*` tag, see [docs/dev/models.md](../docs/dev/models.md)), name the matching profile in the Release notes.
