# Status

What is verified on hardware, per feature. Tasks and plans are GitHub issues by milestone (`gh issue list --milestone v0.5.0`); results of a hardware test go into the issue and `local/test-results/<date>.md`, and the matching row here is updated.

Rules: ✅ only from data or logs the user provides; simulation or a passing build does not count. Items that are not tested separately (decision 2026-12-21) stay ⬜ and are observed in use.

## Current version

- **v0.5.0-rc1**: pre-release for the bare-XIAO hardware tests (#4), 2026-12-21. Contains the device-layer refactor (#50), mode reductions (#56), packet format v2 (#2), timecode continuity across an AP restart (#11), the review fixes (#59), channel search (#17) and `source: auto` as default (#10). Boot smoke check passed on two bare XIAO ESP32C3 (2026-12-21, #4): initial sync 21 s, locked, no error log; the rest of #4 is pending. v0.5.0 follows once #4 passes.
- **v0.4.0**: released (2026-12-07 02:53 UTC, stable, Latest; the Release workflow ran successfully for the first time with the new layout, with four C3 firmware files (ESPHome factory / ota, native merged / app) and two manifests). The refactoring in this version has not had a boot smoke check yet, and the new features (auto, base auto-switch) have not been measured. Previous version v0.3.0 (2026-12-06).
- GitHub CI: all passing (host tests + full build of all YAMLs, ESP-IDF 5.5.6 / ESPHome 2026.10.2, versions pinned). CI runs only when code or YAML changes.
- On hardware: functional tests 2 and 5, R1–R5, and A1–A4 passed (see `local/test-results/2026-12-06.md` (local only, not in the repo)); 1, 3, 4 (need a recorder) and 7, 8 (need analog circuit) are pending.

## Feature status

Implementation, builds (CI / local Mac), and host tests are all ✅ unless noted in parentheses (local CI `tools/local_ci.sh` has also been run). A ✅ in the on-hardware column comes only from user data; ⬜ means not verified.

| Feature | On hardware |
|---|---|
| LTC encoding 24 / 25 / 29.97DF / 30 (RMT output; bit-exact with libltc) | ⬜ |
| AP beacon TSF sync (passive, receive only; the 24 h simulation does not cover TSF capture and the scheduling glue) | ✅ item 2: locked in about 29 s; R3: recovers after AP outage |
| Low-power schedule (12 s at boot + 1/5/15 min calibration + periodic sync) | ✅ R1, R4, item 5 log shows the 1, 5, 15 min calibration windows |
| Temperature compensation + curve saved to flash (simulation uses an assumed curve) | ✅ R4: learned, saved, same coefficients read back after reboot |
| Hybrid: online 30 min / 2 min after a settings change → low power; USB / charging / OTA stay online (the switch itself is not covered by host tests) | Partial: entering low power seen (item 5, R3); return to online on USB / charging pending item 4 |
| ESP-NOW settings sync (fps / jam / sync interval / online time) | ✅ item 5: fps reached a low-power node, read back after reboot |
| ESP-NOW base mode (`time_id` as time of day) | ✅ R1 (`time_id` not tested) |
| Hybrid Always Online; option `power_mode` (hybrid / low_power / always_online, replaces the two old YAMLs) | ⬜ not tested separately, observed in use |
| `log_stats` status line | ⬜ not tested separately, observed in use (already in use) |
| Sync window ends early | Partial: boot to lock 29.3 → 26 s; regular windows not tested separately, observed in use |
| Lock threshold 0.5 ms lock / 2 ms lose lock | ✅ after the fix, the AP build in R3 re-locked |
| Refactor: parameter interface (`ltc_params.h`) and device layer (`ltc_device`) decoupled from ESPHome; LED / battery moved into the component | ⬜ behavior should be unchanged and reuse existing saved data; pending flash check |
| Native ESP-IDF firmware (../../`firmware/idf`, Kconfig, NVS, JSON config, USB serial commands) | ⬜ |
| Per-chip release files, ESP Web Tools manifests, `boards/`, independent hardware releases (`hw-*`); v0.4.0 Release succeeded | Browser / web flashing needs GitHub Pages (Pages workflow not run); Hardware release never run |
| Low-battery protection, LED blink, go offline early when nobody is connected, time of day as timecode (`time_of_day`) | ⬜ low-battery cutoff: H1 (#13); LED, offline when unused, time of day: not tested separately, observed in use |
| Roles receiver / base, time sources ap / auto as per-node runtime options (espnow / wifi merged in #56: espnow = auto, wifi = ap + always_online); ESP-NOW (auto) receivers also have online / low power; online that cannot reach Wi-Fi for 2 minutes goes to low power | ⬜ not tested separately, observed in use (role / source switching itself is exercised by F1) |
| Receiver `source: auto` (listens to AP and base in the same window, AP first; default is still AP); base auto-switch (follow and relay the AP if there is one, otherwise be the clock itself) | ⬜ F1 items 14–16 (#4) |
| Audio reference track step 1: host-side `audio_core.h` (`test_audio`: phase converges within 1 sample, redundancy recovers 97 % at 5 % packet loss) | — step 2 puts it on the device |
| Audio reference track step 2: firmware (option `audio`; base sends an SBC test signal, receiver outputs PDM on GPIO7) | ⬜ AU1–AU4 |
| mic / line software switch; `tools/ltc_compare.py` | ⬜ |
| Carrier board PCB Rev A (JLCPCB files, optional) / 3D-printed enclosure (optional) | ⬜ not prototyped / not test printed |

## Test baseline (main-line LTC, tentative)

The equivalence between LT-1 – LT-12 and the 4 h recording has moved to [accuracy.md](accuracy.md#test-baselines-main-line-ltc-provisional).
