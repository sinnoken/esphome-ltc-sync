# Models and roles

> Naming and division of labor settled on 2026-12-07. There are only two kinds of hardware and one firmware; everything else is configuration. See the end of the file for implementation status.

## Hardware

| Model | What it is | Made of |
|---|---|---|
| **Receiver** | Mounted on each camera / recorder, outputs LTC (reference audio later) | XIAO ESP32C3 + U.FL antenna + carrier board: LTC output (mic / line), microphone passthrough, battery, LED, USB and battery detection; the 9 passive parts for reference audio are reserved and not soldered when not needed |
| **Base** | Placed at the center of the venue, broadcasts the time (reference audio later); permanently powered | Time broadcast only: any ESP32, no carrier board. Reference audio broadcast: XIAO ESP32C3 + line-in (I2S ADC module or S3 USB host, decided when audio is implemented) |

Only the receiver needs a PCB; all receivers use the same board.

## Firmware

**There is only one firmware**; configuration decides the role and behavior:

| Setting | Options | Description |
|---|---|---|
| Role (`role`) | `receiver` (default) / `base`; the old names `node` / `master` still work | See "Where the time comes from" below. Per unit, not synced; the "Role" drop-down in HA; the YAML value is the default for the first boot; a change is stored in this unit's flash and applied by an automatic reboot after 1 second |
| Time source (`source`, for receivers) | `hotspot` (default) / `espnow` (base) / `auto` (hotspot first, base when there is no hotspot; not yet tested on hardware, so the default is still `hotspot`) / `wifi` (any connected AP, for example a router) | Per unit, not synced; the "Time Source" drop-down in HA; a change also reboots to apply |
| Power (`power_mode`) | `hybrid` (default: online for N minutes after boot, then low power, default 30 min) / `always_online` (always online) / `low_power` (never online) | Replaces the old hybrid, online and low-power-only versions; per unit, not synced, the "Power Mode" drop-down in HA |
| Output level | mic / line | Per unit, not synced |
| fps, sync interval, online time | — | Synced across the group |
| Reference audio | on / off, output mode 1 / 2, which track to play | To be implemented later |

## Where the time comes from (step 2, implemented and compiled, not yet tested on hardware)

> The behavior below is written into the code and compiles, but has **not been tested on hardware** (see items 14–16 in [functional-tests.md](functional-tests.md) for the test items). The receiver's `source: auto` is optional and the default is still `hotspot`; the default will not change until the hardware tests pass. An ESP-NOW receiver has `power_mode` just like a hotspot receiver: while online it listens for the base on the hotspot's channel; in low power it listens with its own radio (the channel learned while online, otherwise `channel:`, otherwise 1).

- **Receiver (`source: auto`)**: every sync window listens for both the phone hotspot's beacon (TSF) and the base's ESP-NOW broadcast.
  - If a hotspot beacon is received in the window, that window uses only the hotspot; the base is used only when there is no hotspot.
  - The timeline follows the source: hotspot → this group's synced settings (`start_timecode` / the synced start, fps); base → what the base broadcasts. Switching between the two makes the timecode jump once.
  - Channel when there is no hotspot: the channel of the last hotspot, otherwise `channel:`, otherwise 1. While following the base, it scans for the hotspot only every 6th sync window (one scan takes about 2 seconds).
  - If neither can be heard → it keeps running on the frequency and temperature compensation it has learned (existing behavior).
- **Base (`role: base`)**:
  - With a hotspot (ESPHome: Wi-Fi connected to the hotspot; or found by name with its own radio) → it disciplines its own clock to the hotspot's timeline (runs sync windows like a receiver, ESP-NOW broadcasts continue as usual) and broadcasts using the hotspot time; it remembers the hotspot name and channel. Receivers following the base and receivers following the hotspot are on the same timeline. On the hotspot timeline the base takes part in settings sync (an fps it changes is stored and synced, and Jam restarts the whole group); if `time_id` (SNTP) is set and the group has no start yet, it sets the start to the local time of day once.
  - Hotspot later disappears → free-run along the hotspot timeline, no timecode jump.
  - Never saw a hotspot after boot → it acts as its own clock (as before) and broadcasts on the last hotspot's channel (otherwise `channel:`, otherwise 1).
  - ESPHome base with no Wi-Fi connection for 30 seconds → turns off the Wi-Fi component (a scanning Wi-Fi keeps changing channels) and broadcasts with its own radio; after that it passively scans for the hotspot by name every 60 seconds (broadcast pauses for about 2 seconds). When found → ESPHome reconnects (Home Assistant comes back too); the native firmware follows the hotspot on its own radio.
  - The first switch from its own clock to the hotspot timeline: the base's LTC output pauses until the first sync window succeeds (about 12 seconds) and the whole group jumps once (there is only ever one timeline; confirmed by the user on 2026-12-07), and receivers re-pair automatically (new broadcast session).
  - With no hotspot name at all (not set and not learned) → it never scans and behaves as the original master (`examples/ltc-master.yaml` is exactly this now).
- Known limitation: when a receiver can hear the hotspot but the base cannot (and the base has never seen the hotspot since boot), the group is split into two timelines until the base finds the hotspot; place the base where it can receive the hotspot.

## Two ways to use it

- **Phone mode**: N receivers plus a phone with its hotspot on. An iPhone may shut down the hotspot when no device is connected: keep the phone on the hotspot screen, or set one receiver's Power Mode to `always_online`.
- **Base mode**: N receivers plus one base; with a phone hotspot the base is a backup, without a phone the base is the clock. For reference audio use a base with line-in.

## Mapping to existing files (transition)

| Now | Later |
|---|---|
| `ltc-node.yaml` | The only product YAML (default `power_mode: hybrid`); later the receiver / base are switched by configuration |
| `ltc-node-lowpower.yaml` (low-power-only version) | Removed (2026-12-07); use `power_mode: low_power` |
| `ltc-node-online.yaml` (online version) | Removed (2026-12-07); use `power_mode: always_online` (the old file used `source: wifi`; the effect is the same when connected to a phone hotspot) |
| `examples/ltc-node-espnow.yaml` | Removed (2026-12-07); use Time Source `espnow` in `ltc-node.yaml` |
| `examples/ltc-master-wifi.yaml` | Removed (2026-12-07); use Role `base` in `ltc-node.yaml` (`time_id: sntp_time`; once SNTP has the time, the timecode is anchored to the local time of day) |
| `examples/ltc-master.yaml` | Kept for now: a base with no hotspot and a fixed channel (original ESP32, no `wifi:`). Kept as an example until the hardware tests pass, then merged into `ltc-node.yaml` |

The old YAML files are deleted and are not kept.

## Two firmwares

The same repo has two firmware builds, separated by folder, not by branch:

- ESPHome build: the root YAML and `examples/` (currently only `ltc-master.yaml` and `secrets.example.yaml`), with the component in `components/ltc_gen/`.
- Native ESP-IDF build: `firmware/idf/`, no ESPHome, configuration through Kconfig (see the README in that folder; currently a skeleton).

The shared core (`ltc_core.h`, `ltc_params.h`, and later the device layer) stays in `components/ltc_gen/`,
because ESPHome fetches the external component from there; the native build references it by relative path and does not copy it.
Both firmwares use the same sync group hash and ESP-NOW packets, so they interoperate in the same group.

## Releases

- **Firmware is split by chip**: features, roles, power modes and pins are all configuration, so firmware files depend only on the chip. Each `v*` tag's Release attaches `ltc-node-<platform>-<chip>-<tag>` files (platform: `esphome`, `idf`), plus two ESP Web Tools manifests. Currently only `esp32c3`; S3, classic ESP32 and others are added when there is hardware, and adding a chip takes one line in each of the two matrices in `release.yml` (the manifest and the Release notes follow automatically).
- **Hardware is released separately**: PCB and enclosure use `hw-*` tags (for example `hw-carrier-v0.4`); run *Actions → Hardware release* by hand, which attaches `<tag>-pcb.zip` and `<tag>-enclosure.zip`, and the notes give the matching board profile and the minimum firmware version.
- **Board profiles connect the two**: the JSON files in [`boards/`](../boards/README.md) are partial profiles of the pins and on-board features. A hardware revision (pin change) adds a new profile and does not need a firmware rebuild.
- Release steps: for firmware see CLAUDE.md (update `project_version` and CHANGELOG, then run *Actions → Release*); for hardware see above.

## Implementation status

- [x] Removed the hotspot keeper (2026-12-07).
- [x] Always Online setting and switch (2026-12-07, `1a8ff3b`); later changed to `power_mode` (see below).
- [x] Step 1: the low-power-only and online versions merged in (as configuration; the two old YAML files deleted) (2026-12-07, `17f75fb`).
- [x] Power mode `power_mode` (hybrid / low_power / always_online, stored per unit in flash, changeable at any time; HA's "Power Mode" replaces the "Always Online" switch); the lock LED (`led_pin`) and battery voltage (`battery_pin` / `battery_voltage`) moved into the component and shared with the native firmware (2026-12-07; not yet verified on hardware). The parameter table is in `ltc_settings.h`.
- [x] Role and time source changed to per-unit run-time settings (`role`: receiver / base; `source`: hotspot / espnow / wifi; "Role" and "Time Source" in HA; a change is stored in flash and applied by a reboot after 1 second); an ESP-NOW receiver has the same `power_mode` as a hotspot receiver (while online it listens for the base on the hotspot channel, in low power it uses its own radio); a hybrid unit that is online but cannot connect to Wi-Fi for 2 minutes enters low power to sync; `time_id` is not limited by role; removed `examples/ltc-node-espnow.yaml` and `examples/ltc-master-wifi.yaml` (2026-12-07; not yet verified on hardware).
- [x] Step 2 (2026-12-07; compiled, not yet verified on hardware): receiver `source: auto` (listens for hotspot and base in the same window, hotspot first, no channel change when there is no hotspot, scans for the hotspot every 6th window while following the base); the base follows the hotspot and broadcasts with the hotspot time (acts as its own clock when there is no hotspot, using the last hotspot channel / `channel:` / 1); the base takes part in settings sync on the hotspot timeline (fps is kept); an ESPHome base turns off the Wi-Fi component after 30 seconds without Wi-Fi and looks for the hotspot every 60 seconds.
- [ ] Hardware test of step 2: turn off the hotspot → receivers switch to following the base (one jump) → hotspot returns and they switch back; a base with no hotspot acts as the clock, and when a hotspot appears the whole group jumps once; after the hotspot disappears the base keeps using the timeline.
- [ ] Step 2: merge `examples/ltc-master.yaml` into `ltc-node.yaml` (after the hardware tests pass; kept as an example for now).
- [ ] Open: when the hotspot restarts (TSF resets to zero), should the base keep the original timeline so the timecode does not jump (this might also solve "a hotspot restart makes the timecode jump").
