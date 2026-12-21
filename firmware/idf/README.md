# Native ESP-IDF firmware

LTC node / master firmware that does not use ESPHome, targeting the ESP32-C3 chip (Seeed XIAO ESP32C3).
It lives in the same repo as the ESPHome build, in a different folder (not a branch), and shares the core in `components/ltc_gen/`:

- `ltc_core.h`: LTC encoding, SyncClock, temperature model, phase control, ESP-NOW packets
- `ltc_params.h`: parameter definitions, defaults, validation, storage keys, the `Store` interface
- the device layer `ltc_device.h` and `ltc_device*.cpp` (`ltc_device::LtcDevice`; `ltc_device.cpp` startup, real-time task, RMT output, main loop; `_radio` radio and ESP-NOW; `_sched` sync scheduling, power management, base; `_settings` settings sync; `_status` temperature, state, LED, battery; shared constants are in `ltc_device_priv.h`)

`main/CMakeLists.txt` references `../../../components/ltc_gen` by relative path, with no copy and no symlink
(ESPHome has to fetch the external component from `components/ltc_gen`).

## Status

The device layer is connected: at boot it initializes NVS, builds the settings from the Kconfig defaults plus the NVS profile and validates them (including a check of the start timecode and the drop-frame numbering), provides a USB serial console,
prints a settings summary to the log, then starts `ltc_device::LtcDevice` (the same `components/ltc_gen/ltc_device*.cpp` as the ESPHome build:
RMT output, AP beacon / ESP-NOW sync, temperature model, settings sync). It compiles with ESP-IDF 5.5.6 (local Mac),
and is **not yet verified on hardware**.

## Where settings come from and their layers

From lowest to highest:

1. **Built-in defaults**: `LTC node` in menuconfig (Kconfig). **Kconfig provides only the built-in defaults**; a change takes effect only after rebuilding and flashing.
2. **Profile**: a piece of JSON in NVS (namespace `ltc`, key `settings`) whose content is `ltc_params::to_json`;
   the parameter table is in `components/ltc_gen/ltc_settings.h`. At boot it is laid over the defaults; keys that are not written keep the default.
3. **Values the device stores itself**: SYNCED values synced from the group (fps, sync interval, `time_of_day`, `utc_offset`, and so on) and NODE values (output level).
   `LtcDevice` stores these with `NvsStore`, and they take priority over the profile.

Boot flow: Kconfig defaults → read the profile and apply it → `finalize()` and the native-only checks → start the device.
If the profile fails to parse, has an invalid value (the log prints the reason and the key), or fails the checks, **the whole profile is ignored** and it boots with the Kconfig defaults;
it halts only if even the defaults are invalid. An unknown key only logs one warning line. The keys that are no longer settings (#56:
`settings_sync`, `persist_temperature_model`, `temperature_compensation`, `online_idle_timeout`) are accepted the same way (warning, ignored;
the console's `set` says so too), and so are the old source values (`espnow` = `auto`, `wifi` = `ap` + `power_mode` `always_online`).
`source` on a base is ignored with a warning; Kconfig hides the time source for a base.

Native-only checks (`main/native_check.h`) apply only **without** a Wi-Fi network (`wifi_ssid` empty): an AP source must have `ap_ssid`;
a base must specify a channel 1..13. With a Wi-Fi network the same settings as in `ltc-node.yaml` are valid
(the AP name is learned while online, a base follows the AP's channel).

## Wi-Fi station, SNTP and timezone (the native `Host`)

`main/native_host.{h,cpp}` is the native counterpart of `EspHomeHost` (ESPHome's `wifi:` and `time: sntp` components), so the shared device layer
runs the same logic in both builds. It is configured by three network settings, Kconfig defaults (`LTC node → Network`) overridden by NVS values set in the console:

| Key | Default | Meaning |
|---|---|---|
| `wifi_ssid` | `""` | network to join, usually the phone hotspot; empty = no Wi-Fi station (own radio only, as before) |
| `wifi_password` | `""` | 8..63 characters, empty = open network. Never printed: `show` / `get` print `********` |
| `timezone` | `""` (UTC, like `timezone: ""` in `ltc-node.yaml`) | POSIX TZ string of the system clock, e.g. `CET-1CEST,M3.5.0,M10.5.0/3`, `CST-8`. Not used for `time_of_day` (that uses the group setting `utc_offset`) |

They are stored as separate NVS strings (namespace `ltc`, keys `wifi_ssid`, `wifi_pass`, `timezone`), not in the settings JSON, so `export` / `import` never
carry the password; set them per device. `save` writes them together with the settings file, `reset` erases them too; they take effect after `restart`.

With `wifi_ssid` set, the host behaves like ESPHome's components:

| `Host` method | Native behaviour (ESPHome equivalent) |
|---|---|
| `owns_wifi()` | true: the device runs the ESPHome modes (hybrid receiver, base on the network). The host creates the Wi-Fi driver once at boot and starts connecting; the device starts / stops the radio itself for low-power windows |
| `wifi_enable()` | station mode, start, connect; reconnect 2 s after every failure while enabled (`WiFiComponent::enable()`) |
| `wifi_disable()` | disconnect and stop the radio, driver kept (`WiFiComponent::disable()`) |
| `wifi_connected()` | associated and has an IP address (`is_connected()`) |
| `time_valid()` | system clock year ≥ 2019 (`ESPTime::is_valid()`), set by SNTP: `0/1/2.pool.ntp.org`, every 15 min (ESPHome sntp defaults) |
| `client_connected()` | always false (no Home Assistant API) |
| `before_deep_sleep()` | stop reconnecting, disconnect |

Without `wifi_ssid` the host is the default `Host` (only the timezone is applied): no online phase, no SNTP, the behaviour of earlier native versions.

## Differences from the ESPHome build

The LTC logic (device layer) is the same code; what differs is around it:

- **No Home Assistant API**: `client_connected()` is always false, so `online_idle_timeout` is off natively (#56): a hybrid receiver stays online for
  `online_timeout` after boot (an ESPHome node leaves early when no Home Assistant client connected). A USB host still keeps it online with `usb_keeps_online`. No HA entities, buttons, OTA or web server.
- **Network provisioning**: ESPHome nodes get their network from the captive portal / Improv; natively it is `wifi_ssid` / `wifi_password` (console or Kconfig). One network only.
- **Timezone**: POSIX TZ strings only; ESPHome converts IANA names (`Europe/Berlin`) at build time, the native firmware has no tz database and refuses them.
- **Wi-Fi details**: power save fixed to `light` (`WIFI_PS_MIN_MODEM`, the `ltc-node.yaml` default), minimum security WPA2, simple reconnect every 2 s
  (ESPHome has its own scan / retry state machine). These do not affect timing: the device switches power save off during sync windows in both builds.
- **Defaults**: the native defaults come from Kconfig and the parameter table (`ltc_settings.h`), not from the substitutions of `ltc-node.yaml`
  (for example `fps`, `online_timeout`); set them in the console to match a YAML node.

The default pins are the same as `ltc-node.yaml`: LTC on GPIO5 (D3), line pin GPIO6 (D4), PPS not used (-1),
lock LED GPIO20 (D7), battery ADC GPIO3 (D1, divider ratio 2.0).

`sync_group` uses the same FNV-1 hash as the ESPHome build, so native and ESPHome nodes in the same group sync settings with each other.

## Serial console

The console runs on the XIAO ESP32C3's USB-Serial-JTAG (`sdkconfig.defaults` already sets `CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y`;
if the project folder already has an old `sdkconfig`, delete it and rebuild, or change it in menuconfig). Use `idf.py monitor` or any serial terminal (prompt `ltc> `).
The console task has priority 1, far below the device's real-time task; every call into `LtcDevice` is handed to the main loop to run, so it does not affect LTC timing.

| Command | Description |
|---|---|
| `show` | list all parameters: the profile value, unsaved changes (`*`), the device's current value for live parameters (`[running: ...]`), scope, description |
| `get <key>` | show one parameter |
| `set <key> <value...>` | change the staged settings; the rest of the line is the value (an SSID may contain spaces; to keep consecutive spaces, wrap it in double quotes). Live parameters are also applied to the running device; the others need a reboot |
| `save` | after the staged settings pass the checks (`finalize` + native-only checks), write them to NVS and list the items that need a reboot to take effect |
| `export` | print the profile (pretty JSON) and one line of command that can be pasted directly into `import` on another unit |
| `import "<json>"` | apply the JSON to the staged settings (all succeed or none are applied); it does not save automatically, so run `save` again |
| `reset` | delete the profile and the network settings in NVS (after a reboot it returns to the Kconfig defaults) |
| `restart` | reboot |
| `status` | state, timecode, reference AP (SSID and BSSID), whether locked, ppm, sync error, temperature, battery voltage, settings rev, Wi-Fi state, whether the time of day is valid |
| `jam` / `sync` | fetch the time again (base) or restart the timecode for the whole group / open a sync window immediately |

Live parameters (`ParamDef.live`): `fps`, `output_level`, `resync_interval`, `online_timeout`, `power_mode`, `time_of_day`, `utc_offset`.
`time_of_day` (Kconfig `LTC_TIME_OF_DAY`, default off) and `utc_offset` (Kconfig `LTC_UTC_OFFSET`, default `+08:00`; e.g. `set utc_offset -03:30`)
are group settings like `fps`: a change is synced to the whole group, and the time of day is UTC (SNTP) + `utc_offset`, without daylight saving time.
`online_timeout` and `power_mode` are used only by a hybrid receiver (`wifi_ssid` set).
For the other parameters, `save` and then `restart` after changing them.

Example:

```text
ltc> show
settings file: none (Kconfig defaults)
  role                       = node  (build) node or master
  ...
  fps                        = 30  (synced, live) 24, 25, 29.97df or 30
ltc> set ap_ssid My Phone
ap_ssid = My Phone
needs a restart to take effect.
type save to keep it across reboots.
ltc> set fps 25
fps = 25
applied to the running device now.
type save to keep it across reboots.
ltc> save
saved.
restart to apply: ap_ssid
ltc> restart
```

### Configuring several units in a batch

1. On the first unit, set it up with `set` / `save`, then `export`.
2. Copy the `import "{...}"` line that `export` prints and paste it into the other units' consoles.
3. On each unit, check with `show`, then `save`, `restart`.

To change only some values for one unit (for example another unit's `pin`), `import` first and then `set`.
The `import` JSON goes inside double quotes, and the `"` and `\` inside must be escaped; the line that `export` prints is already handled.
The JSON limit is about 1000 characters per line.

## Build

Needs ESP-IDF 5.5.x (CI and the ESPHome build both pin 5.5.6).

```bash
cd firmware/idf
idf.py set-target esp32c3
idf.py menuconfig        # "LTC node" menu: built-in defaults
idf.py build flash monitor
```

Host tests of the pure logic (native-only rules and profile round trip):
`cd firmware/idf/host_test && g++ -std=c++17 -I../../../components/ltc_gen -I../main test_native_check.cpp -o /tmp/t && /tmp/t`

## Not supported

- Home Assistant, web UI, OTA
- a web settings interface (currently only the serial console); ESP-NOW settings sync works as usual

The hybrid online mode (with `power_mode` `always_online`, formerly the `wifi` time source), SNTP / `time_of_day` and a base on the network work when `wifi_ssid` is set (#41, not yet verified on hardware).
