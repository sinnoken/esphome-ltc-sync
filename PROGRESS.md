# Project progress

Last updated: 2026-12-21 (docs cleanup and ltc_device.cpp split)

## Goal and principles

- **The only hard target**: over 24 hours, timecode error between nodes ≤ 15 ms (worst case is two nodes drifting in opposite directions, so each gets about 7.5 ms).
- **Everything else favors low power**: sync interval, window length, CPU frequency, online time, LED, log level. Tune toward lower power as long as measurements still hold 15 ms.
- **Eliminate drift at the lowest layer**: only `SyncClock` (offset, rate, temperature) makes timing decisions; the waveform engine only converts common time to RMT ticks; LTC encoding, output level, ESPHome, and settings sync only convert and must not affect timing.
- **Time source**: phone-hotspot beacon TSF first, a normal Wi-Fi AP second, ESP-NOW master as backup. No GPS.
- **Mark on-hardware status ✅ only from measured data**; simulation or a passing build does not count.
- **Do physical measurements together**: current, noise floor, crosstalk, circuit levels and similar analog / physical measurements are done in one round after firmware and circuit are stable, not piecemeal while the design is still changing. Until then, only functional checks.

## Current version

- **v0.4.0**: released (2026-12-07 02:53 UTC, stable, Latest; the Release workflow ran successfully for the first time with the new layout, with four C3 firmware files (ESPHome factory / ota, native merged / app) and two manifests). The refactoring in this version has not had a boot smoke check yet, and the new features (auto, base auto-switch) have not been measured. Previous version v0.3.0 (2026-12-06).
- GitHub CI: all passing (host tests + full build of all YAMLs, ESP-IDF 5.5.6 / ESPHome 2026.10.2, versions pinned). CI runs only when code or YAML changes.
- On hardware: functional tests 2 and 5, R1–R5, and A1–A4 passed (see phase 1 below); 1, 3, 4 (need a recorder) and 7, 8 (need analog circuit) are pending.

## Handoff (2026-12-21): next steps

For the next session: follow this section in order; details are in the sections below and in docs/dev/functional-tests.md.

**Tasks are tracked as GitHub issues by milestone** (`gh issue list --milestone <name>`): `v0.5.0` (#4–#12; #1 done, #3 closed: no rc tag), `hw-carrier-v0.4` (#13–#16), `Backlog` (#2, #15, #17–#20). This section is the overview; the issues hold the details and results.

**Principles**
- **Fixes before additions**: handle clear bugs first. Defer new features until after v0.5.0 so they do not mix with hardware verification.
- **Freeze features during hardware verification**: bug fixes only. Nothing has been on hardware since v0.3.0, so do not pile up more unverified changes.

**Current state**
- Latest main is 8c2e1a9 (fix the audio base cutting the stream every minute), all four CI jobs pass.
- All known clear bugs are fixed.
- 2026-12-21 cleanup (the user decided to do it before hardware verification; behavior unchanged): `ltc_device.cpp` was split by function into 5 .cpp files + `ltc_device_priv.h` (pure move, line-by-line comparison shows nothing added or dropped; the local ESPHome `ltc-node.yaml` and the native IDF both build, 0 warnings). Docs: design decisions moved to docs/dev/decisions.md, investigations to docs/dev/investigations.md, power estimates to docs/dev/power.md, test baseline to docs/dev/accuracy.md, raw 2026-12-06 hardware test records to docs/dev/test-results/2026-12-06.md. The rc1 hardware verification will cover this split too.
- The R2b tool in `test/hw/espnow_bench` compiles (2026-12-21, 0 warnings; #1 closed).

**Phase 1: before going to hardware (no hardware needed)**
1. ~~Compile the R2b tool on the Mac~~: done 2026-12-21 (#1).
2. Decide whether to do A1 before hardware. A1 adds a `sync_group` hash to ESP-NOW beacon and audio packets.
   - Nature: a feature gap (today only the settings packet is grouped; with two bases on the same channel, a node switches between them).
   - It changes the packet format and bumps the version number, so old and new firmware cannot be mixed; if it is to be done, do it before hardware, otherwise tests must be repeated.
   - **Decided 2026-12-21: moved to Backlog** (#2): done after v0.5.0 together with other packet-format changes; hardware tests proceed without it.

No release candidate tag (user, 2026-12-21: too few changes since v0.4.0). Hardware tests run on a main commit; record its SHA with the results.

**Phase 2: firmware hardware verification (on a main commit, the user does the hands-on work)**
- Order: F1 (#4) → R2b (#5) → F2 (#6) → F3 / AU (#7) (see "unified hardware test phase" below and functional-tests.md).
- **Only risky items get a dedicated test** (user, 2026-12-21: the circuits and features are simple). F1 = boot smoke check + hotspot/base switching (14, 16, 15); F2 = one ≥ 30 min stereo recording (1, 3, 4, and listen for 8); R2b at two distances; AU. Everything else is not tested separately, observed in use and stays ⬜.

**Phase 3: decide from results, then release v0.5.0**
- Which 802.11n MCS to use for the audio PHY rate (from R2b).
- Defaults such as `resync_interval`.
- Make `auto` the default and merge `examples/ltc-master.yaml` into `ltc-node.yaml`.
- Whether to avoid the timecode jump on hotspot restart (depends on the actual behavior seen in F1).

**Hardware track (for hw-carrier-v0.4; starts after the bare-XIAO tests #4–#7 are done, user decision 2026-12-21)**
- H1–H3, PCB prototype, enclosure test print.
- New items to do together with the H3 current measurement: a `MAX_MODEM` power-saving option while online, and a peripheral clock diagnostic log.

**New items (after v0.5.0, not scheduled)**

| Item | Description |
|---|---|
| A2 Per-channel search when no base is found | A node with a fixed channel and no hotspot name currently stays on the wrong channel and waits forever |
| B1 Use the hardware receive timestamp | Needs continuous conversion of `rx_ctrl.timestamp` to esp_timer and detection of offset jumps |
| B2 No timecode jump when the hotspot restarts | See the open items in docs/dev/models.md |

Deferred: DFS downclocking, FEC / time-spread redundancy, LE Audio, S/PDIF output (see [docs/dev/decisions.md](docs/dev/decisions.md)).


## Feature status

Implementation, builds (CI / local Mac), and host tests are all ✅ unless noted in parentheses (local CI `tools/local_ci.sh` has also been run). A ✅ in the on-hardware column comes only from user data; ⬜ means not verified.

| Feature | On hardware |
|---|---|
| LTC encoding 24 / 25 / 29.97DF / 30 (RMT output; bit-exact with libltc) | ⬜ |
| Hotspot beacon TSF sync (passive, receive only; the 24 h simulation does not cover TSF capture and the scheduling glue) | ✅ item 2: locked in about 29 s; R3: recovers after hotspot outage |
| Low-power schedule (12 s at boot + 1/5/15 min calibration + periodic sync) | ✅ R1, R4, item 5 log shows the 1, 5, 15 min calibration windows |
| Temperature compensation + curve saved to flash (simulation uses an assumed curve) | ✅ R4: learned, saved, same coefficients read back after reboot |
| Hybrid: online 30 min / 2 min after a settings change → low power; USB / charging / OTA stay online (the switch itself is not covered by host tests) | Partial: entering low power seen (item 5, R3); return to online on USB / charging pending item 4 |
| ESP-NOW settings sync (fps / jam / sync interval / online time) | ✅ item 5: fps reached a low-power node, read back after reboot |
| ESP-NOW master mode (`time_id` as time of day) | ✅ R1 (`time_id` not tested) |
| Hybrid Always Online; option `power_mode` (hybrid / low_power / always_online, replaces the two old YAMLs) | ⬜ not tested separately, observed in use |
| `log_stats` status line | ⬜ not tested separately, observed in use (already in use) |
| Sync window ends early | Partial: boot to lock 29.3 → 26 s; regular windows not tested separately, observed in use |
| Lock threshold 0.5 ms lock / 2 ms lose lock | ✅ after the fix, the hotspot build in R3 re-locked |
| Refactor: parameter interface (`ltc_params.h`) and device layer (`ltc_device`) decoupled from ESPHome; LED / battery moved into the component | ⬜ behavior should be unchanged and reuse existing saved data; pending flash check |
| Native ESP-IDF firmware (`firmware/idf`, Kconfig, NVS, JSON config, USB serial commands) | ⬜ |
| Per-chip release files, ESP Web Tools manifests, `boards/`, independent hardware releases (`hw-*`); v0.4.0 Release succeeded | Browser / web flashing needs GitHub Pages (Pages workflow not run); Hardware release never run |
| Low-battery protection, LED blink, go offline early when nobody is connected, time of day as timecode (`time_of_day`) | ⬜ low-battery cutoff: H1 (#13); LED, offline when unused, time of day: not tested separately, observed in use |
| Roles receiver / base, time sources hotspot / espnow / wifi as per-node runtime options; ESP-NOW receivers also have online / low power; online that cannot reach Wi-Fi for 2 minutes goes to low power | ⬜ not tested separately, observed in use (role / source switching itself is exercised by F1) |
| Receiver `source: auto` (listens to hotspot and base in the same window, hotspot first; default is still hotspot); base auto-switch (follow and relay the hotspot if there is one, otherwise be the clock itself) | ⬜ F1 items 14–16 (#4) |
| Audio reference track step 1: host-side `audio_core.h` (`test_audio`: phase converges within 1 sample, redundancy recovers 97 % at 5 % packet loss) | — step 2 puts it on the device |
| Audio reference track step 2: firmware (option `audio`; base sends an SBC test signal, receiver outputs PDM on GPIO7) | ⬜ AU1–AU4 |
| mic / line software switch; `tools/ltc_compare.py` | ⬜ |
| Carrier board PCB v0.4 (JLCPCB files, optional) / 3D-printed enclosure (optional) | ⬜ not prototyped / not test printed |

## Test baseline (main-line LTC, tentative)

The equivalence between LT-1 – LT-12 and the 4 h recording has moved to [docs/dev/accuracy.md](docs/dev/accuracy.md#test-baselines-main-line-ltc-provisional).

## Roadmap

### Phase 1: functional tests (in order)

Hardware is an XIAO ESP32C3 on perfboard or a breadboard ([docs/manual/hardware.md](docs/manual/hardware.md)); during development, the no-component wiring can be used. Functional tests prove the feature works; they do not measure error (error goes in phase 2). The setup, steps, expected log, pass criteria, and detailed measurement records for each item are in [docs/dev/functional-tests.md](docs/dev/functional-tests.md) (raw data: [docs/dev/test-results/2026-12-06.md](docs/dev/test-results/2026-12-06.md)); here only the checkbox and a one-line summary.

- [ ] **1. LTC output**: connect one node's LTC to a recorder and confirm timecode and fps are correct (Resolve or `ltc_compare.py`).
- [x] **2. Hotspot sync**: 2026-12-06, two units locked in about 29.3 s after the antenna was attached (26 s after v0.3.0 ended the window early). See functional-tests.md.
- [ ] **3. Two units in sync**: two units on the left and right channels of a stereo recorder for ≥ 30 minutes; note the offset range and trend with `ltc_compare.py`.
- [ ] **4. Hybrid switch**: online → low power → plug in USB and return to online, with LTC uninterrupted throughout (can be recorded together with item 3).
- [x] **5. Settings sync**: 2026-12-06, changing fps reached B in low power (after about 9.5 minutes), and both read it back after reboot. See functional-tests.md.
- [~] **6. OTA**: no dedicated test (built into ESPHome; it only adds a "no low power during OTA" flag); confirm it during actual use.
- [ ] **7. Output level**: in the functional test phase, only confirm LTC still decodes after switching mic / line and that the setting survives a reboot; voltages (mic about 15 mV p-p, line about 0.6 V p-p) are measured in the unified measurement.
- [ ] **8. Mic passthrough noise**: with the mic connected and silent, compare the right-channel noise floor with the node off / running by itself / syncing.
- [x] **R1. ESP-NOW sync**: 2026-12-06, 30/30 beacons per window, 1 and 5 minute calibrations succeeded. See [test-results/2026-12-06.md](docs/dev/test-results/2026-12-06.md).
- [x] **R2. ESP-NOW bandwidth baseline**: 2026-12-06, 1M saturated at about 0.54–0.78 Mbps, MCS7 about 3.1–14.2 Mbps; OFDM close-range packet loss 0.5–1.2 % (pending R2b). See [test-results/2026-12-06.md](docs/dev/test-results/2026-12-06.md).
- [ ] **R2b. PHY rate × signal strength × transmit power sweep** (audio packet 1322 B, 54 packets/s, to tell whether OFDM packet loss is receiver saturation): tool is the `phy` / `sat` suites of `test/hw/espnow_bench` (2026-12-08, **not yet build-verified**); steps in functional-tests.md R2b; the result decides the default audio rate.
- [x] **R3. Reference outage and recovery**: 2026-12-06, passed for both ESP-NOW and hotspot builds (the hotspot build found a BSSID bug, fixed in 7934855). See [test-results/2026-12-06.md](docs/dev/test-results/2026-12-06.md).
- [x] **R4. Temperature compensation function**: 2026-12-06, temperature term learned, saved after 30 minutes, same coefficients read back after reboot. See [test-results/2026-12-06.md](docs/dev/test-results/2026-12-06.md).
- [x] **R5. ESP-NOW timestamp**: 2026-12-06, hardware receive timestamp jitter about 4–8 µs. See [test-results/2026-12-06.md](docs/dev/test-results/2026-12-06.md).
- [x] **A1. Codec benchmark**: 2026-12-06, SBC about 10 % CPU, Opus encode 36–42 %, LC3 not adopted. See [test-results/2026-12-06.md](docs/dev/test-results/2026-12-06.md).
- [x] **A2. Codec timing details**: 2026-12-06, SBC bitpool ≥ 20 edge error about ±1 µs; Opus needs about 96 kbps. See [test-results/2026-12-06.md](docs/dev/test-results/2026-12-06.md).
- [x] **A3. ESP-NOW audio protection sweep**: 2026-12-06, redundancy / retransmit cut 5 % random loss to under 1 %, no effect on burst loss. See [test-results/2026-12-06.md](docs/dev/test-results/2026-12-06.md).
- [x] **A4. Time-spread redundancy**: 2026-12-06, 11M with the previous 2–3 packets piggybacked cut 20 ms burst loss from about 5 % to 0.3–0.7 %. See [test-results/2026-12-06.md](docs/dev/test-results/2026-12-06.md).

### Phase 1b: firmware functional tests (per firmware version; done in one go when hardware is ready)

The firmware items not yet tested on hardware are combined into one test run with `tools/hwtest.py`, and results are recorded against the **firmware version** (currently v0.4.0). For the overview, order, and per-item script checks see [functional-tests.md: Unified hardware test phase](docs/dev/functional-tests.md#unified-hardware-test-phase-from-2026-12-07); mark on-hardware status ✅ only from that run's `results.md` and logs.

- [ ] **Batch F1**: two XIAO + phone hotspot + Mac (scripted), #4: boot smoke check + items 14, 16, 15. The rest (5, R1, 9, 9b, 10, 11, 12, 13, 19, 20, R4 rerun): not tested separately, observed in use.
- [ ] **Batch F2** (#6): audio interface / stereo recorder (`ltc_compare`): one ≥ 30 min recording covering items 1, 3, 4; listen for item 8 in it.

### Phase 1c: circuit and hardware tests (per hardware version; redo with each hardware revision)

Circuit, PCB, and enclosure tests are independent of firmware and results are recorded against the **hardware version** (`hw-*` tag + board config file; currently `hw-carrier-v0.4` = `boards/xiao-esp32c3-carrier-v0.4.json` is pending). `tools/hwtest.py --track hw` supports the scriptable part. See [functional-tests.md: Circuit and hardware tests](docs/dev/functional-tests.md#circuit-and-hardware-tests-by-hardware-version).

- [ ] **Batch H1** (#13): carrier board + adjustable power supply: battery voltage reading accuracy, item 17 low-battery cutoff. USB detection pin, item 18 LED: not tested separately, observed in use.
- [ ] **Batch H2** (#14): oscilloscope / audio interface: item 7 output level (item 8 is checked by listening in F2).
- Batch H3 moved to Backlog (#15): current measurement. Enclosure fit is checked when the test print is assembled, PCB dimensions before ordering (#16).

### Phase 2: measurement baseline (current settings, as the comparison baseline for later optimization)

- [ ] **Current**: USB current meter on the battery side; measure at 80 MHz with ltc_gen normal / ltc_gen removed / LED unplugged, plus current during the sync window and during the hybrid online period.
- [ ] **Peripheral clock diagnostic**: add a log line that prints `SYSTEM_PERIP_CLK_EN0/EN1` and the Wi-Fi clock registers on entering low power (static code inspection is done, see [docs/dev/investigations.md](docs/dev/investigations.md)).
- [ ] **Drift and jitter**: use `ltc_compare.py` to record the deviation measured at each sync (= actual drift over the previous interval) and frame-edge jitter.
- [ ] **Temperature compensation measurement**: first run periodic sync at different temperatures to learn the curve → then calibrate only once and turn off the hotspot for several hours, changing environment a few times (indoor ↔ outdoor) → turn the hotspot back on and look at the jump at the moment of re-sync.
  - Only needed when lengthening the sync interval. Extrapolation limit, discarding fast-changing-temperature samples, and skipping the save log are implemented in 432f905; the effect is pending measurement. Baseline coefficients are in [docs/dev/decisions.md](docs/dev/decisions.md) 2026-12-06.

### Phase 3: low-power optimization (each step must confirm 15 ms still holds)

- [ ] **Dynamic frequency scaling (DFS)**: downclock when idle, raise automatically when Wi-Fi is on; off by default, enabled by a YAML option; expected (estimate) about 15 mA → 9–11 mA (40 MHz). **Deferred** (2026-12-07, user decision: estimated benefit is low). Approach and items to measure are in [docs/dev/power.md](docs/dev/power.md), which also has the estimated current table.
- [x] **Go offline early when nobody uses it** (`online_idle_timeout`, default 5 minutes), **lock LED blink** (`led_mode: blink`, 60 ms every 2 seconds), **low-battery protection** (3.5 V warning, 3.3 V stop output and deep sleep): implemented 2026-12-07, not yet measured (items 17–20); details in [docs/dev/decisions.md](docs/dev/decisions.md).
- [ ] **Radio on only when needed**: ending the sync window early once enough beacons are received is done (v0.3.0); to do: schedule the sync interval from "predicted accumulated error" (estimate residual ppm from each sync's drift plus temperature change, and sync before the predicted error reaches about 5 ms; sync earlier on sharp temperature changes).
- [ ] Decide defaults such as `resync_interval` from measurements (based on the worst case).

### Phase 4: new features

- [x] **Time-of-day timecode in hotspot mode (`time_of_day`)** (implemented 2026-12-07, not yet measured): the LTC digits equal the time of day, and the time source keeps using ESPHome `time:` (`sntp` or `homeassistant`); an online node compares the group start with the time of day every minute, and if they differ by more than 2 frames it sends the start as a sync setting ("re-anchor the start", see [docs/dev/decisions.md](docs/dev/decisions.md) 2026-12-07); without SNTP the TSF-derived timecode is kept. The original linear conversion design (TOD = a + b·TSF) was superseded and is recorded in [docs/dev/investigations.md](docs/dev/investigations.md).

### Optional: hardware prototype (decide after functional tests are done)

The checklist has moved to [hardware/README.md](hardware/README.md#confirmations-around-prototyping-optional); none of it is done.

## Possible later work

- RMT continuous streaming: use a callback / simple encoder so the output is one uninterrupted long transaction, removing the gap of about 10 µs between transactions (currently the only part of the output path not decided by tick math). Decide after the phase 2 jitter data.
- Generate LTC on the C6 LP core (main core in deep sleep, the LP core toggles an LP IO using the XTAL_D2 clock): in theory down to a few mA, but needs a chip change, pure ESP-IDF, and a new carrier board. Consider only if "24 hours on 200 mAh" becomes a requirement; first run a minimal experiment measuring current and frequency accuracy.
- XIAO ESP32-C5 (dual-band Wi-Fi): evaluate if the hotspot having to be 2.4 GHz becomes a problem (need to confirm ESPHome support, TSF behavior on 5 GHz, and buy a dual-band antenna).
- 23.976 fps
- Let an online node report the state of other nodes (currently a node in low power does not transmit, so it cannot be seen)
- ESP Web Tools one-click flashing web page (like Athom)

## Audio reference track mode (planned; design in [docs/dev/audio-reference.md](docs/dev/audio-reference.md))

The L track stays LTC; the R track carries the director audio broadcast over ESP-NOW as a reference track. It keeps the XIAO C3 and adds no module (I2S PDM + RC filter); audio is always played out delayed by D. The decisions on codec, rate, and protection are in [docs/dev/decisions.md](docs/dev/decisions.md); it is scheduled after phase 4. Steps 1 and 2 are implemented; items to test:

- [ ] On-hardware numbers for packets arriving later than the delay D (`primary>D`, late, lost, margin min).
- [ ] Listen on hardware to packet-loss concealment (repeat the previous packet with a crossfade); confirm the master send lock (`tx_acquire_`) on hardware.
- [ ] Decode load on a node with Wi-Fi always on for receiving, and whether it runs at 80 MHz.
- [ ] Whether LTC phase jitter stays within budget in audio mode (RMT and I2S coexisting).
- [ ] Heat: a bare board with the radio at full load exceeds 80 °C within 90 seconds; in audio mode the radio is always on, so watch the enclosure.
- For the hardware receive timestamp conversion see B1 in the handoff (not a bug).

## Estimates and investigations

- Estimated current and similar numbers: [docs/dev/power.md](docs/dev/power.md).
- Investigations (overheating, antenna, stuck BSSID, locked threshold, audio base cutting the stream, etc.): [docs/dev/investigations.md](docs/dev/investigations.md).

## Known limitations

- All nodes must use the same 2.4 GHz hotspot; restarting the hotspot makes the timecode jump.
- Rebooting the master also makes the timecode jump (the master restarts from start_timecode).
- Synced settings (fps, sync interval, online time) take priority over each node's YAML values.
- An iPhone hotspot may hide itself when no device is connected; on Android, turn off auto-off for the hotspot.
- In the pure low-power build the hotspot name is fixed at compile time; the hybrid build can learn the hotspot name while online.
- A normal USB charger (no data connection) must be wired through a divider to GPIO10 to be detected.
- In hotspot mode the timecode is currently not the time of day (see phase 4).


## Design decisions

All moved to [docs/dev/decisions.md](docs/dev/decisions.md). Do not overturn the decisions there unless the user explicitly asks; to change one, add a new row to that table with the new decision and the reason.
