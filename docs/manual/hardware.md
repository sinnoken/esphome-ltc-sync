# Hardware: boards, battery and wiring

> Boards, battery, wiring and signal levels, for the bare XIAO and the carrier board. The optional carrier PCB and 3D-printed enclosure are in [hardware/README.md](../../hardware/README.md).

## Boards

| Use | Recommended | Notes |
|---|---|---|
| node | **Seeed XIAO ESP32C3** | built-in LiPo charging, comes with a U.FL external antenna (**there is no antenna on the board, you must connect one**), has a temperature sensor |
| node (alternative) | XIAO ESP32C6 / XIAO ESP32S3 | both have a temperature sensor; also 2.4 GHz only |
| base (`role: base`, ESP-NOW mode) | any ESP32 (example: M5StickC Plus2) | the radio is always on, so use USB or a power bank |

The original ESP32 has no usable built-in temperature sensor, so temperature compensation is turned off automatically when it runs as a node.

## Battery (estimates, measure them yourself)

| State | Current |
|---|---|
| Free-run (CPU 80 MHz + RMT) | about 15 mA |
| Sync window (3 s / 10 min, average) | about 0.4 mA |
| Misc. | about 0.5 mA |
| Subtotal (without LED) | about 16 mA |
| Locked LED blinking (`led_mode: blink`, default; 60 ms every 2 seconds, average, calculated) | about 0.1 mA |
| Locked LED steady (`led_mode: steady`; 3.3 V, 330 Ω, red, calculated) | about 4 mA |
| **Total (default blink)** | **about 16 mA** |
| Total (LED steady) | about 20 mA |

All of these are estimates and have not been measured. Run time ≈ capacity × 0.85 ÷ current: with the default blink (about 16 mA), 500 mAh gives about 26 h and **1000 mAh gives about 53 h (recommended)**; with the LED steady (about 20 mA), 500 mAh gives about 21 h and 1000 mAh about 42 h.

### Low-battery protection (not yet tested on hardware)

A LiPo cell without its own protection circuit is damaged by deep discharge. The firmware measures the battery voltage (VBAT ÷ 2) with `battery_pin`:

- Below `low_battery_warning` (default 3.5 V): "Low Battery" in HA turns on and the log prints "Low battery: X V".
- Three consecutive readings (5 seconds apart) below `low_battery_cutoff` (default 3.3 V): LTC and LED stop, all output pins go high impedance, and the node enters deep sleep with no wake-up source. It wakes only after charging and a reset or reconnecting power.
- It does not apply when USB from a computer is connected (the "charging" detect pin is high) and the reading is below 0.5 V (no battery connected).
- Setting both values to `0` turns it off. The reading is meaningless if the divider resistors are not connected, so do not enable the cutoff on such a board.
- Deep sleep itself still draws a little current, so unplug the battery or use the switch if it will sit for a long time.

## Two versions

| | Bare XIAO | Carrier board `hw-carrier-v0.5` (current; v0.4 is the same without the audio footprints) |
|---|---|---|
| Board profile | [`boards/xiao-esp32c3-bare.json`](../../boards/xiao-esp32c3-bare.json) | [`boards/xiao-esp32c3-carrier-v0.5.json`](../../boards/xiao-esp32c3-carrier-v0.5.json) (v0.4: [`…-v0.4.json`](../../boards/xiao-esp32c3-carrier-v0.4.json), same pins) |
| LTC output | GPIO5 straight into a **line** input | mic / line taps, DC-blocked (below) |
| Mic passthrough, battery reading, lock LED, USB detect | no | yes |
| Audio reference track (GPIO7) | wire it yourself | footprints on v0.5, not fitted (fit 6 parts to use it) |
| Use | development, functional tests, recorder line inputs | cameras and recorders in the field |
| Wiring diagram | [wiring-xiao-esp32c3-bare.png](../img/wiring-xiao-esp32c3-bare.png) | [wiring-xiao-esp32c3-carrier-v0.5.png](../img/wiring-xiao-esp32c3-carrier-v0.5.png) (v0.4: [png](../img/wiring-xiao-esp32c3-carrier-v0.4.png)) |
| Details | below | below and [hardware/README.md](../../hardware/README.md) |

Each hardware version has its own board profile and its own complete wiring diagram (`docs/img/wiring-<profile>.png`); a new version adds both, old ones stay.

## Wiring: bare XIAO (no carrier board)

![Bare XIAO wiring (profile xiao-esp32c3-bare)](../img/wiring-xiao-esp32c3-bare.png)

| XIAO | GPIO | Connect to |
|---|---|---|
| D3 | GPIO5 | LTC: Tip of a 3.5 mm plug into a recorder / PC **line** input |
| GND | — | Sleeve |
| D4 | GPIO6 | nothing (the line tap exists only on the carrier board) |
| D5 | GPIO7 | audio reference track output (optional, see the audio test); nothing for LTC |
| D7 | GPIO20 | optional lock LED: 330 Ω in series with an LED to GND (the XIAO ESP32C3 has no user LED, only the charger's LED). ESPHome: `led_pin: GPIO20` is the default; native firmware with the bare profile: set `led_pin` to 20 |
| U.FL | — | antenna, **required** |
| USB-C | — | power and serial log |

- **Line inputs only.** The output is a 3.3 V p-p square wave. Never connect it to a camera mic input or anything with plug-in power: the 2–5 V bias would be driven into the GPIO. For a camera, use the carrier board (or the output stage below).
- There is no battery divider, so add `low_battery_cutoff: 0` and `low_battery_warning: 0` under `ltc_gen:`; otherwise the floating reading can shut the node down when it is not on USB.
- Listening to GPIO7 during the audio test: see the test steps in [audio-reference.md](../dev/audio-reference.md#step-2-firmware-2026-12-07-compiled-not-on-hardware).
- Two nodes into one stereo recorder (comparison tests): the second node's GPIO5 to Ring (R), both GNDs to Sleeve, both boards on the same computer / USB hub. See [verify.md](../dev/verify.md).

## Wiring: carrier board

![Carrier board hw-carrier-v0.5 wiring (profile xiao-esp32c3-carrier-v0.5)](../img/wiring-xiao-esp32c3-carrier-v0.5.png)

The complete board as built by [`hardware/pcb/ltc_node_pcb.py`](../../hardware/pcb/ltc_node_pcb.py): output stage, mic passthrough, battery switch, battery divider, LED and USB detection. GPIO7 (audio reference output) goes to the audio reference track network (R10–R12, C3–C5), whose footprints are on v0.5 but **not fitted**: unfitted, R12 is open and the Ring line is the plain mic passthrough, as on v0.4 (which has no GPIO7 connection at all; [its diagram](../img/wiring-xiao-esp32c3-carrier-v0.4.png)). The output stage and passthrough are explained in detail below; layout, parts and ordering are in [hardware/README.md](../../hardware/README.md).

## LTC output wiring

The GPIO outputs a 0 / 3.3 V square wave. A camera needs mic level and a recorder needs line level, so it has to be attenuated, and it must be **DC-blocked** (camera mic jacks often carry 2–5 V plug-in power).

### mic / line switched in software (recommended wiring)

![LTC output stage: two resistor taps](../img/ltc-output.png)

| Part | Value | Purpose |
|---|---|---|
| R1 | 220 kΩ | mic tap (GPIO5 / D3) |
| R2 | 4.7 kΩ | line tap (GPIO6 / D4) |
| R3 | 1 kΩ | pull-down, sets the output impedance (about 1 kΩ) |
| C2 | 22 nF | softens the edges: time constant about 22 µs (R3 1 kΩ × 22 nF), 10–90 % rise time about 48 µs, slower than the 25 ± 5 µs SMPTE recommends (it usually still decodes). To fall inside the recommended range, change it to 10 nF (about 22 µs on the mic tap, about 18 µs on the line tap); decide after the unified measurement |
| C1 | 1 µF | DC blocking, blocks the camera's plug-in power |

- The software drives only one pin with LTC at a time and sets the other to high impedance (input mode). The floating resistor carries no current and does not affect the output.
  - **mic**: about 15 mV p-p, for a camera's mic input.
  - **line**: about 0.6 V p-p (about -10 dBV), for a recorder or a camera's line input.
- How to switch: use the "Output Level" drop-down in HA or the web page; to fix a level, set the initial value with `output_level:` in `ltc-node.yaml`. Each unit stores it in its own flash and it is **not synced** (a camera and a recorder need different levels).
- LTC is interrupted for about 0.1 second when switching, so switch during setup and not while recording.
- On the camera, set the recording level of that channel to a peak of about -20 dBFS and **turn off AGC / auto level**. LTC uses only one channel; the other channel can be left for the on-camera mic.
- If you need only one level, connect only that resistor and do not set `line_pin` in the YAML (only R1 = fixed mic).
- The diagram is generated by [`tools/draw_schematics.py`](../../tools/draw_schematics.py) (schemdraw); to change the circuit, change the script and redraw.

### Microphone passthrough (3.5 mm TRS in → replace L → out)

Like the Tentacle Sync E: an external microphone plugs into the node's input jack, the right channel (Ring) and ground (Sleeve) **pass straight through on copper wire**, and the left channel (Tip) is replaced with LTC.

![Microphone passthrough wiring](../img/mic-passthrough.png)

Key points:

- The camera's plug-in power still reaches the microphone through the Ring; the 1 µF DC-blocking capacitor on the Tip blocks it.
- There are **no active components at all** in the microphone path, so the microphone still records if the ESP32 fails or loses power.
- **In low-power mode the node only receives and never transmits**: passive scan, passive beacon reception, and ESP-NOW settings are also received passively. So there is no phone-style "tick-tick-tick" transmit interference. ⚠️ The hybrid version connects to Wi-Fi and transmits **while online** (the 30 minutes after boot, or while USB is plugged in; if it cannot connect to Wi-Fi for 2 minutes it enters low-power mode by itself). Before recording, confirm it has entered low-power mode (the device becomes offline / unavailable in HA, or the serial log shows `Entering low-power mode`), or set `power_mode: low_power` in `ltc-node.yaml` (does not go online after boot; it goes online once to learn the name only if it does not yet know the AP name). ⚠️ With `power_mode: always_online` it is also always online and always transmitting. Other possible noise sources:
  1. **Receive current of the sync window** (a jump from 15 to 85 mA): the battery floats and is grounded at only one point, so the current does not flow through the Sleeve (assumption: the v0.4 PCB uses a ground pour for all GND, not a single point, so this is unverified; see #25) and the effect should be small in theory. If you can hear it in a hardware test, change to `resync_interval: 0s` so the radio never turns on again after calibration.
  2. **LTC crosstalk into the R channel**: keep the LTC level low (about -30 to -20 dBFS on the camera is enough to decode), and use C2 (22 nF) to slow the edges and reduce high-frequency harmonics.
  3. **CPU clock noise**: keep the audio cable short, use shielded cable, and if needed put a ferrite bead on the output cable.
- Use a plastic enclosure (the antenna must be exposed); if needed, put copper foil on the inside of the audio section and connect it to the Sleeve.

**How to verify**: connect the microphone but make no sound, temporarily set `resync_interval` to 1–2 minutes, record for 15 minutes, and use the times in the serial log to find the sync windows in the recording. Compare the R channel noise floor in three parts: (a) node off, (b) free-run, (c) during a sync window. If neither (b) nor (c) is higher than the microphone's own noise floor, it is ready for real use.

### Noise and grounding

- Let the node **run on its own battery** whenever possible. Powering it from the camera's USB / D-tap while also connecting audio easily creates a ground loop and records hum or digital noise.
- If you must share power, put a 1:1 audio isolation transformer in the audio path.
- Do not let the camera body or a metal cage block the antenna; the XIAO's U.FL antenna can be stuck on the outside of the cage.

## Pins (example YAML, same as the [carrier PCB](../../hardware/README.md))

| XIAO pin | GPIO | Use |
|---|---|---|
| D3 | GPIO5 | LTC output (mic tap, 220 kΩ) |
| D4 | GPIO6 | LTC output (line tap, 4.7 kΩ) |
| D7 | GPIO20 | lock LED (LED to GND through 330 Ω; YAML `led_pin`, driven directly by the component) |
| D1 | GPIO3 | battery voltage (VBAT ÷ 2, ADC; YAML `battery_pin`, `battery_voltage`; do not add a separate `adc` sensor) |
| D10 | GPIO10 | USB power detect (5V ÷ 2) |

Do not use strapping pins (GPIO2, 8, 9 on the C3) as the LTC output.
