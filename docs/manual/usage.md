# Usage and behavior

Details moved out of the README: recommended modes, power modes, role and time source, state switching, time of day as timecode, battery protection and settings sync. Option names and defaults are in [config-reference.md](config-reference.md). Roles, `source: auto` and the base's AP backup are described in [models.md](#where-the-time-comes-from-auto-and-the-base).

## Terms

- **AP**: any Wi-Fi access point whose beacons carry the TSF used as the time reference. A phone hotspot is one kind of AP, a router another. Each AP has its own independent TSF, so a group must use one AP. Option `source: ap` (the old name `hotspot` and the YAML key `hotspot_ssid` still work; the new key is `ap_ssid`). <!-- compat-alias -->
- **base** / **receiver**: the two roles (`role: base` / `role: receiver`; the old names `master` / `node` still work). <!-- compat-alias -->
- **Time source** of a receiver: `ap` or `auto`. The old values still work (#56): `espnow` is now `auto`, `wifi` is now `ap` with `power_mode: always_online`. A base has no time source. <!-- compat-alias -->
- **online**: connected to the AP (the online phase of the hybrid power mode).

## Recommended modes

| Priority | Mode | Setting | One-day error (simulated) | Notes |
|---|---|---|---|---|
| **1 (first choice)** | **Phone hotspot on all day + periodic sync** | `source: ap`, `resync_interval: 10min` (default) | **about 0.14 ms** | Accuracy does not depend on how good the crystal is; only one more AP is needed, lowest cost |
| 2 | Calibrate once + temperature compensation | `resync_interval: 0s` | about 4 ms (simulated; real hardware may be worse) | The AP is needed only during the first 15 minutes after boot; mode 1 also falls back to this mode automatically when the AP drops out |
| 3 | ESP-NOW base | receivers `source: auto` (formerly `espnow`), another unit `role: base` | about 0.14 ms | For use without a phone; the base must be powered all the time. With an AP the base follows the AP automatically, without one it is its own clock (see [models.md](../dev/models.md); not yet tested on hardware). Without an AP name the base broadcasts on its own radio on `channel:` 30 s after boot; a classic ESP32 works as the base (build target `esp32-base` of `ltc-node.yaml`, [boards/README.md](../../boards/README.md#esphome-firmware)) |
| 4 | Always connected to an AP | `power_mode: always_online` (formerly `source: wifi`) | not simulated | Convenient (HA / OTA) but uses about 2 times the power or more; all nodes must connect to the same AP |

Notes for mode 1:

- Connect the phone to a power bank. Keeping the AP on all day clearly increases the phone's own power use.
- **The AP must not turn itself off or hide because nobody is connected**: on Android turn off "auto turn off AP"; an iPhone may hide the AP when no device is connected, so keep the phone on the Personal Hotspot screen, or set one node's Power Mode to `always_online` (preferably the one with external power); it stays connected to the AP and the phone will not hide it.
- An AP restart during a shoot is handled (#11, not yet tested on hardware): the TSF starts again at zero, and each node moves the group's start by the same step at its next sync window, so the timecode continues. Until a node has synced after the restart it is off by at most its own drift; avoid restarting the AP right before a take anyway.
- When the AP disappears for a while, the node keeps running on temperature compensation and retries every 60 seconds; it rejoins seamlessly when the AP returns, also when the AP was restarted meanwhile (#11).

The 24 h simulation results behind these numbers are in [accuracy.md](../dev/accuracy.md#24-hour-simulation-testtest_simcpp). The 15 ms per day target is met most reliably by mode 1 (periodic sync), because the error does not accumulate; the real effect of temperature compensation depends on the crystal and the temperature sensor, so measure it with `ltc_compare.py` (see [verify.md](../dev/verify.md)).

## Where the timecode comes from

Every Wi-Fi access point, a phone hotspot included, puts a **64-bit microsecond counter (TSF)** in each beacon it sends (about every 100 ms). It starts at 0 when the AP starts and only counts up; it is not a time of day. Wi-Fi uses it for its own power saving; this project borrows it. Nothing has to be installed on the phone.

Each receiver computes the timecode itself:

> timecode = `start_timecode` + TSF (converted to frames at the group's fps)

| AP on for | TSF | Timecode (`start_timecode` 00:00:00:00) |
|---|---|---|
| 0 | 0 | 00:00:00:00 |
| 30 min | 1,800,000,000 µs | 00:30:00:00 |
| 2 h 15 min | 8,100,000,000 µs | 02:15:00:00 |

- **No setup needed.** All receivers read the same counter, so they show the same timecode. Boot order does not matter: a receiver that starts later shows the same timecode after its first sync. There is no base among the receivers and no election; the AP is the only reference.
- **Any AP works.** A phone hotspot or a router both provide a TSF. A router is the steadier reference: its TSF does not reset when you turn something off, and SNTP (time of day) is available through it.
- **The whole group must connect to the same AP.** Each AP has its own independent TSF, so receivers on different APs show different timecodes. ESPHome fallback networks can switch the reference silently; the **Reference AP** entity (`reference_ap`, "SSID (BSSID)") shows which one is used, and the log warns "Reference AP changed" when it switches.
- The receivers do not listen all the time: after a sync they run on their own clock and correct it at the next sync window.
- **What the number means:** how long the AP has been on. For matching clips in post this is enough; the timecode only has to be the same on every camera and recorder.
- **When to set a start:**
  - **Jam Timecode** (button): "now = `start_timecode`", e.g. start at 01:00:00:00 before a shoot. Do it before recording; receivers in low power apply it at their next sync window (up to one sync interval). `start_timecode` is a group setting ("Start Timecode" in HA): set it on any online node, then press Jam.
  - **Time of day** (`time_of_day`, "Time of Day" switch): the timecode follows the time of day, UTC + the group's UTC offset (needs an online receiver or a base with SNTP; not yet tested on hardware). See [Time of day as timecode](#time-of-day-as-timecode-time_of_day).
  - Both are group settings, shared by [settings sync](#settings-sync-change-one-all-follow): the newest revision wins.
- **AP restart** (#11, not yet tested on hardware): the TSF starts again from 0. Each node sees the step at its next sync window and moves the group's start (origin) by the same amount, so the timecode **continues** instead of jumping back; the move is an ordinary synced change (log "AP restarted (TSF stepped -N ms): origin moved, timecode continues"), and one winning origin spreads to the group like any setting. A node that hears the moved origin before its own clock has seen the restart syncs at once (and its timecode is off until then, at most one window); it does not move it a second time ("the group's origin has already moved"). With `time_of_day` on, the time-of-day check still decides (the continued timecode is already the time of day, so it does not fire). Error per node: its free-run drift at that moment (< 1 ms), not accumulated.
- **Other access points** nearby are ignored: a receiver uses only the beacons of its own AP (by name). The TSF does not run out (64 bits of microseconds: about 580,000 years); the timecode itself wraps from 23:59:59 to 00:00:00 like any SMPTE timecode, on all receivers at once.
- **Base mode** (no phone): the base is the reference instead of the AP; see [Where the time comes from](#where-the-time-comes-from-auto-and-the-base).

## Configuration

The repo root has only one product YAML, `ltc-node.yaml`. Everything adjustable is gathered in `substitutions:` at the top, and all nodes share the same file (`name_add_mac_suffix: true`, the name gets a MAC suffix automatically). Power behavior is chosen with the power mode (`power_mode`); it is stored per unit in flash, not synced, and can be changed at any time with the "Power Mode" drop-down in HA (a configuration entity):

| Power mode (`power_mode`) | Behavior | Current (estimate) |
|---|---|---|
| `hybrid` (default) | Online for 30 minutes after boot (HA, web page, OTA), then switches to low power automatically; if no HA client connects within 5 minutes after boot it goes to low power early (`online_idle_timeout`) | Higher while online; about 16 mA in low power (the lock LED blinks by default, about 0.1 mA on average; steady on adds about 4 mA; [estimate](hardware.md#battery-estimates-measure-them-yourself)) |
| `low_power` | Does not go online after boot, always low power. Only goes online once to learn the AP name while it is still unknown; it also stays online while a computer USB is plugged in, the "charging" detect pin is high, or an OTA is in progress | about 16 mA (about 20 mA with the LED steady on; estimate) |
| `always_online` | Always online, never low power, stays connected to the AP so an iPhone does not hide it | about 2 times or more |

The old `ltc-node-lowpower.yaml` (low-power-only) and `ltc-node-online.yaml` (online) were removed (2026-12-07); use `power_mode: low_power` and `power_mode: always_online` instead. The old `source: wifi` (stay connected, follow the connected AP) is now exactly `source: ap` with `power_mode: always_online` (#56; the old value is still accepted and converted, with a notice in the log). Role and time source are now per-unit run-time settings (not synced):

| Setting | Options | HA entity |
|---|---|---|
| Role (`role`) | `receiver` (follows the time source, default) / `base` (the clock of this group, broadcasts over ESP-NOW); the old names `node` / `master` still work | Role |
| Time source (`source`, receivers only) | `auto` (default since #10: listens for the AP and the base in the same window, AP first; not yet tested on hardware) / `ap` (AP beacons only). Old values: `espnow` = `auto`, `wifi` = `ap` + `power_mode: always_online` | Time Source (not shown on a base) |

- Changing either one is stored in this unit's flash and **reboots automatically after 1 second** to apply (log: "Role: base (applied after restart)", "Time source: auto (applied after restart)"). Not synced; change each unit separately. A unit that saved `espnow` or `wifi` with an older firmware loads it as `auto`, or as `ap` with power mode `always_online` (log "Saved time source 'wifi' is now 'ap' with power mode always_online").
- The substitution `role` at the top of `ltc-node.yaml` is the default for the first boot. The time source has no substitution (a base must not have one): choose it in HA, or add `source: auto` under `ltc_gen:` for a receiver's first boot.
- **A base has no time source**: `source:` on a base is rejected by the config check, and the "Time Source" drop-down is not shown in Home Assistant on a base (decided at boot; changing the role restarts the unit). The native firmware ignores it with a warning.
- An ESP-NOW receiver is an `auto` receiver: it has `power_mode` just like an AP receiver; in low power it listens with its own radio, on the channel of the last AP, otherwise `channel:`, otherwise 1. So it does not need a separate YAML without `wifi:`.
- `source: auto` and the base's AP backup are implemented and compiled but **not yet tested on hardware** (test items 14, 15 and 16 in [functional-tests.md](../dev/functional-tests.md)). Their behavior is described below in [Where the time comes from](#where-the-time-comes-from-auto-and-the-base).
- Native firmware: `role` and `source` are values in the settings file (`set role base`, `save`, reboot); `set source auto` selects `auto`.

### Time of day as timecode (`time_of_day`)

`time_of_day` is a **group setting** (synced like the frame rate): the YAML option / `ltc-node.yaml` substitution `time_of_day` (default `false`; needs `time_id`) is only the first-boot default; at run time the "Time of Day" switch in HA (native console: `set time_of_day true`) turns it on or off for the whole group. While it is on, the timecode equals the time of day and resets to 00:00:00:00 every day. Implemented and compiled, **not yet tested on hardware**.

- **Time zone = the group's UTC offset** (`utc_offset`, default `+08:00`; "UTC Offset" select in HA; native `set utc_offset +08:00`): time of day = UTC from SNTP + this offset, computed by the component itself (ESPHome's `time: timezone` is not used for it). It is one value for the whole sync group (synced like the frame rate), so two anchoring nodes never disagree about the time zone. A fixed offset only: **no automatic daylight saving time**; change the offset by hand when the clocks change. 15-minute steps from `-12:00` to `+14:00`.
- How: on the AP timeline, **a receiver that is online (Wi-Fi connected) and has a valid system time (SNTP or HA)**, or a base, compares "the start of this group" with the time of day every minute; if the deviation is more than 2 frames it changes the start to the correct value and sends it to the whole group as a sync setting, so the group moves together and stays aligned. The version number is "minutes since 1970", so it wins over the group's existing counter. A node in low power catches up in its next sync window.
- When it triggers: first boot, turning it on, a new UTC offset (at the next check, right away on the nodes that anchor), an AP restart that was not carried over (#11 keeps the timecode continuous, which is already the time of day), crystal drift (about ±20 ppm, about 1.7 seconds per day). Log: "Timecode anchored to time of day (was off by N ms)".
- **It overrides `start_timecode` and Jam**: while it is on, a Jam (or `start_timecode`) is replaced by the time of day again at the next check, within a minute.
- **Turning it off** stops the anchoring on every node; the timecode keeps running from the last origin (no jump). Jam then restarts at `start_timecode` as usual.
- Expected behavior: because of drift there will be a few small jumps of more than 2 frames per day, and the whole group jumps at the same time.
- **The base follows the switch too**: with it off, a base never anchors to the time of day, even with `time_id` and SNTP (before v0.5.0 a base with SNTP always did). With it on, a base on the AP timeline makes the same check as a receiver, and a base on its own clock takes the time of day once SNTP has it (and again after the offset changes or the switch is turned on). An `auto` receiver that follows the base does not anchor to the time of day itself (the base does).
- Mixed firmware: older firmware does not know the switch or the offset; it passes the values on unchanged, and its packets leave the other nodes' values as they are. Older firmware still anchors with its own build-time time zone (an older receiver when its YAML `time_of_day` is on, an older base whenever it has SNTP), so update every node of a group that uses the time of day.
- Replaces the earlier design (a linear conversion TOD = a + b·TSF, see [investigations.md](../dev/investigations.md)); it was changed to the simpler "re-anchor the start".

### Hybrid (`hybrid`) state switching

```
boot ──> online (Wi-Fi, HA, web page, OTA)
          │  30 minutes after boot, 2 minutes after the last settings change, or press "Enter Low Power"
          ▼
        low power (Wi-Fi off, wakes every 10 minutes to passively receive AP beacons, 3 seconds at most)
          │  computer USB plugged in, "charging" detect pin high, power_mode: always_online, or reboot
          ▼
        online (OTA possible)
```

- **Nobody connected after boot** (`online_idle_timeout`, default `5min`, `0s` = off): after boot it goes online, and if no Home Assistant (API) client connects during this online period, it enters low power when the time is up (log "No client connected for 300 s"). Changing a setting locally during this period also counts as use. USB, the "charging" pin, OTA and `always_online` still keep it online. Purpose: when nobody uses HA, it does not have to stay online for 30 minutes at every boot. Implemented and compiled, not yet tested on hardware.
- **Online but no Wi-Fi connection for 2 minutes** (AP turned off, moved away): it does not wait for `online_timeout` and enters low power directly to sync (log "No Wi-Fi connection for 120 s", followed by the normal "Entering low-power mode"). This rule applies to all hybrid receivers, including ESP-NOW receivers. The stay-online conditions (USB, charging, OTA, `always_online`) still take priority.

- Set Wi-Fi to the **phone hotspot** (2.4 GHz), the same one for all nodes. While online the node receives beacons on the AP's channel, and in low power it receives the same AP, so both modes use one time base and the LTC output is never interrupted.
- First Wi-Fi setup: like an Athom plug, use ESPHome's improv (USB) or the fallback AP the node opens itself (captive portal; `ap: {}` in the YAML has no ssid, so the name is ESPHome's default, which includes the device name).
- It does not enter low power while an OTA is in progress, a computer USB is plugged in, the "charging" detect pin is high, or `power_mode: always_online`. To detect "plugged into a charger" (even without a data line), connect the XIAO's 5V pin through a 100 kΩ/100 kΩ divider to GPIO10 (D10); the YAML already has a commented-out example.
- **Coming back online from low power:** "Go Online" or a power-mode change keeps it online for `online_timeout` (at least 60 s). A computer USB, the "charging" pin or an OTA keeps it online while it lasts, and it returns to low power 60 s after it ends.
- Every configuration with `wifi:` (`ltc-node.yaml`) needs `api: reboot_timeout: 0s` and `wifi: reboot_timeout: 0s` (the template sets them; leaving them out is rejected by the config check). Otherwise, when Wi-Fi is off, no HA client connects on set, or the AP disappears for a while, ESPHome reboots by default after 15 minutes and the LTC is interrupted.

### Battery protection

Needs `battery_pin` (already wired on the carrier PCB). Implemented and compiled, **not yet tested on hardware**. Purpose: a lithium battery without its own protection circuit is damaged by deep discharge, so the unit shuts itself down when the voltage is too low.

- **Warning** (`low_battery_warning`, default 3.5 V, `0` = off): below this voltage, the HA "Low Battery" binary sensor (optional, YAML `low_battery:`) turns on and the log shows "Low battery: X V"; it clears only when the voltage returns to the warning voltage plus 0.1 V or more.
- **Shutdown** (`low_battery_cutoff`, default 3.3 V, `0` = off): after 3 consecutive readings below it (5 seconds apart), the log shows "Battery X V below Y V: LTC off, deep sleep (charge, then power cycle)", then it stops the LTC and the LED, sets all output pins to high impedance, runs ESPHome's shutdown hooks and enters deep sleep with no wake-up source. Only reset or reconnecting power (after charging) wakes it.
- **Not applied** when: a computer USB (USB-Serial-JTAG) is plugged in, the "charging" detect pin is high, or the reading is below 0.5 V (treated as no battery connected).
- The battery is read every 60 seconds normally, and every 5 seconds while a low reading is being confirmed.
- Config check: the warning voltage must be greater than or equal to the cutoff voltage; both must be `0` or 2.5–4.5 V; `low_battery:` needs `battery_pin`.

### Settings sync: change one, all follow

Change one of the following settings on **any online node** (in HA or its web page) and every other node in the same `sync_group` changes with it, including nodes in low power (within one sync interval at most, also for `power_mode: low_power`):

| Synced setting | HA entity |
|---|---|
| Frame rate | Frame Rate |
| Restart timing from start_timecode | Jam Timecode (button) |
| Timecode a Jam restarts at | Start Timecode (`HH:MM:SS:FF`; applies at the next Jam) |
| Timecode = time of day | Time of Day (switch) |
| UTC offset of the time of day | UTC Offset |
| Sync interval | Resync Interval |
| Online time after power-on | Online Time After Power-on |
| Low power this long after a change | Online Time After Change |

- **Firmware versions do not mix** (#2): settings, ESP-NOW beacons and audio packets carry a format version and the hash of `sync_group`; nodes of another group are ignored, and so are nodes running firmware from before #2 (and they ignore the new one). Update all nodes of a group together; settings saved by the older firmware are kept.
- Settings sync is always on for every node (the option `settings_sync` was removed in #56; `settings_sync: false` is still accepted with a warning and ignored). Only nodes with the same `sync_group` share settings.
- An online node broadcasts its settings once per second over ESP-NOW on the AP channel; a node in low power receives them passively in its sync window and **still only receives, never sends**.
- Each change adds 1 to the version number and the newest version wins; settings are kept in flash and survive a reboot. The values in the YAML are only the defaults for the first boot; once a synced item has received a setting from another node, the synced value is used and overrides the value in that node's YAML. To return to the YAML value, press "Reset Synced Settings" and reboot. Note: as long as another online node in the group keeps broadcasting a newer setting, the node is synced back after the reboot, so either reset the whole group together or take the other nodes offline first.
- Do not change fps or jam during a shoot: the moment each unit applies it can differ by up to one sync interval.
- At least one node must be online to send settings (within the first 30 minutes after boot, or the one with USB plugged in or set to `power_mode: always_online`).

## Where the time comes from (`auto` and the base)

> Implemented and compiled, **not yet tested on hardware**.

> The behavior below is written into the code and compiles, but has **not been tested on hardware** (see items 14–16 in [functional-tests.md](../dev/functional-tests.md) for the test items). Since #10 `auto` is the receiver's default (decided on code review and the scheduler's unit tests, the switching items 14–16 having been dropped from the hardware tests); `source: ap` (or "Time Source" `ap` in HA) stays selectable. `source: espnow` (only the base) was merged into `auto` (#56).

**What changed for former `espnow` receivers (#56)**:

- **Power**: while it follows the base, an `auto` receiver also scans for the AP every 6th sync window (a passive scan of about 2 seconds, when an AP name is known and no `channel:` is set), and its sync windows also capture AP beacons. With the default 10-minute interval that is about one extra 2-second scan per hour; the old `espnow` source never scanned. Set `channel:` to avoid the scans.
- **Online** (connected to the AP): it follows the AP's beacons (the AP wins), not the base relaying on the AP's channel. A base connected to the same AP is on the AP timeline too, so the timecode is the same; a base that cannot hear the AP is on its own timeline (see the known limitation below).
- **Settings sync**: it is now a member of its sync group like every other receiver (the old `espnow` receiver ignored the group settings and took everything from the base). While it follows the base, the base's timebase still wins.

- **Receiver (`source: auto`)**: every sync window listens for both the phone hotspot's beacon (TSF) and the base's ESP-NOW broadcast.
  - If an AP beacon is received in the window, that window uses only the AP; the base is used only when there is no AP.
  - The timeline follows the source: ap → this group's synced settings (`start_timecode` / the synced start, fps); base → what the base broadcasts. Switching between the two makes the timecode jump once.
  - Channel when there is no AP: the channel of the last AP, otherwise `channel:`, otherwise 1. While following the base, it scans for the AP only every 6th sync window (one scan takes about 2 seconds).
  - With no AP name at all (no `ap_ssid`, none learned online, e.g. a build without `wifi:`) it cannot find the AP's channel, where a base connected to that AP broadcasts: after a sync window that heard nothing it moves to the next channel (`channel:` first, then 1–13 in turn; log "No base heard on channel N: listening on channel M", #17). Before the first sync a sweep of all 13 channels takes about 2.5 minutes; after losing the base one channel per failed window (about a minute). Giving `ap_ssid` avoids the search.
  - When it switches, the log shows "Time source: following the AP" or "Time source: following the base (ESP-NOW)".
  - Sync State: before the first sync it shows "waiting for AP or base"; in free-run, if it is currently following the base, the string ends with ", base".
  - The "Time Source" drop-down in HA offers `auto` and `ap`. The native firmware uses `set source auto`; with no AP name set, `auto` simply follows the base.
  - If neither can be heard → it keeps running on the frequency and temperature compensation it has learned (existing behavior).
- **Base (`role: base`)**:
  - With an AP (ESPHome: Wi-Fi connected to the AP; or found by name with its own radio) → it disciplines its own clock to the AP's timeline (runs sync windows like a receiver, ESP-NOW broadcasts continue as usual) and broadcasts using the AP time; it remembers the AP name and channel. Receivers following the base and receivers following the AP are on the same timeline. On the AP timeline the base takes part in settings sync (an fps it changes is stored and synced, and Jam restarts the whole group); if the group's `time_of_day` is on and `time_id` (SNTP) is set, the base anchors this group's start to the time of day (UTC + the group's offset), then checks every minute and re-anchors when the deviation is more than 2 frames (see [usage.md](../manual/usage.md#time-of-day-as-timecode-time_of_day); log "Timecode anchored to time of day (was off by N ms)").
  - AP later disappears → free-run along the AP timeline, no timecode jump.
  - Never saw an AP after boot → it acts as its own clock (as before) and broadcasts on the last AP's channel (otherwise `channel:`, otherwise 1).
  - ESPHome base with no Wi-Fi connection for 30 seconds → turns off the Wi-Fi component (a scanning Wi-Fi keeps changing channels) and broadcasts with its own radio on the last AP's channel, otherwise `channel:`, otherwise 1 (log "Base: no Wi-Fi for 30 s, broadcasting on channel N"). Without an AP name it does this only when `channel:` is set (#57). With an AP name it then passively scans for the AP by name every 60 seconds (broadcast pauses for about 2 seconds). When found → ESPHome reconnects (log "Base: AP found, reconnecting"; Home Assistant comes back too); the native firmware does the same when `wifi_ssid` is set, and without it follows the AP on its own radio.
  - The first switch from its own clock to the AP timeline: an ESPHome base connected to the AP first measures it in the background while its LTC output, ESP-NOW broadcast and audio carry on unchanged on its own clock (log "Base: measuring the AP (output stays on the own clock)"). Only after a sync window succeeds does it switch: the whole group jumps once (log "Base: following the AP timeline (receivers jump once)"; there is only ever one timeline; confirmed by the user on 2026-12-07) and receivers re-pair automatically (new broadcast session). If the AP cannot be measured (3 windows, about 30 seconds), nothing changes; the base stays on its own clock and tries again 60 seconds later (log "Base: could not measure the AP, staying on the own clock (retry in 60 s)"). A base that finds the AP with its own radio (native firmware without `wifi_ssid`) measures the same way (#57); after a channel scan its broadcast moves to the AP's channel while measuring and comes back to its own channel if the measurement fails. With audio on it only listens on its own channel, as before.
  - With no AP name at all (not set and not learned) → it never scans. **Set `channel:` to make it a stand-alone base**: an ESPHome base then switches to its own radio on that channel after 30 s without Wi-Fi and stays there until it is restarted (Home Assistant, OTA and the Wi-Fi setup portal only during those first 30 s); this replaces the former `examples/ltc-master.yaml`. Without `channel:` it keeps Wi-Fi and keeps trying to connect (Home Assistant, OTA and the setup portal stay reachable; its ESP-NOW broadcast follows the channel Wi-Fi is scanning).
  - Sync State of a base: "base, own clock" / "base, AP timeline" / "base, AP lost, free-run" (formerly "base"); the `log_stats` line is "stats: <state>, tc …".
  - Native firmware: `role` and `source` are values in the settings file (`set role base`, `save`, reboot).
- Known limitation: when a receiver can hear the AP but the base cannot (and the base has never seen the AP since boot), the group is split into two timelines until the base finds the AP; place the base where it can receive the AP.

## Two ways to use it

- **Phone mode**: N receivers plus a phone with its AP on. An iPhone may shut down the AP when no device is connected: keep the phone on the hotspot screen, or set one receiver's Power Mode to `always_online`.
- **Base mode**: N receivers plus one base; with a phone hotspot the base is a backup, without a phone the base is the clock. For reference audio use a base with line-in.

## On set: using ESP-NOW

Without a phone, use ESP-NOW: receivers use `auto`, the default since #10 ("Time Source" in HA, or `source: auto` in the YAML; the old value `espnow` means the same). For the base, set Role to `base` in `ltc-node.yaml` (connected to Home Assistant; with the "Time of Day" switch on and SNTP connected, the timecode matches the time of day; with an AP it follows the AP, without one it is its own clock, see [models.md](../dev/models.md); not yet tested on hardware), or, without any AP, a base with `channel:` set and no AP name broadcasts on that channel by itself 30 s after boot; an original ESP32 also works (build target `esp32-base`: `python3 tools/esphome_target.py esp32-base compile` (or the same substitutions in your own copy, see [boards/README.md](../../boards/README.md#esphome-firmware))). `auto` switches between the AP and the base automatically (not yet tested on hardware). The former `examples/ltc-node-espnow.yaml` and `examples/ltc-master-wifi.yaml` were removed (2026-12-07).

## Known limitations

- All nodes must use the same 2.4 GHz AP. An AP restart keeps the timecode continuous (#11), but a node is off until its first sync after the restart (at most one sync interval; it syncs at once when it hears the group's moved origin).
- Rebooting the base also makes the timecode jump (the base restarts from `start_timecode`).
- Synced settings (fps, sync interval, online time) take priority over each node's YAML values (see [Settings sync](#settings-sync-change-one-all-follow)).
- An iPhone hotspot may hide itself when no device is connected; on Android, turn off auto-off for the AP.
- A USB charger without a data connection is detected only through the 5 V divider to GPIO10 (carrier board).
- The XIAO ESP32C3 has no antenna on the board: the U.FL antenna must be connected.
