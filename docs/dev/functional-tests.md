# Functional tests

The single entry point for functional tests: setup, the steps and pass criteria for each item, and the hardware test records are all in this file. Tasks and their state are GitHub issues (milestones `v0.5.0`, `hw-carrier-v0.4`); the per-feature hardware status is in [status.md](status.md). Details go in `docs/dev/test-results/<date>.md` (one file per day; the "Hardware test records" section at the end of this file is only an index).

## Unified hardware test phase (from 2026-12-07)

> Only risky items get a dedicated test (decision 2026-12-21); the other items are not tested separately and stay ⬜, observed in use. The circuits and features are simple: the dedicated hardware tests are the F1 smoke + hotspot/base switching, the F2 recording, F3 audio, R2b, H1 and H2. H3 is backlog.

All tests not yet done on hardware are grouped into one hardware test phase with **two independent tracks**, each tied to a different version:

| Track | What it proves | Version | How it is recorded | Tool |
|---|---|---|---|---|
| **Firmware functional tests** | Software behavior (a bare XIAO ESP32C3 + phone hotspot + Mac is enough; the LTC recording tests need a recorder but no custom circuit) | Firmware version (e.g. v0.4.0, or a commit) | One run per firmware version, recorded against that version | `tools/hwtest.py --track fw` |
| **Circuit and hardware tests** | Circuit, PCB, enclosure | Hardware version (`hw-*` tag + board config file, e.g. `hw-carrier-v0.4` = `boards/xiao-esp32c3-carrier-v0.4.json`) | **Redone for every hardware revision**, recorded against that hardware version | `tools/hwtest.py --track hw` (scriptable parts only) |

The two tracks are not mixed: a new firmware version only reruns the firmware track, and a new hardware version only reruns the hardware track. The top of the `results.md` written by `hwtest.py` states which track and which version it is (`--fw-version` / `--hw-version`).

### How to run

```bash
source tools/env.sh                        # repo-local env (tools/setup_env.sh): ESPHome, pyserial, numpy
python3 tools/hwtest.py --list             # all tests, batches, estimated times
python3 tools/hwtest.py --port A=/dev/cu.usbmodem12201 --port B=/dev/cu.usbmodem12401 \
    --batch F1 --fw-version v0.4.0 --phone "iPhone 15"      # all of batch F1
python3 tools/hwtest.py --port A=... --port B=... --test smoke,9,12 --fw-version v0.4.0
python3 tools/hwtest.py --test 3 --wav 3=rec.wav --fw-version v0.4.0   # recording test, no serial port needed
python3 tools/hwtest.py --compare rec.wav                              # only print the ltc_compare summary
python3 tools/hwtest.py --batch F1 --simulate A=a.log --simulate B=b.log   # dry run from recorded logs, no hardware
```

- **Test firmware** (identical on every board): `local/hwtest.yaml` includes `ltc-node.yaml` as a package and overrides only `log_stats: 10s`, `usb_keeps_online: false`, `low_battery_cutoff: 0`, `low_battery_warning: 0`, the local component and the hotspot credentials from `local/secrets.yaml` (`hotspot_ssid`, `hotspot_password`; `local/` is not in the repo). Audio tests use `local/hwtest-audio.yaml` (the same at `cpu_frequency: 160MHZ`). If `local/` is empty, create them like this:

  ```yaml
  # local/hwtest.yaml
  packages:
    node: !include ../ltc-node.yaml
  substitutions:
    ltc_source: "../components"
  wifi:
    ssid: !secret hotspot_ssid
    password: !secret hotspot_password
  ltc_gen:
    log_stats: 10s
    usb_keeps_online: false
    low_battery_cutoff: 0
    low_battery_warning: 0
  ```

  Flash with `esphome run local/hwtest.yaml`. The script reads Sync State, timecode, locked and sync error from the `stats:` lines; it neither needs nor reads the Wi-Fi credentials, and the board log does not print the password. Item 20 needs a build with `time_of_day: "true"`; F2 (items 1, 3, 4, `sn`) uses `local/hwtest-f2.yaml`: the same with `usb_keeps_online: true`, because item 4 brings B back online by plugging in USB.
- Settings changes (Role, Time Source, Power Mode, Frame Rate, "Enter Low Power", ...) are done by you on the board's web page (`http://<name>.local`) or in HA. The script prints what to do and waits for you to press Enter, then starts watching the log. **"Press Enter after you are done"**: log lines that appear before Enter do not count.
- Opening the serial port resets the ESP32-C3 (USB-Serial-JTAG). The script treats "open port" as one boot and records the boot log too. The `reset` step resets with RTS (best effort; if that fails, the script asks you to press the board's reset button).
- Output goes to `logs/hwtest-YYYYmmdd-HHMMSS/` (already in `.gitignore`): the full log of each board (`log_A.txt`, ...; each line is prefixed with the computer time, same format as `serial_log.py`), `runner.log`, and `results.md` (a table of test / result / evidence log lines / notes, which can be pasted directly into `docs/dev/test-results/<date>.md`). The computer time only shows "what happened"; it cannot measure the time difference between two boards.
- How each step is judged: `expect` (the log line must appear within the timeout), `expect_not` (must not appear within a period), `ask` (visual check, y / n / s to skip), timecode continuity check (the timecode in the `stats:` line advances with the computer time and does not jump), `ltc_compare` (recording: decode ratio, matched, peak-to-peak). Timeouts count from the **latest Enter / reset** (or "continue from the previous line"). A failure in an item marked "record" is only written to the notes and is not counted as a failure.
- **Fill-in**: after a run, paste the table from `results.md` into `docs/dev/test-results/<date>.md` (one file per day, and add an index line in "Hardware test records" at the end of this file; mark the date, firmware / hardware version, board, and phone). Then update the "Test result" of the item below and the status table below, comment the result on the batch's GitHub issue and update [status.md](status.md). Simulated (`--simulate`) results must not be marked ✅. `tools/hwtest_samples/` holds hand-made fake logs, used only to verify the script itself.

### Firmware functional tests (by firmware version)

Version under test: **v0.4.0** (the refactored parts only get a boot smoke check; new features need hardware tests). Batch F1 is now only smoke + items 14, 16, 15; the rows marked "not tested separately" stay runnable with `--test` but are not in any batch. For each new firmware version, copy the table below with a new version column.

| ID | Item | Batch | Script | Firmware version | Status |
|---|---|---|---|---|---|
| smoke | v0.4.0 boot smoke check (includes item 2 regression) | F1 | Fully automatic + 2 visual checks | v0.4.0 | ⬜ |
| 19 / 19b | No client for 5 minutes goes to low power; always_online does not go to low power | - (not tested separately, observed in use) | Automatic (5–6 minutes of waiting) | v0.4.0 | ⬜ |
| 10 | log_stats status line | - (not tested separately, observed in use) | Automatic | v0.4.0 | ⬜ |
| 5 | Settings sync (regression) | - (not tested separately, observed in use) | Automatic (up to 17 minutes) | v0.4.0 | ⬜ |
| R1 | ESP-NOW sync (regression) | - (not tested separately, observed in use) | Automatic | v0.4.0 | ⬜ |
| 12 | Role / Time Source switching | - (not tested separately, observed in use) | Automatic | v0.4.0 | ⬜ |
| 11 | Sync window ends early | - (not tested separately, observed in use) | Semi-automatic (the window length is not visible, see below) | v0.4.0 | ⬜ |
| 9 | Power Mode: always_online / hybrid | - (not tested separately, observed in use) | Automatic | v0.4.0 | ⬜ |
| 13 | Low power after 2 minutes without Wi-Fi | - (not tested separately, observed in use) | Automatic | v0.4.0 | ⬜ |
| 14 | Receiver auto | F1 | Automatic | v0.4.0 | ⬜ |
| 16 | Base: keep the timeline after the hotspot disappears | F1 | Automatic (includes timecode with no jump) | v0.4.0 | ⬜ |
| 15 | Base: act as clock without a hotspot, switch when the hotspot appears | F1 | Automatic | v0.4.0 | ⬜ |
| 20 | Time of day as timecode | - (not tested separately, observed in use) | Automatic (timecode = Mac local time) | v0.4.0 | ⬜ |
| 9b | Power Mode: low_power (do last) | - (not tested separately, observed in use) | Automatic | v0.4.0 | ⬜ |
| 1 | LTC output (fps values seen in the recording) | F2 | ltc_compare | v0.4.0 | ⬜ |
| 3 | Two nodes in sync >= 30 minutes | F2 | ltc_compare + 1 visual check | v0.4.0 | ⬜ |
| 4 | Hybrid switching | F2 | ltc_compare + serial port | v0.4.0 | ⬜ |
| AU1 | Audio reference track: base sends the test signal, receiver starts playing | F3 | Automatic | Firmware of audio step 2 (unreleased) | ⬜ |
| AU2 | Audio: 10-minute statistics (concealment, over D, decode load, LTC unaffected) | F3 | Automatic + 1 visual check | Same | ⬜ |
| AU3 | Audio: recovery after the base reboots (AR-7) | F3 | Automatic | Same | ⬜ |
| AU4 | Audio: click alignment of two receivers (AR-3) | F3 | Logic analyzer + typed-in values | Same | ⬜ |

Rerunning R4 with the new firmware (after the temperature model began excluding temperature-changing intervals, it has not been rerun) is not in `hwtest.py`: it needs a heater and 35 minutes of continuous log. Follow the procedure in [R4](test-results/2026-12-06.md#r4-temperature-compensation). It is best done separately after F1 finishes, and is still recorded against v0.4.0.

> Item 18 (LED blink), item 17 (low battery), and items 7 and 8 belong to the circuit and hardware track and are not in the table above: a bare XIAO has no lock LED and no battery divider.

#### Batch F1: two XIAO boards + phone hotspot + Mac (all scriptable)

Setup: A and B both run the test firmware (see above), connected to the Mac by USB, antennas attached; the phone hotspot is 2.4 GHz and the phone stays on the hotspot screen; two serial ports, A and B. **Scope (decision 2026-12-21)**: the batch is the boot smoke check plus the hotspot / base switching scenario (14, 16, 15) only. **Run in the order below** (`--batch F1` uses this order; the "End state" of each item is the precondition of the next).

| Order | Item | Board / settings | What you do | Script checks (log / Sync State) and timeout | Pass | End state |
|---|---|---|---|---|---|---|
| 1 | **smoke** | A, B: test firmware, hybrid, just reset; do not open the web page / HA | Hotspot on, Enter | boot log (`setup() finished` etc., 20 s); `Initial sync done, free-running` on each within 45 s; `stats: .*locked yes` 150 s; `stats: online, low power in N min`; none of `Guru Meditation`, `esp_now_init failed`, `rmt_new_tx_channel failed`, `Invalid configuration`, `Temperature sensor unavailable`, `took a long time` within 20 s; read back `Loaded temperature model` / `Restored synced settings` (only if the board has stored them; record only); visual: LED, Battery Voltage (skip if not connected) | Both boards lock within about 30 s, no errors | Both online, locked |
| 2 | **14** auto | **Setup step (added when the batch was reduced; R1 / 12 no longer run before it)**: A: Role = base (restarts); B: Role receiver, Time Source hotspot (the default), then Time Source = auto | Hotspot on; set A Role = base and wait for `stats: base, hotspot timeline` (180 s); set B Time Source = auto; turn off the hotspot | `Time source: auto (applied after restart)`; `waiting for hotspot or base` (record); `Time source: following the hotspot`; after the hotspot is off `Time source: following the base (ESP-NOW)` (900 s); `free-run (N min since sync, base)` | Switches once in each direction | **Hotspot off** |
| 3 | **16** Keep timeline after hotspot disappears | Continue 14 (hotspot off) | Wait 10 minutes; then turn on the hotspot | A `stats: base, hotspot lost, free-run` (180 s); A's `stats:` timecode over 10 minutes advances with the computer time with no jump > 0.3 s; after the hotspot is on A `Base: hotspot found, reconnecting` or `Base: following the hotspot timeline`; B `Time source: following the hotspot` (step 4 of 14) | A has no timecode jump | Hotspot on |
| 4 | **15** No hotspot, act as clock | A base, B auto | Turn off the hotspot; the script resets A; turn on the hotspot again | A `stats: base, own clock`; `Base: no Wi-Fi for 30 s, broadcasting on channel N` (120 s); B follows the base (record); after the hotspot is on A `Base: hotspot found, reconnecting` (180 s) → `Base: following the hotspot timeline (receivers jump once)` → `stats: base, hotspot timeline` | One switch each way, the whole group jumps once | Hotspot on |

- **Setup note**: 14, 16, 15 used to run after R1 / 12, which left A = base and B = hotspot. From a fresh smoke run both boards are default receivers (hotspot source), so 14 starts with a prepare step (`hwtest.py`: set A Role = base, wait for `stats: base, hotspot timeline`; confirm B is Role receiver / Time Source hotspot before switching it to auto). The web page / HA is only reachable while a board is online (hybrid goes to low power after the idle timeout), so do the setup within 5 minutes of smoke, or reset the boards first. The hotspot must stay on until 14 asks to turn it off.

**Not tested separately (2026-12-21): observed in use.** The items below keep their procedures and stay runnable with `--test` (e.g. `--test 19,10`); they are not part of batch F1. Their original order and end states, for reference when running several together:

| Order | Item | Board / settings | What you do | Script checks (log / Sync State) and timeout | Pass | End state |
|---|---|---|---|---|---|---|
| - | **19** No client | Continue smoke on the same boot, **do not connect any HA / web page** | Do nothing, wait | `No client connected for 300 s` (330 s) → `Entering low-power mode` (20 s) → `stats: free-run`; then reset B, connect the web page / HA within 5 minutes and change one setting: no `No client connected for` within 6 minutes | Low power after 5 minutes with no client; not early when someone is using it | Both in low power / B online |
| - | **19b** always_online stays online | B: after reset, set Power Mode to always_online, close the web page | Do it, close the web page | `Power mode: always_online`; no `No client connected for` or `Entering low-power mode` within 6 minutes; press "Enter Low Power" → `Power mode: hybrid` → `Entering low-power mode` | Still online after 5 minutes; the button can exit | B in low power |
| - | **10** log_stats | A, B online | (Reset both so they come online, then do it) | Whole-line format regex (`stats: <state> \| tc … \| locked … \| ppm … \| sync err … us \| phase rms … us \| … C \| model …`) within 60 s; 4 lines with intervals of 8–12 s; visual: values match the web page / HA | Format and interval correct | Unchanged |
| - | **5** Settings sync | A, B online, same sync group, `settings_sync` on | A changes Frame Rate to 30; B presses Enter Low Power; A changes to 24; (wait); the script resets B; A changes back to 25 | A `Settings changed locally -> rev N, broadcasting` (30 s); B `Adopting settings rev N from XXXXXXXX (fps 30)` (90 s, while online); in low power `(fps 24)` (up to 1020 s, the next calibration window); after reset `Restored synced settings rev N (fps 24)` | B applies the settings both online and in low power, kept after reboot | fps 25 |
| - | **R1** ESP-NOW sync | A: Role = base; B: Time Source = espnow | Two menu operations (the board restarts automatically) | A `Role: base (applied after restart)`, `stats: base, (hotspot timeline\|own clock), tc`; B `Time source: espnow (applied after restart)`, `Initial sync done, free-running` (120 s), `locked yes` | B locks to the base | A base, B espnow |
| - | **12** Role / Time Source | Continue R1 | B Enter Low Power; then select wifi → hotspot; A changes Frame Rate to 24 and back | `Entering low-power mode` → `stats: free-run.*locked yes` (espnow low power locked); `Time source: wifi (applied after restart)` → `stats: online \(beacon sync\)`; `Time source: hotspot …` → `Initial sync done`; base changes a setting (record): A `Settings changed locally`, B `Adopting settings rev`, A after reset `Restored synced settings rev N (fps 24)` | All three sources lock and are kept after reboot; point 4 is record only | A base, B hotspot |
| - | **11** Window ends early | B already locked | B Enter Low Power, wait 7 minutes | `Entering low-power mode`; `stats: free-run .*sync err X us`, \|X\| <= 1000 (sync error did not get worse); visual: `syncing` in Sync State lasts about 1.5–2 s instead of 3 s | Window ends early, error not worse | B in low power |
| - | **9** always_online / hybrid | A, B online; first set "Online Time After Power-on" to 5 | A selects always_online; press Enter Low Power | `Power mode: always_online`; `stats: online \(always\)`; no `Entering low-power mode` for 7 minutes; still `online (always)` after reset; button → `Power mode: hybrid` → `Entering low-power mode`; after reset `online, low power in N min` | All three states correct, kept after reboot | A hybrid online |
| - | **13** Offline for 2 minutes | B online and locked (hotspot or espnow) | Turn off the hotspot; wait; turn on the hotspot; do another round with always_online | `No Wi-Fi connection for 120 s` (200 s) → `Entering low-power mode` → no `Going online`; after the hotspot returns `stats: free-run \([01] min since sync\)` (record); with always_online, 4 minutes offline does not enter low power | Low power after a full 2 minutes; always_online does not | B hybrid |
| - | **20** Time of day as timecode | A, B switched to the `time_of_day: "true"` firmware, `timezone` same as the Mac | Turn off the hotspot for 10 seconds, then on | A `Timecode anchored to time of day (was off by N ms)` (480 s); the timecode in A's and B's `stats:` differs from Mac local time by <= 1.5 s; sync again after the hotspot is back on (record) | timecode = local time, whole group aligned | Must reflash the normal firmware |
| - | **9b** low_power | B (normal firmware) | Select Power Mode = low_power | `Power mode: low_power`; `Entering low-power mode` (200 s); no `Going online` for 120 s after reset; `stats: free-run\|syncing\|waiting for hotspot` | No longer goes online by itself, kept after reboot | ⚠️ B cannot return to hybrid |

- **Order note**: low battery (17) belongs to the hardware track and is not here. 9b always goes last: after selecting low_power, B never comes online by itself and there is no web page / HA to use. To return to hybrid, reflash with `esptool erase-flash` (this also clears the learned hotspot name and the temperature model), or plug USB into a board with `usb_keeps_online: true` firmware.
- Manual part of item 11: the first window after boot (needs erase flash and reflash) and `online_idle_timeout: 0s` need a YAML change and reflash, and are not in the script. The script cannot see the window length today; it can only confirm indirectly using Sync State and sync err from the `stats:` line (see #20).
- Item 15 with a base that has no hotspot name (`examples/ltc-master.yaml`), and the midnight crossing and two-node recording alignment of item 20, are not in the script. Do them manually following each item's text.

#### Batch F2: one stereo recording (items 1, 3, 4, listen for 8)

Decision 2026-12-21: one recording of at least 30 minutes covers items 1, 3 and 4, and the LTC S/N (`sn`). Record the two nodes on the left and right channels; during the recording switch B online → low power → plug USB back to online (item 4). Item 1 is checked from the same recording (the fps in use decodes correctly); other fps values are not tested separately. If a carrier board is available, listen for item 8 (mic pass-through noise) in the same recording instead of a separate batch.

| Item | Settings | What you do | Script checks | Pass |
|---|---|---|---|---|
| **1** LTC output | One node, the same LTC pin connected to both left and right channels of the recorder (component-free wiring, line-in only); Frame Rate 24 / 25 / 29.97df / 30, 1 minute each | Save 4 WAV files | `--wav 1-24=… 1-25=… 1-29.97=… 1-30=…`: `ltc_compare` decode ratio >= 99 %, 1-frame length matches the fps | All 4 fps values decode, fps correct |
| **3** Two nodes in sync | Two nodes on the left and right channels, same recorder; **power bank / battery powered** (not on the computer's USB); test firmware, the default `usb_keeps_online: true` is fine | Record >= 30 minutes | `--wav 3=…`: decode >= 99 %, matched >= 99 %, peak-to-peak <= 15 ms (above 1 ms is recorded as a warning); visual: check for a spike at the "Saved temperature model" times | See [item 3](#3-two-nodes-in-sync) |
| **sn** LTC S/N | Same recording as 3: recorder set to line, gain so LTC peaks at about -6 dBFS (no clipping); **record 30 s with both nodes unpowered first** (noise floor) | Measure RMS (dBFS) of the first 30 s and of any 30 s of LTC in an audio editor | `--test sn`: type in LTC RMS, floor RMS, S/N | S/N recorded (no threshold yet; LTC must not clip); optional: no extra noise on the LTC channel at sync windows |
| **4** Hybrid switching | Can be recorded together with 3; B online → Enter Low Power → finally plug in the USB data cable | Same; the script attaches once B's serial port appears | `--wav 4=…`: decode >= 99.9 % (no interruption, no timecode jump); B `Going online (Wi-Fi, API, OTA)` (60 s, record; opening the serial port itself resets the board, so what you see may be the boot log); visual: HA shows offline during low power | See [item 4](#4-hybrid-switching) |
| **8** Mic pass-through noise (listen, optional) | Same recording, carrier board with a microphone connected and silent | Listen to the recorded mic track while the node is off / free-running / syncing; for a measured comparison use `--test 8` | Visual / listening; `--test 8` for numbers | See [item 8](#8-mic-pass-through-noise) |

#### Batch F3: audio reference track step 2 (bare XIAO, no analog circuit needed)

Setup: test firmware (same as F1, `log_stats: 10s`, `usb_keeps_online: false`); for audio, `cpu_frequency: 160MHZ` is recommended; phone hotspot on. A = base (Role `base`, Audio `on`), B (plus C for AU4) = receiver (Time Source `espnow`, Audio `on`; `audio_pin` defaults to GPIO7). For the design and log format see [audio-reference.md "Step 2"](audio-reference.md#step-2-firmware-2026-12-07-compiled-not-on-hardware).

| Order | Item | What you do | Script checks (timeout) | Pass |
|---|---|---|---|---|
| 1 | **AU1** Stream start | Set the role and Audio in the menu, Enter (the program resets A and B) | A `Audio: sending the test signal` (30 s), `audio tx: sent N` format and N > 0 (120 s); B `Audio: receiving`, `Audio: stream XXXXXXXX`, `audio rx:` whole-line format, `audio rx: playing` (150 s); no audio errors within 30 s (`Audio could not start`, codec open failure, `i2s_… failed`, non-zero `underrun` / `queue drop`); `click ±N smp` (record, codec delay) | B plays, no errors |
| 2 | **AU2** 10-minute statistics | Wait 10 minutes | No audio errors within 10 minutes; `concealed` <= 1 %; `primary>D` (record, expected 0); `margin min` (record); `decode` average <= 1067 us/frame (AR-8, 40 % CPU); minimum free heap (record, AR-8 >= 30 KB); A `encode` <= 1333 us/frame (AR-9); B `stats:` still `locked yes`, phase rms (record, compare with audio off, AR-10); optional: listen to the 1 kHz tone and the per-second click on GPIO7 through an RC filter | Packet loss and load within thresholds, LTC unchanged |
| 3 | **AU3** Base reboot | Enter (the program resets A) | A sends again; B `Audio: stream` (new session, 90 s) → `audio rx: playing` (60 s); B `locked yes` (record) | Recovers automatically |
| 4a | **AU5** Audio output S/N (optional) | B GPIO7 (D5) through 1 kΩ + 100 nF (capacitor to GND) into one line-in channel; record 30 s playing, then turn Audio off on A and record 30 s of B's silence | Type in the RMS of both parts and the S/N | Recorded; no audible hiss, pops or dropouts |
| 4 | **AU4** Click alignment of two nodes | B and C use firmware with `audio_click_pin` added (e.g. GPIO4 = D2); connect both pins + GND to a logic analyzer; `--port C=…` | C, B `audio rx: playing`; type in the click rising-edge difference (us); judge visually <= 1 ms | AR-3 (expected well under 1 ms) |

- Channel: when B follows the base, it listens on the hotspot channel while online (hybrid), and listens on the same channel with its own radio while in low power. With audio on, the radio is not turned off, and there is one sync window every 10 seconds.
- AR-1 (D itself): add `pps_pin` on the same board; the click pin should be 60 ms later than PPS (+ "LTC start mod 1 second", default 0). It is not in the script; measure it when a logic analyzer is at hand.
- Whether 80 MHz is fast enough (open item in #7: "whether it runs at 80 MHz"): after AU2 passes at 160 MHz, run AU1–AU2 again with firmware at the default 80 MHz and record `decode` and `underrun`.

### Circuit and hardware tests (by hardware version)

Redo these for every hardware revision. The record unit is the **hardware version** (`hw-*` tag) + board config file. `hwtest.py --track hw` only covers the scriptable parts; the rest are checklists with check boxes. Decision 2026-12-21: only H1 (`bat` + item 17) and H2 (item 7) get a dedicated test; item 8 is listened for in the F2 recording; H3 (and the `usb` and `18` checklists, now in H3) is backlog / optional, with its catalogue entries kept. Hardware under test: **hw-carrier-v0.4** (`boards/xiao-esp32c3-carrier-v0.4.json`, not yet prototyped).

| ID | Item | Batch | Script | Hardware version | Status |
|---|---|---|---|---|---|
| 7 | Output level (mic about 15 mV p-p, line about 0.6 V p-p) | H2 | Record inputs + decode the recording | hw-carrier-v0.4 | ⬜ |
| 8 | Mic pass-through noise (LT-11: difference <= 1 dB); listened for in the F2 recording | F2 | Record inputs and comparison | hw-carrier-v0.4 | ⬜ |
| 17 | Low battery protection thresholds (3.5 V warning, 3.3 V cutoff) | H1 | Read the log + compare with a multimeter (needs the UART log) | hw-carrier-v0.4 | ⬜ |
| bat | Battery voltage reading accuracy | H1 | Type in the multimeter and HA readings, compare <= 50 mV | hw-carrier-v0.4 | ⬜ |
| usb | USB / charging detect pin (GPIO10) | H3 (backlog) | Visual checklist | hw-carrier-v0.4 | ⬜ |
| 18 | LED blink pattern and brightness (moved from the firmware track) | H3 (backlog) | Visual checklist | hw-carrier-v0.4 | ⬜ |
| cur | Power consumption (phase 2 measurement; LED current difference, LT-12) | H3 (backlog) | Record inputs | hw-carrier-v0.4 | ⬜ |
| encl | Enclosure / connector positions (plug, USB-C, switch, LED light pipe, Z_SPLIT) | H3 (backlog) | Visual checklist | hw-carrier-v0.4 | ⬜ |
| pcb | Carrier PCB prototype check ([hardware/README.md](../../hardware/README.md) (#16)) | H3 (backlog) | Visual checklist | hw-carrier-v0.4 | ⬜ |

- **Batch H1 (carrier board + adjustable power supply; `bat` + item 17 only)**: the USB detect pin and item 18 LED are no longer in the batch (moved to H3 backlog; `--test usb`, `--test 18` still work). power is connected to BAT. For `bat`, set 4.0 / 3.7 / 3.4 V; at each voltage type in the multimeter value and HA's Battery Voltage; a difference <= 50 mV passes. For `17`: the script slowly lowers the voltage from 4.0 V and waits for `Low battery: X V` (600 s) and `Battery X V below Y V: LTC off, deep sleep (charge, then power cycle)` (180 s). X must be within 0.1 V of the multimeter; after shutdown there must be no output for 60 s, and a rise in voltage must not turn the board on by itself. ⚠️ Low battery protection is inactive while USB is connected, so **you cannot watch the log on the USB serial port**: you need a USB-UART adapter on the board's log pin (the test firmware moves the logger to UART, avoiding the LED / battery pins). Without an adapter, record by hand from the web page / HA, and the script only has the visual questions.
- **Batch H2 (item 7 only)**: item 8 moved to the F2 recording listening check (`--test 8` still runs the measured version). `7`: select Output Level mic and line, measure peak-to-peak on an oscilloscope (type in mV), LTC still decodes (`--wav 7=…`), and the setting is kept after reboot. `8`: record 60 seconds each with the node off / free-running / syncing, type in the three noise floors (dBFS); free-running and syncing must be within 1 dB of the off state. For the method see [hardware.md verification methods](../manual/hardware.md).
- **Batch H3 (backlog / optional)**: USB detect, LED, current meter, enclosure, PCB. No log; the script is only a checklist and produces `results.md`. The PCB dimension check before ordering stays in [hardware/README.md](../../hardware/README.md).
- Usage: `python3 tools/hwtest.py --track hw --hw-version hw-carrier-v0.4 [--port A=…]` (also `--batch H1`, `--test 17`).

### Not covered by the script

- Rerun R4 with the new firmware (heater, 35 minutes of continuous log).
- Item 15 with a base without a hotspot name, item 20 midnight crossing and recording alignment, and the first window after boot in item 11.
- Item 6 OTA is skipped (see that item).

## Principles

- **A functional test proves that a function works; it does not measure error.** Each item only checks "did it act, and is the log right". Values such as accuracy, drift, the effect of temperature compensation, and power consumption go to the measurement baseline (#19).
- Exception: the **bandwidth baseline (R2, R2b)** is measured now, because the later audio reference track and any radio setting change must be compared against it. Also record the chip temperature while measuring, for reference only.
- **Hardware status is marked ✅ only from measured data or logs**; simulation or a passing build does not count.
- For each item record: date, firmware (commit or version), hardware, phone model, result and log summary.

## Setup

### Hardware

- Two **Seeed XIAO ESP32C3** boards.
- ⚠️ **Always attach the antenna.** The XIAO ESP32C3 has no antenna on the board, only a U.FL socket (next to the USB port). Attach the flexible antenna from the box and press until it clicks. Without the antenna, Wi-Fi range is only a few centimeters: in the first hardware test on 2026-12-06, the hotspot was received at only -80 to -88 dBm and kept dropping, and ESP-NOW received nothing. U.FL connectors do not tolerate repeated plugging, so avoid unplugging after attaching. Lay the antenna flat; do not fold it or press it under the board or metal.
- Wiring: no resistors or capacitors are needed during development, see [verify.md component-free wiring](verify.md#component-free-wiring-for-development-functional-tests-only). For wireless and clock tests only (R1–R4, item 2), connect nothing: USB is enough.

### Build and flash

- The tools are installed in `.tools/` inside the repo (not in the repo's git; delete the folder to remove everything): `tools/setup_env.sh` creates the Python environment (the ESPHome version automatically matches CI). Run `source tools/env.sh` in every new terminal. On the first build, ESPHome downloads ESP-IDF and the toolchain (about 3 GB) to `.tools/idf`.
- Use the same ESPHome version as CI (`ESPHOME_VERSION` in `.github/workflows/ci.yml`). The root YAML uses the local component: `esphome -s ltc_source components run ltc-node.yaml`.
- **Do not put hotspot credentials in the repo.** Keep local test files in `local/` inside the repo (already in `.gitignore`): copy `ltc-node.yaml` to `local/hotspot-test.yaml`, add `ssid` / `password` under `wifi:`, and build with `esphome -s ltc_source ../components run local/hotspot-test.yaml`. The log files of `tools/serial_log.py` (`log_*.txt`) are also not committed.
- When the network blocks github.com (the ESP-IDF framework and tools are both downloaded from GitHub Releases):
  - Use the Espressif mirror for the tools: `export IDF_GITHUB_ASSETS="dl.espressif.com/github_assets"`.
  - Download the framework file `esp-idf-v<version>.tar.xz` (a Release of `esphome-libs/esp-idf`) from elsewhere, start a local HTTP server, and point ESPHome to it: `export ESPHOME_IDF_FRAMEWORK_MIRRORS="http://127.0.0.1:8765/esp-idf-v{VERSION}.tar.xz"`.
  - After one successful install, no further download is needed.
- Flash the factory image: `esptool --chip esp32c3 -p <port> write-flash 0x0 .esphome/build/<name>/build/firmware.factory.bin` (add `--erase-all` when changing the firmware type, to clear old settings).

### Reading logs

- Record several boards at once: `python3 tools/serial_log.py <seconds> <port A> <port B>`, written to `log_A.txt` and `log_B.txt`; each line is prefixed with the computer time.
- ⚠️ **The computer time only shows "what happened"; do not use it to measure the difference between two boards** (USB and OS latency add jitter at the ms level). Measure the time difference between two boards with a recording (`ltc_compare.py`) or a hardware marker.
- Opening the serial port may reboot the C3 once, and the boot log is recorded too.
- Since ESPHome 2026.10, sensor values are **not** printed to the DEBUG log (they only go to HA / the web page). Since v0.3.0, adding `log_stats: 30s` under `ltc_gen:` prints one line every 30 seconds with the state, timecode, ppm, sync error, phase error, temperature, and temperature model. The old way (still usable) is to add this to the sensors in the local test file:

  ```yaml
    ppm:
      name: "Clock Error"
      filters:
        - throttle: 10s
      on_value:
        - logger.log:
            format: "CAL ppm=%.3f"
            args: [x]
            level: INFO
  ```

  Do the same for `sync_error`, `phase_error`, and `temperature`.

## Test items

| ID | Item | Status |
|---|---|---|
| 1 | LTC output | ⬜ |
| 2 | Hotspot sync | ✅ 2026-12-06 (reconfirmed with the antenna attached, LED not connected) |
| 3 | Two nodes in sync | ⬜ |
| 4 | Hybrid switching | ⬜ |
| 5 | Settings sync | ✅ 2026-12-06 |
| 6 | OTA | Skipped (built into ESPHome; confirm during actual use) |
| 7 | Output level | ⬜ (voltage belongs to the unified measurement) |
| 8 | Mic pass-through noise | ⬜ (unified measurement) |
| 9 | Power Mode | ⬜ (not yet tested on hardware) |
| 10 | log_stats status line | ⬜ (not yet tested on hardware) |
| 11 | Sync window ends early | ⬜ (not yet tested on hardware) |
| 12 | Role / Time Source switching | ⬜ (not yet tested on hardware) |
| 13 | Low power after 2 minutes without Wi-Fi | ⬜ (not yet tested on hardware) |
| 14 | Receiver auto: hotspot and base switching | ⬜ (implemented and compiled, not yet tested on hardware) |
| 15 | Base: act as clock without a hotspot, switch when the hotspot appears (whole group jumps once) | ⬜ (implemented and compiled, not yet tested on hardware) |
| 16 | Base: keep the timeline after the hotspot disappears | ⬜ (implemented and compiled, not yet tested on hardware) |
| 17 | Low battery protection | ⬜ (implemented and compiled, not yet tested on hardware) |
| 18 | LED blink | ⬜ (implemented and compiled, not yet tested on hardware) |
| 19 | No client for 5 minutes goes to low power | ⬜ (implemented and compiled, not yet tested on hardware) |
| 20 | Time of day as timecode (hotspot mode) | ⬜ (implemented and compiled, not yet tested on hardware) |
| R1 | ESP-NOW sync | ✅ 2026-12-06 |
| R2 | ESP-NOW bandwidth baseline | ✅ 2026-12-06 (baseline recorded) |
| R2b | PHY rate, signal strength, and saturation sweep (audio packet shape) | ⬜ (tool ready, not yet tested on hardware) |
| R3 | Reference loss and recovery | ✅ 2026-12-06 (ESP-NOW and hotspot versions; a bug was found and fixed in the hotspot version) |
| R4 | Temperature compensation (reading, save, load) | ✅ 2026-12-06 |
| R5 | ESP-NOW timestamps (two-step and hardware receive time) | ✅ 2026-12-06 |
| A1 | Whether the codec runs on the C3 (experiment 1) | ✅ 2026-12-06 (subjective audio quality not tested) |
| A2 | Codec timing details (LTC stress test) | ✅ 2026-12-06 |
| A3 | ESP-NOW audio protection sweep (retransmit / redundancy / artificial packet loss) | ✅ 2026-12-06 |
| A4 | Time-spread redundancy (against consecutive packet loss) | ✅ 2026-12-06 |

> From 2026-12-07, items not yet tested on hardware are run together in the "Unified hardware test phase" above: the firmware track (smoke, 1, 3, 4, 9–16, 19, 20) and the circuit and hardware track (7, 8, 17, 18, battery reading, USB detection, power consumption, enclosure, PCB) are recorded separately. Results are still filled back into the "Test result" under each item and into this table.

### 1. LTC output

- Steps: connect one node to line-in with the component-free wiring and record for 1–2 minutes. Decode with DaVinci Resolve's *Update Timecode from Audio Track*, or with `ltc_compare.py` (the same node on both left and right channels).
- Pass: continuous timecode decodes, and the fps matches the setting (try 24 / 25 / 29.97DF / 30 once each; switch with Frame Rate in HA).

### 2. Hotspot sync

- Steps: turn on the phone hotspot (2.4 GHz; on iPhone, turn on "Maximize Compatibility" and stay on the Personal Hotspot screen), boot the node, and watch the serial port.
- Expected log:
  - Without `wifi:` (not online, `hotspot_ssid` written in the YAML): "Hotspot '…' on channel …" → "Initial sync done, free-running".
  - Hybrid (online, already connected to the hotspot): "Initial sync done, free-running" appears directly (it reuses the Wi-Fi connection's channel and does not print the Hotspot line).
  - In both cases the LED turns on.
- Pass: locked within about 30 seconds after boot (LT-2). After v0.3.0 ended the sync window early, boot to "Initial sync done" measured 26 seconds (19:33:42 → 19:34:08), down from 29.3 seconds.
- Common logs on failure: "Hotspot '…' not found (2.4 GHz? hotspot screen open?)", "No beacons from hotspot '…' yet". In hybrid, when it cannot connect, Wi-Fi reports "No matching network found" or "Probe Request Unsuccessful" (hotspot off, not on 2.4 GHz, or no antenna attached).

### 3. Two nodes in sync

- Steps: see [verify.md "Two-node comparison steps"](verify.md#two-unit-comparison-steps) and `ltc_compare.py`; record for 30 minutes or more.
- Power: to test sync in low power, the node going into low power must not be on the computer's USB (that keeps it online). Use a battery, or a power bank / charger with no data line, with the ground shared through the audio cable's Sleeve. Or temporarily set `usb_keeps_online: false` under `ltc_gen:` in the local test file, so it can enter low power while you watch the log.
- Pass: `matched frames` close to 100 %; the peak-to-peak of the offset is far below 15 ms (under periodic sync it should be within 1 ms).
- Also check: for a recording longer than 30 minutes, compare with the "Saved temperature model" times in the log and see whether the offset has a spike or dropped frames at that moment (an interrupt is delayed while writing flash, see [investigations.md](investigations.md)).

### 4. Hybrid switching

- Steps: boot the hybrid online → press "Enter Low Power" in HA (or wait for `online_timeout`) → plug in the computer's USB. Can be recorded together with item 3.
- Power: the test must start with no computer USB connected (see item 3); plug it in only in the last step, and confirm it returns to online.
- Expected log: "Entering low-power mode (hotspot '…', channel …)" → "Going online (Wi-Fi, API, OTA)".
- Pass: the LTC recording is not interrupted and has no timecode jump across the switch; HA shows the device offline during low power.

### 5. Settings sync

Not tested separately (2026-12-21): observed in use.

- Steps: with both nodes online, change Frame Rate in HA on A; then put B in low power, change it once more on A, and wait for B's next sync.
- Expected log: A "Settings changed locally -> rev N, broadcasting", B "Adopting settings rev N from …".
- Power: B must enter low power, same as item 3.
- Simulating a settings change (no HA needed): both nodes use the local test config (ltc-node.yaml plus hotspot credentials and a logger.log line). Six minutes after boot, A uses `id(ltc).set_fps("30")` to simulate HA changing fps. B sets `online_timeout` to 3 minutes, `resync_interval` to 2 minutes, and `usb_keeps_online: false`, so it enters low power even while plugged into USB.
- Timing note: for the first 15 minutes after boot, a node in low power only wakes at the 1 / 5 / 15 minute calibration windows. So B does not apply the setting at the next `resync_interval`, but at the next calibration window. After 15 minutes it is one sync interval.
- Pass: B applies the new fps (within the slowest sync interval in low power, or the next calibration window within 15 minutes of boot); the settings are still there after both nodes reboot ("Restored synced settings rev N"). A settings change is written to flash immediately, so it must also survive a direct power cut and restart.

> Note: synced items (fps, sync interval, online time) follow the synced values and override the values in each node's YAML. On 2026-12-06, B therefore used A's 30-minute online time instead of its own 3 minutes. Before testing, turn off `settings_sync` in the local test config (or press "Reset Synced Settings").

### 6. OTA

- On 2026-12-06 it was decided to skip a dedicated test: OTA is a built-in ESPHome feature. We only added a flag "do not enter low power during OTA" (the same path as staying online when USB is plugged in). On failure the board stays on the old version, and you can retry or flash over USB. Confirm it during real OTA with HA / Dashboard.

- Steps: while the hybrid is online, do one OTA update with the ESPHome Dashboard or `esphome run`.
- Pass: the update succeeds and the node locks normally after reboot; it does not enter low power during OTA.

### 7. Output level

- The functional test only confirms that after switching HA's Output Level between mic and line, LTC still decodes, and the setting is kept after reboot. With the component-free wiring, switching to line moves the output to GPIO6 and GPIO5 becomes high impedance, so short GPIO5 and GPIO6 together before line-in (the pin that is not outputting is high impedance and can be paralleled directly).
- The voltage (mic about 15 mV p-p, line about 0.6 V p-p) needs a real output stage ([hardware.md](../manual/hardware.md)) and belongs to the unified measurement.

### 8. Mic pass-through noise

- This is a physical measurement, done together once the circuit is stable; for the method see [hardware.md verification methods](../manual/hardware.md).

### 9. Power Mode

Not tested separately (2026-12-21): observed in use.

- Steps:
  1. Boot the hybrid online and set "Power Mode" to `always_online` in HA. Wait past `online_timeout` (you can first shorten Online Time After Power-on) and the "after the last settings change" time, and confirm it does not enter low power. Then press "Enter Low Power". Reboot once and check whether the mode is kept.
  2. Select `low_power`: confirm it no longer goes online when the time is up (it stays online when plugged into the computer's USB); the setting is kept after reboot, and the node does not go online after boot (when the hotspot name is known).
  3. Select `hybrid`: it returns to staying online for a while after boot, then low power.
- Expected: in `always_online`, Sync State shows "online (always)" (once synced) and the log shows "Power mode: always_online". Pressing "Enter Low Power" first changes the mode back to `hybrid` (log "Power mode: hybrid") and then enters low power. When changed to `low_power`, the log shows "Power mode: low_power". The mode is stored in flash per node and is not synced.
- Pass: during `always_online` it stays online and HA does not go offline; the button can exit; all three modes are kept after reboot; `low_power` no longer goes online by itself. An iPhone hotspot is not shut down when no other device is connected.

### 10. log_stats status line

Not tested separately (2026-12-21): observed in use.

- Steps: add `log_stats: 30s` under `ltc_gen:` and watch the serial port with `esphome logs` or `tools/serial_log.py`.
- Expected log: one line every 30 seconds: "stats: <Sync State> | tc … | locked yes/no | ppm … | sync err … us | phase rms … us | … C | model learned/not yet (N pts, X C spread)". A base prints "stats: <state>, tc …" (the state is "base, own clock" etc., see [verify.md](verify.md)). Nothing is printed when unset or set to `0s`.
- Pass: the line count and interval are correct, and the values match HA's sensors.

### 11. Sync window ends early

Not tested separately (2026-12-21): observed in use.

- Steps: after the node locks, watch the log and Sync State (the duration of `syncing`) for at least 3 periodic sync windows. To test the first window, boot a board that was reflashed after erase flash (no stored temperature model).
- Expected: with a temperature model, a periodic window ends after 12 samples and at least 1.5 s, so the radio is on for about 1.5 s instead of 3 s. With no anchor and no model (the first window after boot), it needs 20 samples spanning 8.5 s, and the maximum is still `initial_window` (12 s).
- Pass: the window ends before its maximum time and the sync error (`sync_error`) does not get worse; the settings broadcast (once per second) is still received (the window is at least 1.5 s).

### 12. Role / Time Source switching

Not tested separately (2026-12-21): observed in use.

- Setup: three boards (one base, two receivers) or two boards swapping roles; phone hotspot on, all boards connected to the same hotspot (`ltc-node.yaml`; a base with a hotspot follows the hotspot and broadcasts using the hotspot time).
- Steps:
  1. On one board, select "Role" `base` in HA. The log shows "Role: base (applied after restart)", and about 1 second later it restarts automatically. After the restart, Role shows `base` and Sync State shows "base, hotspot timeline" (when the hotspot is reachable; without a hotspot it is "base, own clock"). Change it back to `receiver`, which also restarts and is kept.
  2. On another board, select "Time Source" `espnow`: the log shows "Time source: espnow (applied after restart)", and the setting is kept after the restart. While online (connected to the hotspot) it should hear the base and lock. Then select `wifi` and `hotspot` once each, and confirm both are kept after reboot.
  3. The `espnow` receiver enters low power (press "Enter Low Power" or wait for `online_timeout`): after Wi-Fi is off, it still receives the base's beacon in every sync window, using the channel learned while online.
  4. Change Frame Rate on the base and note whether it is kept after the restart (the base takes part in settings sync on the hotspot timeline, so it is expected to be kept and synced to the receivers; this is new behavior and not yet verified on hardware).
- Expected: Role / Time Source are stored in flash per board and not synced (changing one board leaves the others unchanged); each of the three Time Sources syncs; LTC is not interrupted other than by the switching restart.
- Pass: both settings can be changed and are kept after reboot; the `espnow` receiver locks both online and in low power. Point 4 is record only and not counted as a failure (details are in item 15).

### 13. Low power after 2 minutes without Wi-Fi

Not tested separately (2026-12-21): observed in use.

- Steps: boot the hybrid (any Time Source, including `espnow`) online and synced, turn off the phone hotspot (or take the node somewhere it cannot receive it), and wait 2 minutes. Then turn the hotspot on again and confirm it returns to online / sync. Also test: in the same situation with the computer's USB plugged in (or `power_mode: always_online`), confirm it does not enter low power.
- Expected log: "No Wi-Fi connection for 120 s", then "Entering low-power mode". It does not enter low power with USB plugged in, charging, OTA, or `always_online`.
- Pass: after the hotspot has been off for a full 2 minutes, it enters low power by itself and keeps syncing (no need to wait for `online_timeout`), and LTC is not interrupted; with a stay-online condition, it does not enter low power.

### 14. Receiver auto: hotspot and base switching

- Status: implemented and compiled, not yet tested on hardware.
- Setup: three boards (one base, two receivers); set the receivers' Time Source to `auto` (changing it restarts automatically); phone hotspot on, and the base placed where it can receive the hotspot.
- Steps:
  1. Boot a receiver and watch the log and Sync State: before it is synced after boot, it shows "waiting for hotspot or base"; after it syncs to the hotspot, the log shows "Time source: following the hotspot".
  2. Turn off the phone hotspot and wait a few sync windows: the receiver switches to following the base, the log shows "Time source: following the base (ESP-NOW)", and the timecode jumps once. In free-run, Sync State ends with ", base".
  3. While following the base, note how often it scans for the hotspot (once every 6th window, about 2 seconds each).
  4. Turn the hotspot on again: after the next scan finds the hotspot, the log shows "Time source: following the hotspot" and the timecode jumps once more.
  5. Channel when there is no hotspot: note that it uses the channel of the last hotspot (the cases of then using `channel:` and then using 1 can be tested with a new board or erase flash).
- Expected: when a hotspot beacon is in the window, only the hotspot is used; the base is used only when there is none; each switch between the two sources jumps once, with no back-and-forth flapping.
- Pass: both directions switch, each with only one jump, LTC is not interrupted; all receivers are still aligned after switching.
- Test result: (not tested)

### 15. Base: act as clock without a hotspot, switch when the hotspot appears (whole group jumps once)

- Status: implemented and compiled, not yet tested on hardware.
- Setup: `ltc-node.yaml`, with at least one base and one receiver (the receiver can be `espnow` or `auto`); the base has already learned the hotspot name (connected to the hotspot once), or `hotspot_ssid` is set in the YAML.
- Steps:
  1. With the hotspot off, boot the base: Sync State shows "base, own clock". The ESPHome base logs "Base: no Wi-Fi for 30 s, broadcasting on channel N" after 30 seconds without Wi-Fi, and the receivers lock to the base.
  2. Turn on the hotspot: the base searches about every 60 seconds (broadcast pauses for about 2 seconds). When it finds the hotspot, the log shows "Base: hotspot found, reconnecting" and Home Assistant comes back.
  3. Until the first sync window succeeds (about 12 seconds), the base's LTC output is paused. After success, the log shows "Base: following the hotspot timeline (receivers jump once)", Sync State becomes "base, hotspot timeline", the whole group's timecode jumps once and is aligned afterwards, and the receivers re-pair automatically.
  4. On the hotspot timeline, change Frame Rate on the base: it is kept after restart and synced to the receivers; pressing Jam restarts the whole group together.
  5. With `time_id` (SNTP) and no origin yet for this group: the log "Timecode anchored to time of day (group origin)" appears only once.
  6. A base with no hotspot name at all (for example `examples/ltc-master.yaml`): confirm it never scans, and Sync State stays "base, own clock".
- Expected: Sync State and the log appear in the order above; the whole group jumps only once; a base without a hotspot name behaves as before.
- Pass: after switching, the timecode is the same on the base, the receivers, and the receivers that follow the hotspot.
- Test result: (not tested)

### 16. Base: keep the timeline after the hotspot disappears

- Status: implemented and compiled, not yet tested on hardware.
- Setup: same as item 15 after step 3, with the base on the hotspot timeline ("base, hotspot timeline").
- Steps: turn off the phone hotspot and keep recording the log and Sync State for tens of minutes (including the switch to its own radio after 30 seconds and the hotspot search every 60 seconds); then turn the hotspot on again and see whether the base returns to the hotspot.
- Expected: Sync State becomes "base, hotspot lost, free-run", the timecode does not jump, the ESP-NOW broadcast is not interrupted, and receivers following the base are unaffected; after the hotspot returns, the base re-calibrates to the hotspot.
- Pass: the timecode on both the base and the receivers has no jump while the hotspot is gone. When a phone hotspot comes back its TSF restarts from zero, so one jump on its return is expected today (continuity across a restart is #11, Backlog).
- Test result: (not tested)

### 17. Low battery protection

- Status: implemented and compiled, not yet tested on hardware.
- Setup: `ltc-node.yaml` (with `low_battery:`, defaults `low_battery_warning` 3.5 V and `low_battery_cutoff` 3.3 V); use an adjustable power supply on BAT in place of the battery, with no USB.
- Steps:
  1. Start at 4.0 V and lower it slowly while watching the log and HA's Low Battery.
  2. Below 3.5 V: confirm the log shows "Low battery: X V" and Low Battery turns on; raise it back above 3.6 V and confirm it clears.
  3. Lower it below 3.3 V and hold: confirm it reads every 5 seconds, and after 3 consecutive readings the log shows "Battery X V below Y V: LTC off, deep sleep (charge, then power cycle)", LTC and the LED turn off, the output pin is high impedance, and nothing happens afterwards.
  4. Set the voltage back to normal: it does not wake up just because the voltage rises; it only boots after a reset or reconnecting the power.
  5. Plug in the computer's USB and repeat step 3: it does not enter deep sleep.
  6. Also test: when the reading is below 0.5 V (BAT not connected), it does not enter deep sleep.
- Expected: the warning and cutoff happen near 3.5 V and 3.3 V respectively (the actual values depend on the divider and ADC error; note the supply voltage at the actual trigger).
- Pass: the warning, the cutoff, and no cutoff with USB all match.
- Test result: (not tested)

### 18. LED blink

Not tested separately (2026-12-21): observed in use.

- Status: implemented and compiled, not yet tested on hardware.
- Setup: a board with an LED connected (GPIO20 on the carrier PCB).
- Steps: after lock, watch the LED: by default (`led_mode: blink`) it flashes once every 2 seconds (about 60 ms); after reflashing with `led_mode: steady` it stays on. When not locked, it is off in both modes. With a current meter, note the difference in average current (expected about 0.1 mA versus about 4 mA, calculated).
- Pass: the pattern matches in both modes, and it is off when not locked.
- Test result: (not tested)

### 19. No client for 5 minutes goes to low power

Not tested separately (2026-12-21): observed in use.

- Status: implemented and compiled, not yet tested on hardware.
- Setup: hybrid, `online_idle_timeout` default `5min`; no USB; HA must not connect to this board (turn HA off first or make it unable to connect).
- Steps:
  1. Boot and wait 5 minutes: confirm the log shows "No client connected for 300 s", then "Entering low-power mode", and LTC is not interrupted.
  2. Reboot and let HA connect within 5 minutes: confirm it does not enter low power early, and follows `online_timeout` (30 minutes) instead.
  3. Reboot and change one setting locally (web page) within 5 minutes: confirm it counts as someone using it and does not enter low power early.
  4. Set `online_idle_timeout: 0s`: confirm the feature is off.
  5. Boot with the computer's USB plugged in (or `power_mode: always_online`): confirm it stays online after 5 minutes.
- Pass: the behavior in each case is as expected.
- Test result: (not tested)

### 20. Time of day as timecode (hotspot mode)

Not tested separately (2026-12-21): observed in use.

- Status: implemented and compiled, not yet tested on hardware.
- Setup: `time_of_day: "true"` (needs `time_id`), two or more receivers on the same phone hotspot, at least one online with valid SNTP or HA time.
- Steps:
  1. After boot, wait for the time to become valid (a few minutes at most): confirm the log shows "Timecode anchored to time of day (was off by N ms)" and the timecode equals local time.
  2. Record the LTC of two nodes on the same recorder (`ltc_compare.py`) and confirm the two are aligned with each other.
  3. Turn the phone hotspot off and on again (TSF reset): confirm the online nodes re-sync to the time of day, the whole group jumps once together and stays aligned afterwards; nodes in low power catch up at the next sync window.
  4. Run for several hours and note the number of time-of-day syncs and the offsets: expect a few small timecode jumps (over 2 frames) caused by drift, all at the same time across the group.
  5. Across midnight: the timecode goes from 23:59:59 back to 00:00:00:00.
  6. A receiver set to `auto` that follows the base does not sync to time of day itself (the log does not show anchored).
- Pass: the timecode equals local time, the whole group is aligned, and jumps happen only when the offset exceeds 2 frames.
- Test result: (not tested)


### Completed radio and codec baselines (2026-12-06)

The procedures and results are all in [test-results/2026-12-06.md](test-results/2026-12-06.md); no need to read them until they are rerun. R2b is still to be tested, see below.

- R1 ESP-NOW sync: ✅, 30/30 samples per window with the antenna attached, 1 and 5 minute calibration succeeded. [Procedure and results](test-results/2026-12-06.md#r1-esp-now-sync)
- R2 ESP-NOW bandwidth baseline: ✅ recorded, 1M / 11M have almost no packet loss, OFDM rates have 0.5–1.2 % packet loss at -31 dBm. [Procedure and results](test-results/2026-12-06.md#r2-esp-now-bandwidth-baseline)
- R3 Reference loss and recovery: ✅ ESP-NOW and hotspot versions, the node reconnects by itself without a reboot. [Procedure and results](test-results/2026-12-06.md#r3-reference-loss-and-recovery)
- R4 Temperature compensation: ✅ heater procedure, it saves and loads back (coefficients match); not rerun with the new firmware. [Procedure and results](test-results/2026-12-06.md#r4-temperature-compensation)
- R5 ESP-NOW timestamps: hardware receive timestamp jitter about 4–8 µs, no worse under load. [Procedure and results](test-results/2026-12-06.md#r5-esp-now-timestamps)
- A1 Codec benchmark: SBC / ADPCM / Opus are feasible on the C3; LC3 cannot be used. [Procedure and results](test-results/2026-12-06.md#a1-codec-benchmark)
- A2 Codec timing details: SBC is nearly transparent at the edges from bitpool 20; Opus needs about 96 kbps. [Procedure and results](test-results/2026-12-06.md#a2-codec-timing-details)
- A3 ESP-NOW audio protection sweep: redundancy / retransmission works against random packet loss, not against consecutive loss. [Procedure and results](test-results/2026-12-06.md#a3-esp-now-audio-protection-sweep)
- A4 Time-spread redundancy: at 11M, adding 2–3 packets of offset redundancy works; the latency budget is about 60–80 ms. [Procedure and results](test-results/2026-12-06.md#a4-time-spread-redundancy)

### R2b. PHY rate, signal strength, and saturation sweep (audio packet shape)

- Purpose: choose the PHY rate for the audio reference track. The principle is "the fastest rate whose packet loss at the on-site signal strength stays below the threshold" ([decisions.md](decisions.md) decision of 2026-12-08). It must answer three questions:
  1. Is the OFDM packet loss (0.5–1.2 %) seen in R2 at -31 dBm caused by receiver saturation from too strong a signal?
  2. The packet loss rate of each rate at different signal strengths, and the **consecutive packet loss length** (redundancy only recovers 1 neighboring packet; 2 or more consecutive packets need concealment).
  3. The current 11M is an old 802.11b rate; can OFDM at 12M and above replace it?
- Tool: [test/hw/espnow_bench](../../test/hw/espnow_bench) (the same set as R2; the receiver is unchanged). Flash A with `bw-tx-phy.yaml` or `bw-tx-sat.yaml`, and B with `bw-rx.yaml` (run `esphome run` in that folder). Both boards need antennas. Record B's log with `tools/serial_log.py`, one file per location and per suite, then summarize with `python3 bwsum.py <log>`.
- The packet shape is fixed to the current audio stream: 1322 B (7 SBC frames + the previous packet as redundancy), 54 packets per second, broadcast (no ACK, no retransmission).
- Two suites:

| suite | Content | Per round |
|---|---|---|
| `phy` | 11M, 6M, 12M, 18M, 24M, 36M, 54M, MCS0, MCS3, MCS5, MCS7, 20 s each (about 1080 packets, packet loss resolution about 0.1 %) | About 4 minutes |
| `sat` | 11M, 24M, MCS7, each run for 10 s at the transmit power limits 20 / 14 / 8 / 2 dBm | About 2.2 minutes |

- The receiver prints one line per scenario: packet loss rate, RSSI average and minimum, transmit power, the **consecutive packet loss length distribution** (how many times `bursts=1/2/3-5/6+` occurred) and the longest one (`maxgap`).
- Test points are distinguished by **signal strength**, not distance: use distance, walls, obstruction, or transmit power to bring the RSSI that B receives (see `rssi_avg` on the 11M line) into the range in the table below. The test environment is cleaner than the field, and the field can only be worse, so test with weaker signals than the expected field conditions to leave margin.

| Position | B's RSSI (11M) | Purpose | What to run |
|---|---|---|---|
| Close range (same desk) | About -30 dBm (reproduces R2) | Baseline; saturation check | `phy` >= 3 rounds; `sat` only if the close-range OFDM loss looks abnormal |
| Expected real distance | The strength expected in the field (wall, obstruction, or distance) | Rate choice | `phy` >= 3 rounds |

Decision 2026-12-21: two positions only (close range and the expected real distance) instead of four signal strengths. Run the `sat` suite only if the close-range OFDM loss looks abnormal (R2 saw 0.5–1.2 % at -31 dBm). The optional channel comparison and interference point are dropped from the plan.

- For each test point, record the average RSSI of 11M and how this strength was set (wall, obstruction, transmit power, ...); that is enough.
- Channel: default 1.
- Estimated time: about 12 minutes per position (plus about 7 minutes if `sat` is needed), about 30–40 minutes in total (not counting moving).
- Reading the results:
  1. **Saturation** (only if `sat` was run): in the close-range `sat` runs, if the packet loss of 24M / MCS7 disappears as the transmit power drops (RSSI moves toward -45 to -60 dBm) while 11M is unaffected, it is confirmed to be strong-signal saturation. In real use it is not a concern; the base can lower its power if needed. If the loss remains after lowering the power, investigate the cause separately, and do not adopt OFDM for now.
  2. **Choosing a rate**: at the expected real distance, among the rates with packet loss <= 1 % and almost no consecutive loss of 3 or more packets (`3-5`, `6+`) (provisional: <= 1 time per round), choose the fastest. Compare with the close-range result to see how much margin remains. The thresholds are provisional and will be set after measuring.
  3. Compare with 11M at the same position: at the real distance the new rate should not be clearly worse than 11M, otherwise keep 11M.
  4. Different rates need different signal strengths. Recording "at what strength each rate starts losing packets" is the basis for later judging whether the field is good enough.
- Airtime reference (each packet is 1322 B plus about 43 B of ESP-NOW packet header, 54 packets per second; only the packet itself, without idle gaps or backoff, so the share is lower than the measured one in A3; calculated):

| Rate | Per packet about | Airtime share |
|---|---|---|
| 11M (DSSS / CCK, long preamble) | 1185 µs | 6.4 % |
| 6M | 1850 µs | 10.0 % |
| 12M | 938 µs | 5.1 % |
| 18M | 634 µs | 3.4 % |
| 24M | 482 µs | 2.6 % |
| 36M | 330 µs | 1.8 % |
| 54M | 230 µs | 1.2 % |
| MCS0 | 1726 µs | 9.3 % |
| MCS3 | 466 µs | 2.5 % |
| MCS5 | 254 µs | 1.4 % |
| MCS7 (short guard interval) | 197 µs | 1.1 % |

- This is a radio baseline and does not belong to a firmware or hardware version. There is no pass threshold; the result decides the default audio rate. Rerun it when changing the antenna, the enclosure, or the radio settings.
- Test result: (not tested)

## Hardware test records

Test results go in `docs/dev/test-results/<date>.md` (one file per day); only an index is kept here.

- [2026-12-06](test-results/2026-12-06.md): the first day of functional tests (two XIAO ESP32C3 boards); procedures, results, and raw records for items 2 and 5, R1–R5, and A1–A4.
