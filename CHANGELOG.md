# Changelog

## Unreleased

- Audio reference track (step 1 + 2, not yet tested on hardware): host-tested audio core (`audio_core.h`: packets with redundancy, jitter buffer, loss concealment by repeat + crossfade, resampler, playout phase control; D = 60 ms) and the device side (`ltc_audio.*`): option `audio: off / on` — a base sends an SBC test signal (1 kHz / 440 Hz with a click every second) over ESP-NOW at 11 Mbps, a receiver decodes and plays it with I2S PDM on GPIO7 (`audio_pin`), optional `audio_click_pin`, statistics in the log. Off by default; LTC unaffected.
- Native firmware: 1.5 MB app partition.
- Internal: the device layer `ltc_device.cpp` is split by function into `ltc_device.cpp`, `ltc_device_radio.cpp`, `ltc_device_sched.cpp`, `ltc_device_settings.cpp`, `ltc_device_status.cpp` and `ltc_device_priv.h` (functions moved verbatim; no behavior change).
- Fix: a base broadcasting audio without its hotspot no longer cuts the stream for ~2 s every minute. While audio is on it looks for the hotspot by listening on its own channel (0.5 s, no channel scan); a hotspot that came back on another channel is found once audio is off.
- Low-battery protection (with `battery_pin`): `low_battery_warning` (3.5 V, "Low Battery" binary sensor) and `low_battery_cutoff` (3.3 V: three readings below it -> LTC off, deep sleep until reset). Not while USB or the charging input power the node, not without a battery.
- Locked LED blinks by default (`led_mode: blink`, a 60 ms flash every 2 s; `steady` = always on).
- `online_idle_timeout` (5 min): a hybrid node goes to low power if no Home Assistant client connected after power-on.
- `time_of_day`: timecode = time of day in hotspot mode; an online node with a valid clock re-anchors the group's origin when it is off by more than 2 frames (synced, the whole group moves together).
- Web flasher on GitHub Pages (ESP Web Tools), updated by official releases or the Pages workflow. README: full images may erase saved settings; update with OTA / the app-only image.

## v0.4.0 (2026-12-07) — one firmware (role, source, power mode are settings), native ESP-IDF firmware, source failover, releases per chip

- Releases are per chip: `ltc-node-esphome-esp32c3-<tag>.factory.bin` / `.ota.bin` and the native `ltc-node-idf-esp32c3-<tag>.bin` (merged image, offset 0) plus `.app.bin`, with ESP Web Tools manifests; adding a chip is one line per build matrix. Hardware is released separately (`hw-*` tags, *Actions → Hardware release*, PCB and enclosure files). Board profiles in `boards/` (pins only; native firmware `import`), checked in CI by `tools/check_boards.py`.
- Native firmware: flash size set to 4 MB (XIAO ESP32C3).

- Receiver `source: auto` (optional, default stays `hotspot`): listens to the hotspot and a base in the same window; the hotspot wins, the base is used when no hotspot is heard. Log "Time source: following the hotspot / base (ESP-NOW)".
- Base failover: with a hotspot the base disciplines its clock to the hotspot and relays on its channel in hotspot time (it also joins settings sync, so its fps change is saved and synced); when the hotspot is gone it keeps that timeline in free-run; a base that has not seen a hotspot since boot is the clock on the last hotspot channel / `channel:` / 1 and looks for the hotspot (by name) every minute. An ESPHome base without Wi-Fi for 30 s switches the Wi-Fi component off to hold its channel. Without a hotspot name a base behaves as before. Sync State of a base: "base, own clock" / "base, hotspot timeline" / "base, hotspot lost, free-run".

- Role and time source are per-node runtime options: `role: receiver | base` (`node` / `master` still accepted), `source: hotspot | espnow | wifi`; Home Assistant selects "Role" and "Time Source" (saved, the node restarts 1 s later). API: `set_role()` / `get_role()`, `set_source()` / `get_source()`. `time_id` may be used with any role (used as a base).
- ESP-NOW receivers have the online / low-power behavior too (listen on the hotspot's channel while online, on their own radio in low power; a configured `channel:` wins). `examples/ltc-node-espnow.yaml` and `examples/ltc-master-wifi.yaml` are merged into `ltc-node.yaml` and removed; `examples/ltc-master.yaml` (base without a hotspot) stays until automatic source failover.
- Hybrid receivers that are online but have no Wi-Fi connection for 2 minutes go to low power instead of waiting for `online_timeout`.

- One firmware: `ltc-node-lowpower.yaml` and `ltc-node-online.yaml` are removed. Their behavior is the new per-node option `power_mode` (`hybrid` default, `low_power`: no online phase, `always_online`: never low power), a "Power Mode" select in Home Assistant replacing the "Always Online" switch. `always_online: true` in YAML and an "Always Online" value saved by older firmware are converted automatically. API: `set_power_mode()` / `get_power_mode()`.
- Locked LED and battery voltage are component options now (`led_pin`, `battery_pin`, `battery_divider`, `battery_voltage`), the same on the native firmware. Replace the YAML `output:` + `locked: on_press` LED and the `adc` battery sensor with them (an `adc` sensor together with `battery_pin` is rejected).
- `components/ltc_gen/ltc_settings.h`: the full parameter table (types, ranges, scopes, text and JSON form), the source of the native settings file; key names equal the YAML options (checked in CI).
- Native firmware: settings file (JSON in NVS over the Kconfig defaults) and a USB-serial console (`show`, `get`, `set`, `save`, `export`, `import`, `reset`, `status`, `jam`, `sync`, `restart`).

- `ltc-node-lowpower.yaml` and `ltc-node-online.yaml` are deprecated (removed in the next release): use `ltc-node.yaml` with `online_timeout: 0s` or the Always Online switch. Model and role plan in docs/dev/models.md (receiver / base, one firmware, automatic time-source failover).
- Hybrid node: `always_online` option and "Always Online" switch (per node, saved, not synced, off by default): the node never goes to low power and stays connected to the hotspot, which also keeps an iPhone hotspot from hiding. "Enter Low Power" turns it off.
- Parameters decoupled from ESPHome: `components/ltc_gen/ltc_params.h` holds the option list, defaults, validation, name parsing, storage keys and record layouts and a small `Store` interface, with host tests (`test_params`, and a check that the list matches the YAML schema). The ESPHome component fills a `Config` and implements `Store` on its preferences; storage ids are unchanged, so saved settings and temperature models carry over. Groundwork for a native ESP-IDF firmware.
- Device layer split out of the ESPHome component: `components/ltc_gen/ltc_device.{h,cpp}` (RMT output, radio, real-time task, sync schedule, hybrid power, settings sync, temperature model) depends only on ESP-IDF; ESPHome-only pieces go through a small `Host` interface (wifi component, time component). `ltc_gen` is now a thin adapter (YAML, entities, preferences). No behavior change intended.
- Native ESP-IDF firmware in `firmware/idf/` (no ESPHome): Kconfig parameters, NVS storage, the same device layer; joins ESP-NOW settings sync with ESPHome nodes of the same `sync_group`. Built in CI (`idf-build`). Not tested on hardware yet.
- Local CI: `tools/local_ci.sh` (host tests, `esphome config` / `compile` of the CI matrix, native build) and a pre-push hook (`tools/install_hooks.sh`).
- Fix: `ltc_core.h` was missing `#include <algorithm>` (Apple clang refused it).
- Number entities for resync / online minutes: negative or huge values are clamped (0..24 h) instead of wrapping.
- Fix: the "Always online" line of the config dump was printed on non-hybrid nodes too.
- Removed `examples/hotspot-keeper.yaml` (not needed; keep the phone on the hotspot screen or keep one device connected).

## v0.3.0 (2026-12-06) — functional tests on hardware (LTC recording comparison still pending)

- Sync windows end early once they have enough samples: regular windows after
  12 samples (never before 1.5 s, so one settings broadcast is always heard),
  the first window after 20 samples over 8.5 s. Shorter first lock and less
  radio time per resync. Host test added.
- Fix (found in R3, hotspot variant): a hybrid node that went to low power kept
  filtering beacons by the BSSID learned while online; a phone hotspot that is
  switched off and on comes back with a new random BSSID, so the node never
  re-synced until it went online again. The BSSID is now forgotten after the
  first failed window (match by SSID again).
- Fix: "locked" (LED, HA) needed 60 frames within 100 us, but on hardware the
  frame-done time stamp scatters by ~120 us RMS, so it never locked. Now
  0.5 ms to lock, 2 ms to unlock (still far inside the 15 ms budget).
- `log_stats:` option: one INFO line with state, timecode, ppm, sync error,
  phase error, temperature and model on the serial log every N (ESPHome
  2026.10 no longer logs sensor values).
- Temperature model: the curve is held at the learned range (+2 °C) instead of extrapolating; intervals in which the smoothed die temperature moved more than 3 °C are not used for learning; the saved model now includes the range (preference v2, old saves are ignored and re-learned once); the 30-minute save logs why it was skipped. Host tests added; the 24 h simulation is unchanged.
- `test/hw/heat`: gentle radio heater and R4 test node (temperature model save / load).
- `test/hw/espnow_proto`: ESP-NOW audio protection sweep (codec-shaped streams, repeat / redundancy, injected random and burst loss, airtime and sync); suite 4 tests time-diverse redundancy against time-based bursts; protosum.py summarises the logs.
- `test/hw/codec_bench`: codec bench on the C3 (SBC, Opus, LC3, IMA-ADPCM: CPU, memory, frame size, waveform SNR, frame loss); `ltc_left` runs our own LTC through the codecs and checks every transition.
- First hardware tests (2026-12-06, two XIAO ESP32C3): hotspot sync and
  ESP-NOW sync work; ESP-NOW bandwidth baseline recorded. Functional tests,
  setup notes (the XIAO ESP32C3 needs its U.FL antenna) and results are
  collected in docs/dev/functional-tests.md; docs/dev/verify.md keeps the measuring
  methods.
- `test/hw/espnow_ts`: ESP-NOW timestamp check (two-step TX callback time vs hardware and software RX stamps under load).
- `test/hw/espnow_bench`: ESP-NOW broadcast bandwidth test (rates, payload
  sizes, paced streams, chip temperature); `tools/serial_log.py` records
  several boards' serial logs at once.
- Software-switchable output level: second resistor tap on `line_pin`
  (GPIO6 / D4), `output_level: mic | line`, "Output Level" select in HA.
  Per node, saved in flash, not synced. New divider values (220 k / 4.7 k /
  1 k, 22 nF), see docs/manual/hardware.md.
- Wiring diagrams drawn with schemdraw (`tools/draw_schematics.py`).
- Carrier PCB v0.4 (`hardware/pcb`, optional until functional tests):
  XIAO ESP32C3 soldered flat, output stage, mic pass-through, JST-PH battery +
  switch, battery and USB sensing, LED. The XIAO BAT+/BAT- pads are 1.0 mm
  plated through-holes soldered from the back; GND through-hole pads have
  thermal relief. JLCPCB Gerber/drill/BOM/CPL generated by script with
  clearance and connectivity checks.
- 3D-printable enclosure (`hardware/enclosure`, optional) with cold-shoe foot,
  exported as STEP / STL / 3MF.
- Templates: LED on GPIO20, battery voltage on GPIO3, USB sense on GPIO10.
- Hybrid node: the hotspot name learned while online is saved in flash; a node
  that does not know any hotspot name goes online first even with
  `online_timeout: 0s` (previously it could never sync).
- Hybrid node: entering low power before the 1/5/15-minute calibration windows
  have run no longer cancels them.
- Core: sync-window schedule moved into `ltc_core::NodeSchedule` with host
  tests; new tests for BeaconPairer, SyncClock re-anchoring after a jump,
  ESP-NOW frame edge cases and settings validation; the 24 h simulation now
  also asserts the calibrate-once scenarios (B2 < 7.5 ms, B3 < 1 ms).
- Schema: `start_timecode` checked against the fps (and drop-frame labels);
  `time_id` only accepted on `role: master`.
- CI / release: libltc pinned to v1.3.2; the Release workflow checks that the
  YAML `project_version`, the CHANGELOG section and the ESPHome version match,
  runs the host tests first, and uses only the tag's CHANGELOG section as notes.
- Online edition and `ltc-master-wifi`: `api` / `wifi` `reboot_timeout: 0s`
  (ESPHome's default 15-minute reboot would interrupt LTC on set); the
  schema now requires it for every `ltc_gen` configuration with `wifi:`.
- Synced settings, the output level and the learned hotspot name are written
  to flash immediately instead of within `flash_write_interval`.
- Docs: functional-test steps per item and zero-component dev wiring
  (docs/dev/verify.md), design notes for a planned audio reference mode
  (docs/dev/audio-reference.md), white-background wiring diagrams.

## v0.2.0 (2026-11-16) — first test release, NOT yet verified on hardware

Firmware (Seeed XIAO ESP32C3):

- `ltc-node` — hybrid (default): online 30 min after power-on (Home Assistant,
  web UI, OTA; Wi-Fi set up via improv / captive portal), then low power.
  Generic binary: works with any phone hotspot.
- `ltc-node-lowpower` — no Wi-Fi at all. The hotspot name is baked in
  (`My iPhone` in the prebuilt binary): rebuild with your own `hotspot_ssid`,
  or use `ltc-node` and let it learn the hotspot.
- `ltc-node-online` — always online.

Features:

- SMPTE LTC 24 / 25 / 29.97 DF / 30 via RMT (bit-exact with libltc)
- Timing from phone-hotspot beacon TSF (passive, receive-only) or ESP-NOW master
- Duty-cycled sync, temperature-compensated free-run, model saved to flash
- ESP-NOW settings sync: fps / jam / resync interval / online time
- `tools/ltc_compare.py` to measure two nodes from one stereo recording

Flash: factory `.bin` with <https://web.esphome.io>, later updates with the
`.ota.bin` (hybrid / online editions) from the ESPHome dashboard or web UI.
