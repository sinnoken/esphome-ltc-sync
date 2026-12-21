# esphome-ltc-sync: maintenance notes for Claude

ESPHome external component (`components/ltc_gen`): an ESP32 generates SMPTE LTC, and several nodes stay in sync using the TSF of a phone hotspot's beacons (or an ESP-NOW master). The user communicates in Traditional Chinese.

## Language

- Reply to the user in Traditional Chinese.
- Everything written into the repo is English: code comments, all Markdown files, commit messages. **Exception: `README.zh-TW.md` is the Traditional Chinese version of the root `README.md` (which is English); keep the two in sync when either changes.**
- Runtime strings shown to the user (e.g. prompts and reports printed by `tools/hwtest.py`) may stay Chinese; do not change them unless asked.

## Terminology

- **AP**: any Wi-Fi access point whose beacons carry the TSF used as the time reference. A phone hotspot is one kind of AP, a router another; write "phone hotspot" only where the phone itself matters. Each AP has its own independent TSF, so a group must use one AP.
- **base** / **receiver**: the two roles (code: `Role::BASE` / `Role::RECEIVER`).
- **online**: connected to the AP (the online phase of hybrid power mode).

## Goal and principles

- **The only hard target**: over 24 hours, timecode error between nodes ≤ 15 ms (worst case is two nodes drifting in opposite directions, so each gets about 7.5 ms).
- **Everything else favors low power**: sync interval, window length, CPU frequency, online time, LED, log level. Tune toward lower power as long as measurements still hold 15 ms.
- **Eliminate drift at the lowest layer**: only `SyncClock` (offset, rate, temperature) makes timing decisions; the waveform engine only converts common time to RMT ticks; LTC encoding, output level, ESPHome and settings sync only convert and must not affect timing.
- **Time source**: phone-hotspot beacon TSF first, a normal Wi-Fi AP second, ESP-NOW base as backup. No GPS.
- **Fixes before additions.** No feature freeze during hardware verification (dropped 2026-12-21): nothing since v0.3.0 has been on hardware, so changes go in before the test round, and especially packet-format changes so the tests run once.
- **Only risky items get a dedicated hardware test**; bare-XIAO tests come before carrier-board tests.
- **Do physical measurements together** (current, noise floor, crosstalk, levels) once firmware and circuit are stable, not piecemeal.

## Before starting work

1. See what is open: `gh issue list --milestone v0.5.0` (and `hw-carrier-revA`, `Later`); what is verified on hardware: `docs/dev/status.md`.
2. Before changing related behavior, check `docs/dev/decisions.md` (design decisions). Do not overturn a decision there unless the user explicitly asks; to change one, add a new row to that table with the decision and the reason.

## Issues and milestones

- Work is tracked as GitHub issues grouped by milestone: `v0.5.0`, `hw-carrier-revA` (hardware track), `Later` (not scheduled: needs hardware, data or a decision first; planned work always goes into a versioned milestone). Labels: `hw-test` (needs a run on real hardware by the user), `needs-decision` (waiting for the user), `audio`, `hardware`, plus the GitHub defaults. List with `gh issue list --milestone <name>`.
- Before starting a task, find or open its issue. Commits reference it (`Refs #n`, or `Fixes #n` when the commit completes it).
- Results, measured data summaries, blockers and decisions go into an issue comment (English); raw data still goes into `local/test-results/<date>.md`, and the matching row of `docs/dev/status.md` is updated. The repo is public: never post credentials, hotspot names or anything from `local/`.
- Hardware tests: all bare-XIAO tests are one issue (#4), all carrier-board tests another (#13), as checklists. A problem found by a test gets its own `bug` issue (a sub-issue of the release issue, linking the test issue); the test issue only records results.
- Use **sub-issues** for breakdowns (`gh api -X POST repos/sinnoken/esphome-ltc-sync/issues/<parent>/sub_issues -F sub_issue_id=<database id of the child>`): implementation issues under the decision or parent issue, refactor steps under the refactor parent, and every release blocker under the release issue (#12 for v0.5.0).
- **Release issues are the parents of bugs and reviews** (user, 2026-12-21): every bug (also one found by a hardware test — link the test issue in its body) and every review finding issue is a sub-issue of the release issue of its milestone: #12 for v0.5.0, #60 ("Release hw-carrier-revA") for the hardware track.
- **New features: open their issues in one go** (one batch, each with a milestone), not piecemeal while working.
- **Other suggestions, discussions and miscellany** go into issues in `Later` too (label `discussion` for open questions, `internal` for cleanup), not only into the conversation.
- Subagents get the issue number in their brief, read the issue first, and report back as an issue comment as well. Only the lead session closes issues, after checking the work.
- Decisions (`needs-decision`): ask the user with the AskUserQuestion dialog, options with trade-offs, recommended option first. Only when the user asks for it, a Fable advisor subagent prepares the options and recommendation first (reading the issue, the relevant code and data, and `docs/dev/decisions.md`), and the lead checks it before asking. The decision is written into the issue (and a row in `docs/dev/decisions.md` if it is a design decision); only then is the issue closed or moved.

## Keeping progress up to date

- There is no PROGRESS.md (removed 2026-12-21): tasks, plans and results live in GitHub issues. Whenever work produces a result (feature done, test passed or failed, user reports measured data, a decision changes): comment on / close the issue, update the row in `docs/dev/status.md`, decisions go into `docs/dev/decisions.md`, raw hardware-test data into `local/test-results/<date>.md` (one file per day).
- Hardware status may be marked ✅ only from data or logs the user provides; otherwise it stays ⬜. Simulation or a passing build is not hardware verification.
- There is no CHANGELOG.md (removed 2026-12-21): release notes are generated from the closed issues of the milestone named like the tag. Give user-visible changes an issue with a title a user understands. On release, update `project_version` in the root `ltc-node.yaml`, `PROJECT_VER` in `firmware/idf/CMakeLists.txt`, and the current version in `docs/dev/status.md`.

## Layout

- `components/ltc_gen/ltc_core.h`: core without ESP-IDF dependencies (LTC encoding, SyncClock, temperature model, phase control, ESP-NOW packets); testable on a PC
- `components/ltc_gen/ltc_device.h` + `ltc_device*.cpp`: device layer that depends only on ESP-IDF, split by function: `ltc_device.cpp` (start, real-time task, RMT output, loop), `_radio` (radio executor: the only place that turns the radio / capture / ESP-NOW / host Wi-Fi on or off or changes the channel (`radio_enter_()` for the `RadioState` owner), beacon capture, ESP-NOW tx/rx, audio glue), `_window` (sync windows), `_power` (hybrid online / low power), `_base` (base manager, probes, background measurement of the AP), `_sched` (timebase and runtime API: Jam, fps, role / source / audio, the base's own clock / AP timeline), `_settings` (settings sync), `_status` (status, temperature model save, LED, battery); shared constants in `ltc_device_priv.h`; the scheduler's decisions (no ESP-IDF, host-testable) in `ltc_sched.h`. A new .cpp must also be added to SRCS in `firmware/idf/main/CMakeLists.txt`. Shared by the ESPHome and native builds. Anything supplied from outside goes through `Host` (Wi-Fi component on/off, connection state, whether system time is valid); storage goes through `ltc_params::Store`; logging through `ltc_log.h` (ESPHome's log inside ESPHome)
- `components/ltc_gen/ltc_gen.{h,cpp}`: ESPHome adapter (YAML setters, HA entities, wifi / time components, preferences-backed Store, lambda API forwarding)
- `components/ltc_gen/ltc_params.h`: parameter definitions, defaults, validation, storage keys and the Store interface (no ESPHome dependency; shared with the native ESP-IDF firmware)
- `components/ltc_gen/audio_core.h`: host-side core of the audio reference track (packets, timeline, jitter buffer, loss concealment, resampling, playout phase control, test signal, DAC clock estimate); no ESP-IDF dependency; tested by `test/test_audio.cpp`
- `components/ltc_gen/ltc_audio.{h,cpp}`: device side of the audio reference track (ESP-IDF + esp_audio_codec SBC): the base sends a test signal, the receiver decodes and plays it through I2S PDM (GPIO7); shared by both firmwares; option `audio: off / on`
- `components/ltc_gen/__init__.py`: YAML schema and validation
- Root `ltc-node.yaml`: the only product YAML; role (receiver / base), time source (ap / auto, receivers only; espnow / wifi are old aliases) and power mode (hybrid / low_power / always_online) are per-node settings, not separate files. Model plan in `docs/dev/models.md`
- `examples/`: `secrets.example.yaml` only. The ESP-NOW receiver and every base (also the classic ESP32 base without an AP, formerly `ltc-master.yaml`) are part of `ltc-node.yaml`; board targets (board, pins from `boards/*.json`, role) are built with `tools/esphome_target.py <target>` (CI matrix `target:`)
- `test/`: host tests (`test_core.cpp`, `test_decode.cpp`, `test_sim.cpp`, `test_params.cpp`, `test_audio.cpp`, `gen_wav.cpp`)
- `test/hw/`: standalone YAML and tools for hardware tests and benchmarks (`codec_bench`, `espnow_bench`, `espnow_proto`, `espnow_ts`, `heat`); not in the CI YAML matrix
- `firmware/idf/`: native ESP-IDF firmware (no ESPHome); uses the core headers of `components/ltc_gen` by relative path; wired to the device layer `ltc_device`, parameters from Kconfig; not yet verified on hardware
- `tools/`: `ltc_compare.py` (compare two nodes recorded as stereo), `serial_log.py` (record several serial ports at once), `setup_env.sh` / `env.sh` (create and activate a local ESPHome environment in `.tools/` inside the repo), `draw_schematics.py` (wiring diagrams in `docs/img`), `local_ci.sh` / `install_hooks.sh` (local CI, run by a pre-push hook)
- `boards/`: board profiles (pins and on-board features only, i.e. the BOARD scope of the settings); the native build applies them with `import`; `tools/check_boards.py` checks the format and that the pins in `ltc-node.yaml` match the carrier-board profile. When changing default pins in `ltc-node.yaml` or Kconfig, update `boards/` too
- `hardware/`: generator scripts and outputs for the carrier-board PCB (`pcb/`) and the 3D-printed enclosure (`enclosure/`); see `hardware/README.md`. `*/out/` is generated output: don't read it
- `docs/manual/` (**user manual**: how to wire, configure and use it): `usage.md` (modes, roles, behavior), `config-reference.md` (every YAML option, lambda API), `hardware.md` (wiring, battery, pins)
- `docs/dev/` (**developer docs**: design, tests, records): `models.md` (models, roles, implementation status), `architecture.md` (device layer: tasks, state diagrams, origin ownership, findings), `functional-tests.md`, `verify.md`, `accuracy.md` (incl. the LT-* baseline), `audio-reference.md`, `decisions.md` (design decisions), `investigations.md`, `power.md` (power estimates), `jlcpcb.md`, `development.md` (local CI, toolchain)
- `docs/img/`: images shared by both. Put new user-facing text in `docs/manual/`, everything else in `docs/dev/`; do not mix them
- `local/` (git-ignored, never pushed): private test YAMLs with hotspot credentials (`hwtest*.yaml`, `secrets.yaml`), raw serial logs, and the raw hardware-test records `local/test-results/<date>.md` (one file per day; summaries go into the GitHub issue). Ignored build caches (`.esphome/`, `.tools/`) are large: search with tools that respect `.gitignore`, not a bare `grep -r` / `find`

## Verification

```bash
cd test && make libltc && make test        # unit tests, libltc comparison, 24 h simulation, comparison tool
esphome -s ltc_source components config ltc-node.yaml   # root YAML with the local component
```

After changing C++ or YAML, push to `main` so GitHub Build compiles every YAML (the local environment may not reach the Espressif / PlatformIO registries). The pre-push hook runs `tools/local_ci.sh --changed` first. Check the result with `curl https://api.github.com/repos/sinnoken/esphome-ltc-sync/actions/runs?per_page=1`.

## CI

- Two GitHub workflows, build separated from CI. **No code change, no CI** (user, 2026-12-21): docs and the tools CI does not run (draw_schematics.py, release_notes.py, serial_log.py, local_ci.sh, setup scripts) trigger neither; `tools/hwtest.py` and `tools/hwtest_samples/` are part of CI (sample-log replay in `make test`, #59). When a tool becomes part of CI, add it to both trigger lists and to tools/local_ci.sh.
  - `ci.yml` (CI, fast): host tests (+ `check_boards.py`) and `esphome config` of every board target (no compile). Runs when `components/`, root YAML, `test/` (not `test/hw/`), `tools/check_boards.py` / `esphome_target.py` / `ltc_compare.py`, `firmware/`, `boards/` or `ci.yml` change; a `changes` job picks the jobs (`tools/`, `test/`, `firmware/` alone: host tests only).
  - `build.yml` (Build, slow): ESPHome compile (one per board target, `tools/esphome_target.py`) and the native ESP-IDF build (`idf-build`, `firmware/idf`). Runs when `components/`, root YAML, `firmware/`, `boards/`, `tools/esphome_target.py` or `build.yml` change.
- The pre-push hook (`tools/local_ci.sh --changed`) runs only fast checks (host tests + `esphome config`), never a compile; skipped for docs-only changes. Full local builds are manual: `tools/local_ci.sh --full`.
- Bundle related changes into one push; don't push many small changes in a row. Push one batch at a time; don't push again while a pre-push check or a previous push is still running.
- Build once per batch: agents do not compile per issue or per step; after a batch of issues is merged, build once (`tools/local_ci.sh --full`), push once, wait for CI and Build once.
- After every push that touches code, wait for the GitHub results of both CI and Build (the pre-push check does not compile) and report them; a failure gets fixed before anything else.
- The ESPHome version is pinned by `ESPHOME_VERSION` in `ci.yml` and `build.yml` (`IDF_VERSION` in `build.yml`; `release.yml` checks they match); upgrade deliberately and record it in `docs/dev/decisions.md`.

## Git

- Commit directly to `main` and push; commit messages in English.
- This environment cannot push tags. For a release, ask the user to run *Actions → Release → Run workflow* on GitHub (enter the tag); the workflow creates the tag and the Release and attaches the firmware (one file set per chip: `ltc-node-esphome-<chip>-<tag>.*`, `ltc-node-idf-<chip>-<tag>.bin`, plus the manifest for web flashing). Adding a chip = one line in each of the two matrices in `release.yml`.
- Hardware has its own release: *Actions → Hardware release*, tag `hw-…` (e.g. `hw-carrier-revA`), with PCB and enclosure files, noting the matching board profile and minimum firmware version.
