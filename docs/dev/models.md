# Models and roles

> Naming and division of labor settled on 2026-12-07. There are only two kinds of hardware and one firmware; everything else is configuration. See the end of the file for implementation status.

## Hardware

| Model | What it is | Made of |
|---|---|---|
| **Receiver** | Mounted on each camera / recorder, outputs LTC (reference audio later) | XIAO ESP32C3 + U.FL antenna + carrier board: LTC output (mic / line), microphone passthrough, battery, LED, USB and battery detection; the passive parts for the reference audio (R channel, 6 parts) have footprints on the v0.5 PCB but are **not fitted** (fit them to use audio), see #24 |
| **Base** | Placed at the center of the venue, broadcasts the time (reference audio later); permanently powered | Time broadcast only: any ESP32, no carrier board. Reference audio broadcast: XIAO ESP32C3 + line-in (I2S ADC module or S3 USB host, decided when audio is implemented) |

Only the receiver needs a PCB; all receivers use the same board.

## Firmware

**There is only one firmware**; configuration decides the role and behavior:

| Setting | Options | Description |
|---|---|---|
| Role (`role`) | `receiver` (default) / `base`; the old names `node` / `master` still work | See "Where the time comes from" below. Per unit, not synced; the "Role" drop-down in HA; the YAML value is the default for the first boot; a change is stored in this unit's flash and applied by an automatic reboot after 1 second |
| Time source (`source`, receivers only) | `ap` (default) / `auto` (AP first, base when there is no AP; not yet tested on hardware, so the default is still `ap`). Merged in #56: `espnow` → `auto`, `wifi` → `ap` + `power_mode: always_online` (old values accepted) | Per unit, not synced; the "Time Source" drop-down in HA (hidden on a base; `source:` on a base is rejected in YAML); a change also reboots to apply |
| Power (`power_mode`) | `hybrid` (default: online for N minutes after boot, then low power, default 30 min) / `always_online` (always online) / `low_power` (never online) | Replaces the old hybrid, online and low-power-only versions; per unit, not synced, the "Power Mode" drop-down in HA |
| Output level | mic / line | Per unit, not synced |
| fps, sync interval, online time | — | Synced across the group (settings sync is always on, #56) |
| Fixed (#56) | — | Settings sync always on; temperature model always saved; temperature compensation automatic by chip; native build: `online_idle_timeout` off. The old keys are accepted with a warning |
| Reference audio | on / off, output mode 1 / 2, which track to play | To be implemented later |

## Where the time comes from; two ways to use it

User-facing behavior of `source: auto` and the base, and the phone / base usage modes: [manual/usage.md](../manual/usage.md#where-the-time-comes-from-auto-and-the-base). Hardware test: items 14–16 (#4).

## Mapping to existing files (transition)

| Now | Later |
|---|---|
| `ltc-node.yaml` | The only product YAML (default `power_mode: hybrid`); later the receiver / base are switched by configuration |
| `ltc-node-lowpower.yaml` (low-power-only version) | Removed (2026-12-07); use `power_mode: low_power` |
| `ltc-node-online.yaml` (online version) | Removed (2026-12-07); use `power_mode: always_online` (the old file used `source: wifi`, which is now the same thing, #56) |
| `examples/ltc-node-espnow.yaml` | Removed (2026-12-07); use Time Source `auto` in `ltc-node.yaml` (formerly `espnow`, merged into `auto` in #56) |
| `examples/ltc-master-wifi.yaml` | Removed (2026-12-07); use Role `base` in `ltc-node.yaml` (`time_id: sntp_time`; once SNTP has the time, the timecode is anchored to the local time of day) |
| `examples/ltc-master.yaml` | Removed (2026-12-21, #57); a base without an AP name and with `channel:` set runs its own radio on it 30 s after boot, and the classic ESP32 is the build target `esp32-base` of `ltc-node.yaml` (`tools/esphome_target.py`: board `esp32dev`, pins from `boards/esp32dev-bare.json`, role base, channel 1) |

The old YAML files are deleted and are not kept.

## Two firmwares

The same repo has two firmware builds, separated by folder, not by branch:

- ESPHome build: the root YAML (board targets: `tools/esphome_target.py`, built by CI) and `examples/secrets.example.yaml`, with the component in `components/ltc_gen/`.
- Native ESP-IDF build: `firmware/idf/`, no ESPHome, configuration through Kconfig (see the README in that folder; currently a skeleton).

The shared core (`ltc_core.h`, `ltc_params.h`, and later the device layer) stays in `components/ltc_gen/`,
because ESPHome fetches the external component from there; the native build references it by relative path and does not copy it.
Both firmwares use the same sync group hash and ESP-NOW packets, so they interoperate in the same group.

## Releases

- **Firmware is split by chip**: features, roles, power modes and pins are all configuration, so firmware files depend only on the chip. Each `v*` tag's Release attaches `ltc-node-<platform>-<chip>-<tag>` files (platform: `esphome`, `idf`), plus two ESP Web Tools manifests. Currently only `esp32c3`; S3, classic ESP32 and others are added when there is hardware, and adding a chip takes one line in each of the two matrices in `release.yml` (the manifest and the Release notes follow automatically).
- **Hardware is released separately**: PCB and enclosure use `hw-*` tags (for example `hw-carrier-v0.5`); run *Actions → Hardware release* by hand, which attaches `<tag>-pcb.zip` and `<tag>-enclosure.zip`, and the notes give the matching board profile and the minimum firmware version.
- **Board profiles connect the two**: the JSON files in [`boards/`](../../boards/README.md) are partial profiles of the pins and on-board features. A hardware revision (pin change) adds a new profile and does not need a firmware rebuild.
- **Files, flashing and updating** (user-facing): see [manual/flashing.md](../manual/flashing.md).
- **Pins use board profiles**: the JSON in [`boards/`](../../boards/README.md) holds only pins and on-board features (`pin`, `line_pin`, `pps_pin`, `led_pin`, `battery_pin`, `battery_divider`); the native build loads them with `import`, the ESPHome build changes the substitutions of `ltc-node.yaml`. The default is the carrier board.
- Release steps: for firmware see CLAUDE.md (update `project_version`, check that the milestone named like the tag holds the closed issues, then run *Actions → Release*; the notes are generated from that milestone); for hardware see above.

## Implementation status

- [x] Removed the AP keeper (2026-12-07).
- [x] Always Online setting and switch (2026-12-07, `1a8ff3b`); later changed to `power_mode` (see below).
- [x] Step 1: the low-power-only and online versions merged in (as configuration; the two old YAML files deleted) (2026-12-07, `17f75fb`).
- [x] Power mode `power_mode` (hybrid / low_power / always_online, stored per unit in flash, changeable at any time; HA's "Power Mode" replaces the "Always Online" switch); the lock LED (`led_pin`) and battery voltage (`battery_pin` / `battery_voltage`) moved into the component and shared with the native firmware (2026-12-07; not yet verified on hardware). The parameter table is in `ltc_settings.h`.
- [x] Role and time source changed to per-unit run-time settings (`role`: receiver / base; `source`: AP / espnow / wifi; "Role" and "Time Source" in HA; a change is stored in flash and applied by a reboot after 1 second); an ESP-NOW receiver has the same `power_mode` as an AP receiver (while online it listens for the base on the AP channel, in low power it uses its own radio); a hybrid unit that is online but cannot connect to Wi-Fi for 2 minutes enters low power to sync; `time_id` is not limited by role; removed `examples/ltc-node-espnow.yaml` and `examples/ltc-master-wifi.yaml` (2026-12-07; not yet verified on hardware).
- [x] Step 2 (2026-12-07; compiled, not yet verified on hardware): receiver `source: auto` (listens for AP and base in the same window, AP first, no channel change when there is no AP, scans for the AP every 6th window while following the base); the base follows the AP and broadcasts with the AP time (acts as its own clock when there is no AP, using the last AP channel / `channel:` / 1); the base takes part in settings sync on the AP timeline (fps is kept); an ESPHome base turns off the Wi-Fi component after 30 seconds without Wi-Fi and looks for the AP every 60 seconds.
- [x] Mode reductions from the inventory (#47 / #56; compiled, not yet verified on hardware): `source: wifi` merged into `ap` + `always_online`, `source: espnow` into `auto` (old values accepted, saved values migrated at boot); settings sync always on; `source` rejected / hidden on a base; temperature model always saved; temperature compensation automatic by chip; native `online_idle_timeout` off.
- [ ] Hardware test of step 2: turn off the AP → receivers switch to following the base (one jump) → AP returns and they switch back; a base with no AP acts as the clock, and when an AP appears the whole group jumps once; after the AP disappears the base keeps using the timeline.
- [x] Step 2: merged `examples/ltc-master.yaml` into `ltc-node.yaml` (2026-12-21, #57): a hosted base without an AP name falls back to its own radio when `channel:` is set, the classic ESP32 is a build target (CI only, no release file until there is hardware).
- [x] When the AP restarts (TSF resets to zero) the timecode continues (#11): every node (receivers and a base on the AP timeline) moves the group's origin by the TSF step it measured, spread through settings sync; not yet tested on hardware.
