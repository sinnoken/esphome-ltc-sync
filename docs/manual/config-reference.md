# Configuration reference

Options of the `ltc_gen` component. Behavior is described in [usage.md](usage.md) and [models.md](../dev/models.md); the parameter table (type, range, synced or per unit) is in `components/ltc_gen/ltc_settings.h`.

| Option | Default | Description |
|---|---|---|
| `pin` | required | LTC output pin (mic tap) |
| `line_pin` | — | Pin of the line tap; when set, mic / line can be switched in software ([wiring](hardware.md)) |
| `output_level` | `mic` | `mic` or `line`, stored per unit in flash, not synced; `line` requires `line_pin` |
| `role` | `receiver` | `receiver` (follows the time source) or `base` (broadcasts over ESP-NOW; with an AP it follows the AP's timeline automatically and broadcasts with the AP time, without one it is its own clock, see [models.md](../dev/models.md); not yet tested on hardware); the old names `node` / `master` still work. This is the default for the first boot; afterwards the "Role" drop-down in HA decides, stored per unit in flash, not synced, and a change reboots automatically after 1 second to apply |
| `source` | `auto` | Time source of a **receiver** (not allowed on a base: rejected by the config check): `ap` / `auto` (listens for the AP and the base in the same window, uses the AP if it can be heard, otherwise the base; the timeline follows the source and switching jumps once; channel when there is no AP is the last AP's channel, otherwise `channel:`, otherwise 1; while following the base it scans for the AP only every 6th window; implemented, not yet tested on hardware; the default since #10, `ap` stays selectable). Old values, still accepted with a notice in the log (#56): `espnow` = `auto` (an ESP-NOW receiver; the differences are in [usage.md](usage.md#where-the-time-comes-from-auto-and-the-base)), `wifi` = `ap` + `power_mode: always_online` (still needs `wifi:`; overrides `power_mode`). Default for the first boot; afterwards the "Time Source" drop-down in HA decides, stored per unit in flash, not synced, and a change reboots automatically after 1 second to apply |
| `time_source_select` | — | ID of the "Time Source" `select` (`ltc-node.yaml`: `time_source`); the component hides it from Home Assistant on a base |
| `ap_ssid` | — | Required without `wifi:`; optional with `wifi:` (hybrid): while online it learns the connected AP's name and stores it in flash (a value in the YAML takes priority) |
| `channel` | auto | 1–13 (0 = not set). AP: scans if left empty, a set channel is used without scanning; `auto` without an AP listens for the base on the last AP's channel, otherwise this one, otherwise 1; an `auto` receiver with no AP name at all (not set, not learned, not online) starts on this channel and, when a sync window hears nothing, tries the next channel (1–13 in turn, #17), since a base follows its AP's channel. Base: broadcast channel when it runs its own radio; a base **without an AP name** runs its own radio (stand-alone, 30 s after boot without Wi-Fi) **only when this is set**, otherwise it keeps Wi-Fi and keeps trying to connect |
| `fps` | `30` | `24`, `25`, `29.97df`, `30` (an `auto` receiver following the base takes the base's) |
| `initial_window` | `12s` | Longest listening time of the first sync after boot (9 s .. 2 min, used to estimate ppm); early end: when the window must measure the frequency itself (no anchor and no temperature model yet), 20 samples spanning 8.5 s; with a stored model, 12 samples and at least 1.5 s |
| `window` | `3s` | Longest listening time of each later sync (1 s .. 1 min); ends early after 12 samples (and at least 1.5 s, to make sure one settings broadcast is heard) |
| `resync_interval` | `10min` | Periodic sync interval, `1min` .. `24h`; `0s` = calibrate only at 0/1/5/15 minutes after the first successful sync (counted from the first successful sync, not from boot), then run completely on its own; an online receiver is not limited by this and always syncs every 60 seconds (the old `1min` default of `source: wifi` was removed: online it synced every minute anyway) |
| `temperature_compensation` | — | Removed (#56): automatic, on when the chip has a temperature sensor (the original ESP32 has none). Still accepted with a warning and ignored |
| `persist_temperature_model` | — | Removed (#56): the learned temperature curve is always stored in flash. Still accepted with a warning and ignored |
| `output_offset_us` | `0` | Fixed delay correction (µs), to cancel constant differences between boards / wiring |
| `start_timecode` | `00:00:00:00` | Group setting (synced, #2), first-boot default; at run time the "Start Timecode" text in HA (`HH:MM:SS:FF` at the group's fps; the native console key `start_timecode`). The timecode Jam Timecode restarts at; also the timecode at TSF 0 before the group made any change, and a base's timecode at boot on its own clock. Changing it does not move the running timecode: it applies at the next Jam |
| `time_id` | — | A `time:` component (`sntp` or `homeassistant`), the time source for `time_of_day` (`ltc-node.yaml` sets `time_id: sntp_time`). Without the group's `time_of_day` on, it is not used for the timecode (a base too) |
| `time_of_day` | `false` | Group setting (synced), first-boot default; at run time the "Time of Day" switch in HA. Needs `time_id`. On: timecode = time of day (UTC + `utc_offset`); an online receiver or a base with a valid time compares the start every minute and, if the deviation is more than 2 frames, changes the start and syncs it to the whole group; overrides `start_timecode` and Jam. Off: no anchoring anywhere, the last origin stays (see [usage.md](usage.md#time-of-day-as-timecode-time_of_day), not yet tested on hardware). The `ltc-node.yaml` substitution is also called `time_of_day` |
| `utc_offset` | `+08:00` | Group setting (synced), first-boot default; at run time the "UTC Offset" select in HA. The time of day is UTC + this offset, for the whole group: `-12:00` … `+14:00` in 15-minute steps (`"+08:00"`, `"-03:30"`, `"+05:45"`; quote it in YAML). Fixed offset, no automatic daylight saving time. ESPHome's `time: timezone` is not used for the timecode. `ltc-node.yaml` substitution `utc_offset` |
| `online_timeout` | `30min` | `hybrid`: how long to stay online after boot, at most `24h` (`0s` = go straight to low power, same as `low_power`; but while the AP name is still unknown it goes online once to learn it. After changing the AP, plug in a computer USB first so it goes online and learns it again) |
| `online_idle_timeout` | `5min` | `hybrid`: after boot it goes online; if no Home Assistant (API) client connects within this time it enters low power (log "No client connected for 300 s"); changing a setting locally also counts as use; `0s` = off. USB, charging, OTA and `always_online` still keep it online (not yet tested on hardware) |
| `online_after_change` | `2min` | Group setting (synced, #2), first-boot default, at most `24h`; at run time "Online Time After Change" in HA (minutes). `hybrid`: how long after the last settings change it enters low power |
| `usb_keeps_online` | `true` | `hybrid` / `low_power`: stay online while a computer USB is plugged in |
| `power_mode` | `hybrid` | Power mode: `hybrid` (online for `online_timeout` after boot, then low power) / `low_power` (does not go online after boot; while the AP name is unknown it still goes online once; USB, the "charging" pin and OTA keep it online) / `always_online` (always online, no low power, about 2 times the power). This is the default for the first boot; afterwards the "Power Mode" drop-down in HA decides, stored per unit in flash, not synced, changeable at any time. An "Always Online on" stored by an older firmware is converted to `always_online` automatically. Log: `Power mode: <mode>`. Pressing "Enter Low Power" in `always_online` changes the mode to `hybrid` and then enters low power |
| `always_online` | — | Old syntax, still works, equal to `power_mode: always_online`; cannot be written together with `power_mode` |
| `settings_sync` | — | Removed (#56): settings sync is always on (receivers; a base takes part on the AP timeline, not when it is its own clock). `settings_sync: false` is still accepted with a warning and ignored |
| `sync_group` | `ltc` | Only nodes in the same group sync settings with each other (1..32 characters) |
| `pps_pin` | — | Outputs a 1-frame-wide pulse every second, for oscilloscope verification |
| `log_stats` | `0s` (off) | At this interval (at most `24h`), print one line on the serial port with the state, timecode, ppm, sync error, temperature and temperature model (since ESPHome 2026.10 sensor values are no longer printed in the log) |
| `invert` | `false` | Invert the output |
| `reference_ap` | — | text sensor (diagnostic): the AP whose TSF is the reference, "SSID (BSSID)"; all nodes of a group must show the same AP |
| `timecode` / `sync_state` | — | text sensor |
| `locked` | — | binary sensor |
| `led_pin` | — | Pin of the lock indicator LED, driven directly by the component (on = locked); replaces the earlier YAML `output:` plus `locked: on_press / on_release`. Carrier PCB: GPIO20 (D7) |
| `led_mode` | `blink` | Lock LED: `blink` = when locked, a 60 ms blink every 2 seconds (about 0.1 mA on average, calculated); `steady` = steady on when locked (about 4 mA). Not yet tested on hardware |
| `battery_pin` | — | ADC pin of the battery divider (carrier PCB: GPIO3 = D1, VBAT ÷ 2). On the original ESP32 it must be ADC1 (ADC2 conflicts with Wi-Fi) |
| `battery_divider` | `2.0` | Divider ratio (1–10); the reading is multiplied by it |
| `battery_voltage` | — | sensor (V): read every 60 seconds as the average of 8 readings, calibrated with the eFuse; needs `battery_pin`. Cannot be used together with an `adc` platform sensor (both would take the ADC unit) |
| `low_battery_warning` | `3.5` | Warn when the battery is below this voltage (V) (log "Low battery: X V"; clears above it plus 0.1 V); `0` = off; needs `battery_pin`. Can be `0` or 2.5–4.5 and cannot be below `low_battery_cutoff` (not yet tested on hardware) |
| `low_battery_cutoff` | `3.3` | After 3 consecutive readings (5 seconds apart) below it, stop the LTC and the LED, set the output pins to high impedance and enter deep sleep with no wake-up source (reset or reconnecting power wakes it); `0` = off; not applied while USB is plugged in, the charging pin is high, or the reading is below 0.5 V. See [usage.md](usage.md#battery-protection) (not yet tested on hardware) |
| `low_battery` | — | binary sensor: on when the battery is below `low_battery_warning` (HA shows "Low Battery"); needs `battery_pin` |
| `ppm` / `sync_error` / `phase_error` / `temperature` | — | diagnostic sensors |

## Lambda API

`set_fps("25")`, `set_output_level("line")`, `jam()`, `sync_now()`, `set_resync_minutes(x)`, `set_online_minutes(x)`, `enter_low_power()`, `go_online()`, `set_charging(bool)`, `set_ota_active(bool)`, `reset_settings()`, `timecode()`, `is_locked()`, `is_online()`, `set_power_mode(std::string)`, `get_power_mode()`, `set_always_online(bool)`, `get_always_online()` (older API, prefer power_mode), `get_fps()`, `get_output_level()`, `get_resync_minutes()`, `get_online_minutes()`, `set_role(std::string)`, `get_role()`, `set_source(std::string)`, `get_source()` (`set_role` / `set_source` store the value and reboot after 1 second to apply; `set_source` takes `ap` / `auto`, and the old `espnow` / `wifi`), `settings_rev()`, `set_time_of_day(bool)`, `get_time_of_day()`, `set_utc_offset("+08:00")` (false if invalid), `get_utc_offset()` (all as `id(ltc).…`).

## Settings scope

Every option is in one of three tiers (the `Scope` column of `components/ltc_gen/ltc_settings.h`):

| Tier | Where it is changed | Options |
|---|---|---|
| **Group** (synced) | At run time on any online node (HA entities, native console); every node of the same `sync_group` follows; the YAML value is only the first-boot default ("Reset Synced Settings" returns to it) | `fps`, the origin (Jam Timecode), `start_timecode`, `time_of_day`, `utc_offset`, `resync_interval`, `online_timeout`, `online_after_change` |
| **Node** (per device) | At run time on that device, saved in its flash, never synced | `role`, `source` (receivers only), `power_mode`, `output_level`, `audio` |
| **Build / board** | Only in the YAML (or the native settings file / Kconfig); a change needs a new build or settings file | pins, `sync_group`, battery thresholds, windows, `led_mode`, `output_offset_us`, … |
| **Fixed** (no longer settings, #56) | Not settable; the old keys are accepted with a warning and ignored (YAML, native settings file and console) | settings sync (always on), saving the temperature model (always), temperature compensation (automatic by chip), native `online_idle_timeout` (off: no Home Assistant client) |

`start_timecode` and `online_after_change` moved to the group tier with the packet change of #2 (settings packet version 2). Beacons and audio packets carry the hash of `sync_group` too, so a receiver ignores the bases and audio of other groups on the same channel. Firmware before and after #2 does not interoperate (it ignores the other version's beacons, audio and settings): update every node of a group together. Synced settings saved by older firmware are still loaded after the update.

## Constraints

`output_level: line` needs `line_pin`; `battery_voltage` and `low_battery` need `battery_pin`; `time_of_day` needs `time_id`; one GPIO cannot be given to two functions; with `battery_pin` no `adc` sensor can be used; `channel` range 1–13 (0 = not set); `source:` is rejected on a base; `source: ap` without `wifi:` needs `ap_ssid`; a receiver with `wifi:` is the hybrid version; cannot be used together with `espnow:` or `internal_temperature`; requires the ESP-IDF framework.
