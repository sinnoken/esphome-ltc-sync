# Pre-launch hardware testing

This page is the measurement method: component-free wiring for development, comparing two units with `ltc_compare.py`, oscilloscope and serial log. The functional test items, steps and measured records are collected in [functional-tests.md](functional-tests.md).

## What you need

- Two boards flashed with the node firmware (the same firmware is fine; the name gets a MAC suffix automatically)
- A recorder that can record stereo, or a computer's line-in (48 kHz or higher); a handheld recorder can act as a USB sound card (two-channel input) on a Mac, recorded with `ffmpeg -f avfoundation`. Turn off plug-in power on the recorder input, and set it to line if you can choose
- Two attenuation cables (line-level version, see [hardware.md](../manual/hardware.md)); not needed for development-stage functional tests only, see the component-free wiring below

## Component-free wiring for development (functional tests only)

During development and functional tests you can connect no resistors or capacitors at all, with the GPIO going straight into the recorder's or computer's **line-in**:

![Development: GPIO straight into line-in](../img/dev-test.png)

- **Noise, signal-to-noise ratio and level are not considered**; only function is checked: whether LTC decodes, whether the two units are in sync, mode switching, settings sync, OTA. Physical measurements such as noise floor, crosstalk and level are done together once the circuit is stable, using the real output stage.
- Connect to a **line input** only (3.3 V p-p square wave; clipping does not affect LTC decoding).
- **Never connect to a camera's mic input or any input with plug-in power**: the 2–5 V bias would be pushed into the GPIO.
- Power both boards from the same computer or the same USB hub so that the grounds are shared. ⚠️ A hybrid unit plugged into a computer's USB stays online all the time (`usb_keeps_online`); to test low-power mode, see the power notes in items 3–5 of [functional-tests.md](functional-tests.md).
- Without the battery divider (220 kΩ / 220 kΩ), the Battery Voltage reading floats and is meaningless; **add `low_battery_cutoff: 0` and `low_battery_warning: 0` to `ltc_gen:`**, otherwise the unit may be wrongly judged as out of battery and shut down when not powered by USB.
- The lock LED blinks by default (a flash every 2 seconds) and is not steady; set `led_mode: steady` for steady.
- To test only one unit, connecting just the Tip is enough. For functional tests of audio reference track mode, use a PDM / SDM pin instead of GPIO5.

## Two-unit comparison steps

1. Connect node A to the recorder's left channel and node B to the right channel. Record both channels with **the same** recorder, so the recorder's own clock error cancels out.
2. Turn on the phone hotspot, boot both nodes, and confirm both LEDs are on (locked).
3. Start recording and keep recording for the length of time you want to verify:
   - To verify **periodic sync**: record 1–2 hours and look at the maximum error over the whole run.
   - To verify **calibrate once**: set `resync_interval: 0s`, **turn off the hotspot** after the 15th minute, and record a whole working day. Ideally take it to the real shooting environment (the temperature will change).
4. Analysis:

   ```bash
   pip install numpy matplotlib
   python3 tools/ltc_compare.py recording.wav --plot offset.png --csv offset.csv
   ```

   Example output:

   ```
   recording.wav: 480.0 min at 48000 Hz
     channel A: 719998 frames decoded, channel B: 719999 frames decoded
     matched frames: 719998  (100.0 % of A)
     (positive offset = B starts its frames later than A)
     offset B-A: median 12.4 us, min -310.2 us, max 402.0 us
     peak-to-peak 712.2 us, std 140.3 us
     trend +0.0004 us/s = +0.03 ms/day (B vs A: -0.0004 ppm fast)
     (1 frame = 40000 us)
   ```

5. Judging:
   - `matched frames` close to 100 %: the frame numbers of the two units agree.
   - The range of `offset` is the sync error between the two units. Both units follow the same reference, so the "error of a single unit relative to the reference" is roughly half to 0.7 times this value.
   - A `median` that is not 0 and stays fixed is a constant delay, which can be fixed with `output_offset_us` (for example set `-12` on B).
   - `trend` converted to ms/day is the actual drift rate when calibrating only once.

## Single-unit check (oscilloscope)

Set `pps_pin` and it outputs a high level one frame wide at the start of frame 0 of every second. Connect two units to two oscilloscope channels and trigger on CH1 to see the time difference between the two units directly.

## Serial log

Diagnostics are on the USB serial port: `esphome logs <yaml file>` (a hybrid unit plugged into a computer's USB stays online, so HA / the web page can see it too). A node with `power_mode: low_power` normally has no Wi-Fi and can only be seen on the serial port (plugging into a computer's USB keeps it online).
`timecode`, `ppm`, `sync_error` (the prediction error measured at each sync) and `temperature` are sent to HA and the web interface; since ESPHome 2026.10 they are not printed in the serial DEBUG log, so to see them on the serial port, add `logger.log` as in [functional-tests.md "Reading logs"](functional-tests.md#reading-logs). A `sync_error` that stays within ±200 µs means everything is normal.

If you do not want to edit the YAML to add `logger.log`, set `log_stats: 30s` in `ltc_gen:` (default `0s` = off) and it prints one line every 30 seconds on the serial port with the state, timecode, ppm, sync error, phase error, temperature and temperature model.

`sync_state` (Sync State in HA) shows:

| String | Meaning |
|---|---|
| `waiting for hotspot` / `waiting for wifi` / `waiting for master` (when the time source is `espnow`, waiting for the base) / `waiting for hotspot or base` (time source `auto`) | not synced yet |
| `syncing` | a sync window is in progress |
| `free-run (N min since sync)` | in low power, free-running, N minutes since the last sync. When the time source is `auto` and it is currently following the base, ", base" is appended |
| `online, low power in N min` | hybrid unit online, enters low power in N minutes |
| `online (always)` | `power_mode: always_online`, online and already synced (does not enter low power) |
| `online, waiting for sync` | hybrid unit online, not synced yet. It stays out of low power only when "the hotspot name is unknown and it has never synced successfully"; if the name is known or it has synced once, it enters low power as usual |
| `online (beacon sync)` | a node that stays connected to an AP (`source: wifi`) is working normally |
| `wifi lost, free-run` | a node that stays connected to an AP lost the AP and is free-running |
| `base, own clock` | base (`role: base`) acting as its own clock (never saw a hotspot, or has no hotspot name) |
| `base, hotspot timeline` | base whose clock is disciplined to the hotspot timeline, broadcasting with the hotspot time |
| `base, hotspot lost, free-run` | base, hotspot gone, free-running along the hotspot timeline (no timecode jump) |

The HA entity "Low Battery" (`low_battery:`, binary sensor): on when the battery is below `low_battery_warning` (default 3.5 V); requires `battery_pin`. Related logs (not yet tested on hardware):

| log | Meaning |
|---|---|
| `Low battery: X V` | below the warning voltage, Low Battery turns on (it clears only after the voltage returns to the warning voltage plus 0.1 V or more) |
| `Battery X V below Y V: LTC off, deep sleep (charge, then power cycle)` | three consecutive readings (5 seconds apart) below the cutoff voltage; LTC and LED turn off and it enters deep sleep; it wakes only after a reset or reconnecting power |
| `No client connected for 300 s` | a hybrid unit had no HA connection within `online_idle_timeout` after going online at boot, so it enters low power |
| `Timecode anchored to time of day (was off by N ms)` | `time_of_day`: the start differed from the time of day by more than 2 frames and has been re-anchored |

`source: auto` and the base fallback are implemented but not yet tested on hardware, so the strings above have not been confirmed on hardware. The base's `log_stats` line is "stats: <the state above>, tc …".
