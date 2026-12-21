# Device layer architecture and state

How the device layer (`LtcDevice`) keeps its state: which task runs what, who owns the radio, where the timecode comes from and who sets its origin. Everything here is read from the code as of commit `5451505` (2026-12-21); references are `file:line` in `components/ltc_gen/`. Where the code does not make the behaviour clear, this document says so instead of guessing. Written for issue #46; the findings at the end feed the mode inventory (#47) and the refactors (#48–#50).

Files: [ltc_device.h](../../components/ltc_gen/ltc_device.h), [ltc_device.cpp](../../components/ltc_gen/ltc_device.cpp) (start, real-time task, `loop()`), [ltc_device_radio.cpp](../../components/ltc_gen/ltc_device_radio.cpp) (radio, callbacks, beacon timer, audio link), [ltc_device_sched.cpp](../../components/ltc_gen/ltc_device_sched.cpp) (sync windows, hybrid power, base manager, jam / fps), [ltc_device_settings.cpp](../../components/ltc_gen/ltc_device_settings.cpp) (settings sync, time of day settings), [ltc_device_status.cpp](../../components/ltc_gen/ltc_device_status.cpp) (temperature, state text, `tod_check_()`, battery), [ltc_device_priv.h](../../components/ltc_gen/ltc_device_priv.h); shared core [ltc_core.h](../../components/ltc_gen/ltc_core.h).

Names: role `NODE` = receiver, role `MASTER` = base (`ltc_device.h:35`, YAML names in `__init__.py:79`).

Short file names below: `dev.cpp` = `ltc_device.cpp`, `radio.cpp`, `sched.cpp`, `settings.cpp`, `status.cpp` = `ltc_device_<name>.cpp`, `dev.h` = `ltc_device.h`, `core.h` = `ltc_core.h`.

## 1. Overview

### Threads and contexts

| Context | Entry | Runs | Owns |
|---|---|---|---|
| Real-time LTC task (`ltc_gen`, priority `configMAX_PRIORITIES - 3`) | `task_()` `ltc_device.cpp:235`, created `ltc_device.cpp:185` | Blocks on queue `q_` (20 ms timeout) for `Event`s; feeds `engine_` (clock samples, windows, timebase, temperature); starts / stops / refills the RMT stream (`:335-351`); publishes `stats_`, `synced_`, model and net-time snapshot `nm_*` under `lock_` every iteration (`:353-378`) | `engine_`, `pairer_`, `streaming_`, `following_`, `win_tsf_`, `level_` (via `build_channel_`) |
| Main loop | `loop()` `ltc_device.cpp:470`; called by ESPHome `LtcGen::loop()` (`ltc_gen.cpp:94`) or the native main task every ~10 ms (`firmware/idf/main/main.cpp:126`) | In order: follow log, `wifi_off_pending_`, `node_schedule_()` (receiver, or base with `base_tsf_`), `base_manager_()` (base), `tod_check_()`, `power_manager_()` (hybrid), `settings_loop_()` (settings enabled), `master_timebase_()` (base), LED, battery, temperature, stats log, model save (`:473-519`). All runtime API calls (`set_fps`, `jam`, `set_power_mode`, ...) also run here: ESPHome entities and the native console (`console.cpp`, "run_in_main") call from the loop task. | Almost every flag in section 4 |
| RMT ISR | `rmt_done_cb_()` `ltc_device.cpp:199` | PPS pin, `FRAME_DONE` event | `isr_done_` |
| Wi-Fi task: promiscuous capture | `promisc_cb_()` `ltc_device_radio.cpp:166` | Action frames → `receive_settings_()` (`:173-178`); beacons of the hotspot → `TSF_SAMPLE` (`:193-199`); learns `hs_bssid_` by SSID (`:181-191`); drops samples while `probe_listen_` (`:192`) | writes `hs_bssid_`, `hs_bssid_known_` |
| Wi-Fi task: ESP-NOW receive | `recv_cb_()` `ltc_device_radio.cpp:202` | Audio packets → audio engine; settings packets → `receive_settings_()`; base beacons → `BEACON` (receivers only, `:219`) | — |
| Wi-Fi task: ESP-NOW send done | `send_cb_()` `ltc_device_radio.cpp:228` | Stamps the send time of the last beacon (`tx_stamp_`), frees `tx_busy_` | `tx_stamp_*`, `tx_busy_` (under `lock_`) |
| esp_timer task: beacon timer (base only, 100 ms) | `beacon_timer_cb_` → `send_beacon_()` `ltc_device_radio.cpp:245-269`; created `ltc_device.cpp:176-181`, stopped / started by `base_espnow_down_/up_` (`ltc_device_sched.cpp:418`, `:413`) | Broadcasts `Beacon{session_, shared_rate_, shared_origin_, seq_, prev_tx_net}` | `seq_`, `last_sent_seq_` |
| Audio task (`ltc_audio_tx` / `ltc_audio_rx`, `ltc_audio.cpp:89`, `:217`) | `AudioEngine` via the `Link` interface | Calls `net_time()`, `timeline_id()`, `send()` (`ltc_device_radio.cpp:288-307`) | — |

Shared data between these contexts goes through `lock_` (a `portMUX`), the event queue, or `volatile` flags (`hs_bssid_known_`, `probe_listen_`, `base_tsf_shared_`, `pending_level_`, `pps_flag_`, `isr_done_`). Several plain fields are also read across contexts without the lock; see the findings.

### Host interface

`Host` (`ltc_device.h:42-58`) is what the surrounding firmware provides. `own_wifi_ = !host_->owns_wifi()` (`ltc_device.cpp:35`) decides the build flavour for everything below.

| Method | ESPHome (`EspHomeHost`, `ltc_gen.cpp:50-76`) | Native (`NativeHost`, `firmware/idf/main/native_host.{h,cpp}`) | Used by the device at |
|---|---|---|---|
| `owns_wifi()` | `true` with `wifi:` (`USE_WIFI`), else `false` | `true` only when a Wi-Fi network is configured | `ltc_device.cpp:35` |
| `wifi_enable()` | `WiFiComponent::enable()` | STA, start, connect, retry every 2 s | `go_online_` `sched.cpp:206`, `base_reconnect_` `sched.cpp:430` |
| `wifi_disable()` | `WiFiComponent::disable()` | disconnect, `esp_wifi_stop()` | `loop()` `ltc_device.cpp:482`, `go_low_power_` `sched.cpp:183`, `base_manager_` `sched.cpp:529` |
| `wifi_connected()` | `is_connected()` | associated with IP | `power_manager_`, `base_manager_`, `settings_loop_`, `tod_check_` |
| `time_valid()` | time component valid | year >= 2019 (SNTP) | `master_timebase_`, `jam`, `tod_check_` |
| `client_connected()` | API client connected | always `false` | `power_manager_` `sched.cpp:148` |
| `before_deep_sleep()` | safe shutdown hooks | stop reconnecting | `low_battery_shutdown_` `status.cpp:183` |

### Configurations derived at boot (`start()`, `dev.cpp:27-189`)

| Derived | Rule | Line |
|---|---|---|
| role / source / audio | YAML, overridden by the per-node flash value (applied at boot only) | `dev.cpp:38-40` |
| receiver with source `wifi` but no host Wi-Fi | forced to `hotspot` | `dev.cpp:41-44` |
| `audio_tx_` / `audio_rx_` | audio on and base / receiver | `dev.cpp:55-56` |
| `hybrid_` | `!own_wifi_ && NODE && source != WIFI` | `dev.cpp:68` |
| `power_mode_` | YAML, then flash (`POWER_MODE`, else old `ALWAYS_ONLINE` key); only loaded for hybrid | `dev.cpp:80-84` |
| `online_` at boot | always_online, or `hybrid_starts_online(first_online, source_ready_())` = `first_online > 0 \|\| ssid unknown` (`core.h:857`); `first_online = 0` in low_power mode | `dev.cpp:87-89` |
| radio driver | `radio_init_()` unless a receiver with source `wifi` | `dev.cpp:173` |
| base radio | `radio_on_()` at boot and the 100 ms beacon timer | `dev.cpp:174-182` |

The resulting device kinds (input combinations for #47):

| Kind | Condition | Radio owner |
|---|---|---|
| Hybrid receiver | host Wi-Fi, receiver, source hotspot / espnow / auto | host while online, device in low power |
| Wi-Fi receiver | host Wi-Fi, receiver, source wifi | host always; device only toggles promiscuous capture |
| Stand-alone receiver | no host Wi-Fi (native without network, ESPHome without `wifi:`), any source but wifi | device |
| Hosted base | host Wi-Fi, base | host, or device after `BASE_NO_WIFI_MS` without a connection (`base_own_radio_`) |
| Stand-alone base | no host Wi-Fi, base | device |

`power_mode` only exists for hybrid receivers: `set_power_mode()` returns false otherwise (`sched.cpp:250`).

## 2. State diagrams

### 2a. Radio and power

Three diagrams: the receiver's power states, the sync window that runs inside them, and the base.

#### 2a-1. Receiver: online / low power

```mermaid
stateDiagram-v2
    [*] --> Boot
    state "start()" as Boot
    state "Stand-alone, windows on own radio" as Standalone
    state "Wi-Fi source, always associated" as WifiSrc
    state "Online (host Wi-Fi)" as Online
    state "Wi-Fi off pending" as WifiOffPending
    state "Low power" as LowPower
    state LowPower {
        state "Radio off, free-run" as LpIdle
        state "Window radio on" as LpWindow
        state "Audio, radio stays on" as LpAudio
        [*] --> LpIdle
        LpIdle --> LpWindow : next_win_ms_ due or sync_now
        LpWindow --> LpIdle : window closed
        LpWindow --> LpAudio : window ok with audio_rx_
        LpAudio --> LpAudio : window every 10 s
    }
    Boot --> Standalone : own_wifi_
    Boot --> WifiSrc : host Wi-Fi and source wifi
    Boot --> Online : hybrid and online_ at boot
    Boot --> WifiOffPending : hybrid and not online_ at boot
    WifiOffPending --> LowPower : loop after 100 ms, wifi_disable
    Online --> LowPower : go_low_power_ (timeout, no network, no client)
    LowPower --> Online : go_online_ (hold or want_online_)
    Online --> Online : hold extends online_until_ (charging, OTA, always_online, USB)
```

The window states (`LpWindow`, and the same windows while `Online`, `WifiSrc`, `Standalone`) are in 2a-2.

| State | Represented by | Radio owner, what is on |
|---|---|---|
| Stand-alone | `own_wifi_ == true`, `hybrid_ == false`, role NODE | Device: `radio_on_()` starts the Wi-Fi driver per window (`radio.cpp:68-73`) and stops it after (`radio.cpp:136`, `:140`) |
| Wi-Fi source | `cfg_.source == WIFI`, `hybrid_ == false`; `wifi_phase_()` always true (`dev.h:306`) | Host; device only sets promiscuous + PS none during a window (`radio.cpp:50-66`) |
| Online | `hybrid_ && online_` (`wifi_phase_()` true) | Host Wi-Fi associated. Windows sniff the connected AP's beacons on its channel (`radio.cpp:50-66`); source espnow listens with ESP-NOW on the AP channel instead (`radio.cpp:38-49`); ESP-NOW for settings via `espnow_online_` (`settings.cpp:115-125`) |
| Wi-Fi off pending | `wifi_off_pending_ == true` (set `dev.cpp:92`) | Host Wi-Fi still running from boot; cleared in `loop()` once `now - boot_ms_ >= 100` (`dev.cpp:480-483`) |
| Low power, radio off | `hybrid_ && !online_ && !radio_on_flag_`, `win_state_ == IDLE` | Nothing: host Wi-Fi disabled, `esp_wifi_stop()` |
| Low power, window | `radio_on_flag_ == true`, `win_state_ != IDLE` | Device: `esp_wifi_set_mode(STA)` + `esp_wifi_start()` (`radio.cpp:69-73`), passive scan if channel unknown (`radio.cpp:79-84`), promiscuous on `channel_`; ESP-NOW receive for auto / audio (`radio.cpp:92-95`) or for source espnow (`radio.cpp:100-121`) |
| Low power, audio | `audio_rx_ && radio_on_flag_` between windows | Device; radio not turned off after a good window (`sched.cpp:52`), windows every `AUDIO_RESYNC_MS` = 10 s (`sched.cpp:60-61`, `priv.h:28`) |

| Transition | Trigger / condition | Function (file:line) |
|---|---|---|
| Boot → Online / Wi-Fi off pending | `online_ = always_online_() \|\| hybrid_starts_online(...)`; `wifi_off_pending_ = !online_` | `start()` `dev.cpp:88-92` |
| Wi-Fi off pending → Low power | first `loop()` at least 100 ms after boot, and still `!online_` | `loop()` `dev.cpp:480-483` |
| Online → Low power | `online_until_ms_` reached, or no Wi-Fi connection for `OFFLINE_GRACE_MS` = 120 s, or no API client for `online_idle_ms`; all only with `win_state_ == IDLE` and `can_sleep = ever_synced_ \|\| source_ready_()`, and no hold | `power_manager_()` `sched.cpp:141-163` → `go_low_power_()` `sched.cpp:170-187` |
| Low power → Online | hold (`charging_`, `ota_active_`, always_online, USB host) or `want_online_`, with `win_state_ == IDLE`; online for `now + 60000` | `power_manager_()` `sched.cpp:164-167` → `go_online_()` `sched.cpp:197-208` |
| Online, hold | extends `online_until_ms_` to at least now + 60 s | `sched.cpp:142-144` |
| Online, shorten | `enter_low_power()` sets `online_until_ms_ = now` (and leaves always_online) | `sched.cpp:210-214` |
| Online, shorten / extend | `set_power_mode(low_power / hybrid)` → `now + after_change_ms`; any setting change → `settings_changed_()` → `now + after_change_ms` | `sched.cpp:259-263`, `settings.cpp:212-215` |
| Low power → want online | `go_online()` (`sched.cpp:268-274`), `set_power_mode(always_online / hybrid)` (`sched.cpp:257-261`) | sets `want_online_` |
| go_low_power_ side effects | saves the learned SSID if not configured (`sched.cpp:172-177`); `keep_bssid_ = hs_bssid_known_`; audio: `radio_off_()` first; `espnow_online_stop_()`; `online_ = false`; `wifi_disable()`; `next_win_ms_ = sched_.on_low_power(...)` (`core.h:837-841`); audio: window in 1 s | `sched.cpp:170-187` |
| go_online_ side effects | `radio_off_()` (still with `online_ == false`, so the low-power path), `online_ = true`, `keep_bssid_ = false`, `client_seen_ = false`, `wifi_enable()`, next window in 15 s | `sched.cpp:197-208` |

Every place that turns the receiver's radio on or off:

| Action | Where |
|---|---|
| `radio_on_()` | `win_radio_on_()` `sched.cpp:367` (from `node_schedule_` `sched.cpp:16`, `:92`) |
| `radio_off_()` | `win_radio_off_()` `sched.cpp:388` (from `sched.cpp:52`, `:64`, `:73`, `:114`); directly `sched.cpp:89` (auto re-arm), `go_low_power_` `sched.cpp:180` (audio), `go_online_` `sched.cpp:200` |
| `esp_wifi_start()` | `radio_on_()` `radio.cpp:71` (stand-alone or hybrid low power) |
| `esp_wifi_stop()` | `radio_off_()` `radio.cpp:136`, `:140`; `low_battery_shutdown_()` `status.cpp:184` |
| host `wifi_enable()` / `wifi_disable()` | `go_online_` `sched.cpp:206` / `loop()` `dev.cpp:482`, `go_low_power_` `sched.cpp:183` |
| promiscuous on / off | `start_beacon_capture_()` `radio.cpp:28-34` from `radio.cpp:62`, `:90` / `radio.cpp:129`, `:134` |
| ESP-NOW init / deinit | `radio.cpp:93`, `:102`, `espnow_online_start_()` `settings.cpp:128-139` (from `radio.cpp:46`, `:63`, `settings.cpp:120`) / `radio.cpp:135`, `:139`, `espnow_online_stop_()` `settings.cpp:141-145` (from `sched.cpp:181`, `settings.cpp:117`) |
| channel scan (blocking, ~2 s) | `hotspot_find_channel_()` `radio.cpp:143-162` from `radio.cpp:83` |

`radio_on_()` and `radio_off_()` choose their path from `wifi_phase_()`, `hears_hotspot_()` and `cfg_.source` at the time of the call (`radio.cpp:38`, `:50`, `:74`, `:128`, `:133`); nothing records which path turned the radio on. `go_online_` and `go_low_power_` call `radio_off_()` before changing `online_` so that the same path is taken.

#### 2a-2. Sync window (`WinState`)

`node_schedule_()` (`sched.cpp:10-125`) runs for every receiver and for a base while `base_tsf_` (`dev.cpp:484`). Times are ms since boot.

```mermaid
stateDiagram-v2
    [*] --> Idle
    state "IDLE" as Idle
    state "OPEN" as Open
    state "CLOSING" as Closing
    Idle --> Open : sync_now_ or next_win_ms_ due, win_radio_on_, WINDOW_BEGIN
    Open --> Closing : win_end_ms_ reached or enough samples, WINDOW_END
    Closing --> Closing : window_result_ still 0
    Closing --> Idle : ok, plan next window
    Closing --> Idle : failed, radio off, retry later
    Closing --> Open : failed before first sync, re-arm
    Closing --> Idle : base failed 3 times, base_own_clock_
```

| State | Represented by |
|---|---|
| IDLE | `win_state_ == WinState::IDLE`; next window at `next_win_ms_` (`NodeSchedule::NEVER` = never) |
| OPEN | `win_state_ == OPEN`; `win_start_ms_`, `win_end_ms_`; the task counts `win_samples_`, `win_span_us_` (`status.cpp:106-113`) |
| CLOSING | `win_state_ == CLOSING`; waits for the task's `window_result_` (0 pending, 1 ok, -1 failed) |

| Transition | Condition | Line |
|---|---|---|
| IDLE → OPEN | `sync_now_` or `t >= next_win_ms_`; length `window_ms` after the first sync, else `initial_window_ms` | `sched.cpp:13-24` |
| OPEN → CLOSING | `t >= win_end_ms_` or `window_can_end_early()` (`core.h:851-855`: at least 1.5 s and 12 samples, or 20 samples over 8.5 s when the rate must be measured) | `sched.cpp:25-42` |
| CLOSING → IDLE, ok | radio off unless `audio_rx_`; first success sets `ever_synced_` and restarts the calibration schedule; `next_win_ms_ = sched_.after_success(t, resync_ms_, wifi_phase_() \|\| MASTER)` (calibration at +1, +5, +15 min, then `resync_ms_`; online or base: at most 60 s, `core.h:825-833`); audio: at most 10 s | `sched.cpp:51-61` |
| CLOSING → IDLE, hotspot not found | `source == HOTSPOT && !hs_channel_known_`: radio off, `forget_bssid_()`, retry in 5 s (never synced) or 60 s | `sched.cpp:62-68` |
| CLOSING → OPEN, base | base, never synced, fewer than 3 failures: new initial window | `sched.cpp:69-85` |
| CLOSING → IDLE, base gives up | third failure: radio off, `base_own_clock_()` (`base_tsf_ = false`, so `node_schedule_` stops running) | `sched.cpp:72-77` |
| CLOSING → OPEN, re-arm | receiver never synced: new initial window; auto: every 3rd re-arm turns the radio off so the next `radio_on_()` scans (`rearm_`); hotspot / auto: `hs_channel_known_ = false` | `sched.cpp:86-108` |
| CLOSING → IDLE, audio from a base | synced, `audio_rx_`, source espnow: radio stays on, retry in 10 s | `sched.cpp:109-112` |
| CLOSING → IDLE, failed | radio off, `hs_channel_known_ = false`, `forget_bssid_()`, retry in 60 s (audio 10 s) | `sched.cpp:113-120` |

Inside the task: `WINDOW_BEGIN` clears the clock's window samples and `win_tsf_` (`dev.cpp:265-275`); `WINDOW_END` calls `SyncClock::end_window()` and, for source auto, `follow_()` (`dev.cpp:276-283`).

#### 2a-3. Base: hosted / own radio / probes

`base_manager_()` (`sched.cpp:500-584`) runs every loop on a base.

```mermaid
stateDiagram-v2
    [*] --> BootRadio
    state "radio_on_ at boot, beacon timer" as BootRadio
    state "Hosted, not connected" as HostedWait
    state "Hosted, connected" as HostedConn
    state "Own radio (base_own_radio_)" as OwnRadio
    state "Stand-alone (own_wifi_)" as Standalone
    state "Probe, channel scan" as ProbeScan
    state "Probe, listen with audio" as ProbeListen
    BootRadio --> HostedWait : host owns Wi-Fi
    BootRadio --> Standalone : own_wifi_
    HostedWait --> HostedConn : wifi_connected
    HostedConn --> HostedWait : connection lost
    HostedWait --> OwnRadio : 30 s without Wi-Fi, SSID known, window IDLE
    OwnRadio --> ProbeScan : every 60 s, no audio or base_tsf_
    OwnRadio --> ProbeListen : every 60 s, audio_tx_ and not base_tsf_
    Standalone --> ProbeScan : every 60 s unless following with channel known
    Standalone --> ProbeListen : every 60 s, audio_tx_ and not base_tsf_
    ProbeScan --> OwnRadio : hosted build, not found
    ProbeScan --> Standalone : stand-alone build, base_start_tsf_ if found
    ProbeListen --> OwnRadio : hosted build, not heard after 500 ms
    ProbeListen --> Standalone : stand-alone build, base_start_tsf_ if heard
    ProbeScan --> HostedWait : found, base_reconnect_
    ProbeListen --> HostedWait : heard, base_reconnect_
    OwnRadio --> HostedWait : base_tsf_ and channel known, base_reconnect_
```

| State | Represented by | Radio owner, what is on |
|---|---|---|
| Boot radio | `radio_on_()` at `dev.cpp:175`: master path `radio.cpp:99-122`; sets `espnow_up_`, `radio_on_flag_`; timer started `dev.cpp:181` | Host (hosted: ESP-NOW on whatever channel the host's Wi-Fi is on, `radio.cpp:101` skips the channel) or device (stand-alone: `esp_wifi_start()` and `channel_` = `channel:` or 1) |
| Hosted, not connected | `!own_wifi_ && !base_own_radio_ && !wifi_connected()` | Host (scanning / reconnecting: channel may hop) |
| Hosted, connected | same with `wifi_connected()`; `base_lost_ms_` refreshed; `channel_` and `hs_channel_known_` from the AP (`sched.cpp:503-516`) | Host; ESP-NOW (`base_espnow_up_()`, `sched.cpp:517`); capture only during windows (`win_radio_on_` saves PS, `sched.cpp:371-379`) |
| Own radio | `base_own_radio_ == true` | Device: `base_radio_up_()` `sched.cpp:466-473` (STA, start, PS none, `channel_`, ESP-NOW) |
| Stand-alone | `own_wifi_ == true` (`base_own_radio_` stays false) | Device since boot |
| Probe, scan | inline in `base_manager_()` `sched.cpp:571-583`; blocking `hotspot_find_channel_()` | Device; leaves the broadcast channel for the scan |
| Probe, listen | `probe_listen_ == true`, `probe_until_ms_`; `capture_on_` | Device; capture on the current channel, `promisc_cb_` only notes the BSSID (`radio.cpp:192`) |

| Transition | Trigger / condition | Function (file:line) |
|---|---|---|
| Hosted connected → follow the hotspot | `!base_tsf_` and no failed attempt in the last `BASE_PROBE_MS` = 60 s | `base_start_tsf_()` from `sched.cpp:519` |
| Hosted → own radio | `hotspot_ssid_` known, `now - base_lost_ms_ >= BASE_NO_WIFI_MS` (30 s), `win_state_ == IDLE`: `win_radio_off_()`, `base_espnow_down_()`, `wifi_disable()`, `base_radio_up_()` | `sched.cpp:526-534` |
| Hosted without SSID | stays hosted and keeps reconnecting | `sched.cpp:522-535` |
| Own radio → hosted | probe found / heard the hotspot, or windows hear it (`base_tsf_ && hs_channel_known_`): `base_reconnect_()` = ESP-NOW down, `esp_wifi_stop()`, `base_own_radio_ = false`, `wifi_enable()` | `sched.cpp:425-432`, called from `:547`, `:559`, `:575` |
| Stand-alone probe found | set channel, `base_start_tsf_()` if not following | `sched.cpp:548-550`, `:576-578` |
| Stand-alone, following | no probes while `base_tsf_ && hs_channel_known_` | `sched.cpp:555` |
| Probe listen start | `audio_tx_ && !base_tsf_`: `probe_listen_ = true`, `win_radio_on_()`, 500 ms | `sched.cpp:562-569` |
| Probe listen end | `win_radio_off_()`, `probe_listen_ = false`, heard = `hs_bssid_known_` | `sched.cpp:538-553` |

Every place that turns the base's radio on or off:

| Action | Where |
|---|---|
| `radio_on_()` | `start()` `dev.cpp:175` only |
| capture on / off (`win_radio_on_/off_` master path, `capture_on_`) | windows `sched.cpp:16`, `:52`, `:64`, `:73`, `:114`; probe `sched.cpp:567`, `:541`; before own radio `sched.cpp:527` |
| `base_radio_up_()` | `sched.cpp:531` |
| `esp_wifi_stop()` | `base_reconnect_()` `sched.cpp:427`; `low_battery_shutdown_()` |
| ESP-NOW up / down | `base_espnow_up_()` `sched.cpp:397-414` (from `:472`, `:517`) / `base_espnow_down_()` `sched.cpp:416-423` (from `:426`, `:528`) |
| host `wifi_enable()` / `wifi_disable()` | `base_reconnect_()` `sched.cpp:430` / `sched.cpp:529` |
| channel set | `base_radio_up_()` `sched.cpp:471`; after a probe `sched.cpp:577`, `:582` |

### 2b. Time source

The receiver's source is fixed per boot: `hotspot` and `wifi` measure beacon TSF (`TSF_SAMPLE`), `espnow` measures base beacons (`BEACON` paired by `BeaconPairer`, `core.h:626-674`). Only `auto` switches at run time (`Follow`). The base switches between its own clock and the hotspot timeline (`base_tsf_`).

```mermaid
stateDiagram-v2
    state "AUTO receiver" as AutoRx {
        state "Follow NONE" as FNone
        state "Follow HOTSPOT" as FHot
        state "Follow BASE" as FBase
        [*] --> FNone
        FNone --> FHot : window ok with TSF samples
        FNone --> FBase : window ok with base beacons only
        FHot --> FBase : window ok without TSF samples
        FBase --> FHot : window ok with TSF samples
    }
    state "Base" as Base {
        state "Own clock (reference)" as OwnClock
        state "Following, not measured yet" as FollowPending
        state "Following the hotspot" as FollowOk
        state "Hotspot lost, free-run" as FollowLost
        [*] --> OwnClock
        OwnClock --> FollowPending : base_start_tsf_, BASE_FOLLOW
        FollowPending --> FollowOk : first window ok
        FollowPending --> OwnClock : 3 failed windows, base_own_clock_, BASE_OWN
        FollowOk --> FollowLost : no good window for 3 x resync + 60 s
        FollowLost --> FollowOk : window ok
    }
```

| State | Represented by |
|---|---|
| Follow NONE / HOTSPOT / BASE | `following_` (task-owned, `dev.h:313`), copied to `following_shared_` under `lock_` (`dev.cpp:227-230`); `follow_changed_` asks `loop()` to log it (`dev.cpp:473-479`) |
| Window has hotspot samples | `win_tsf_` (task): set on the first `TSF_SAMPLE` of a window, which also discards the base samples collected so far (`dev.cpp:257-261`); base samples are ignored once it is set (`dev.cpp:245`) |
| Base own clock | `base_tsf_ == false`, `base_tsf_shared_ == false`, `engine_.clock().reference() == true` (`dev.cpp:140`, `:318`) |
| Base following, not measured | `base_tsf_ == true`, `ever_synced_ == false`, clock reset and not valid; stream stopped (`dev.cpp:302-305`) and not restarted until the clock is valid (`dev.cpp:348`); beacons silent while `!nm_valid_` (`radio.cpp:266`) |
| Base following | `base_tsf_ && ever_synced_ && synced_` |
| Base hotspot lost | `base_tsf_ && !synced_` (`state_text_` `status.cpp:61`); `synced()` max age `3 * resync_ms_ + 60 s` (`dev.cpp:356`, `core.h:488-491`) |

| Transition | Trigger / condition | Function (file:line) |
|---|---|---|
| Follow switch | `WINDOW_END` ok, source auto: `follow_(win_tsf_ ? HOTSPOT : BASE)` | `dev.cpp:278`, `follow_()` `dev.cpp:215-231` |
| → HOTSPOT timebase | `engine_.set_timebase(shared_rate_, shared_origin_ + offset)` | `dev.cpp:218-223` |
| → BASE timebase | `engine_.set_timebase(pairer_.rate(), pairer_.origin() + offset)`; afterwards every base beacon updates it (`dev.cpp:249-253`); `TIMEBASE` events are ignored while following a base (`dev.cpp:326`) | `dev.cpp:224-226` |
| Auto scanning cadence | in `radio_on_()`: only when `!hs_channel_known_` and the SSID is known; while following a base only every 6th window (`scan_skip_`); otherwise listen on the last hotspot channel / `channel:` / 1 | `radio.cpp:79-84` |
| Auto re-scan before first sync | every 3rd failed initial window, if not online: `radio_off_()` + `hs_channel_known_ = false` | `sched.cpp:88-91` |
| Auto re-scan after a failure | `hs_channel_known_ = false` on every failed window after the first sync | `sched.cpp:115` |
| Base → follow | hosted and connected (`sched.cpp:519`), or a stand-alone base finds / hears the hotspot (`sched.cpp:549`, `:578`). `base_start_tsf_()`: `base_tsf_ = true`, `own_origin_` saved, group origin set, `ever_synced_ = false`, window now; posts `BASE_FOLLOW` (task: stop stream, `set_reference(false)`, new `session_`, `base_tsf_shared_ = true`, `dev.cpp:299-312`) | `sched.cpp:475-498` |
| Base → own clock | 3 failed initial windows | `base_own_clock_()` `sched.cpp:434-454`; task `BASE_OWN` `dev.cpp:313-323` |

When the timecode jumps (all visible on every node that follows):

| Cause | Mechanism | Line |
|---|---|---|
| Auto follow switch | new timebase from the other reference | `dev.cpp:215-231` |
| Base starts / stops following | stream stopped and restarted on the other timeline; new `session_` so ESP-NOW receivers re-pair | `dev.cpp:299-323` |
| Origin change at the same fps | `Engine::set_timebase()` changes `origin_` only; `on_frame_done()` sees an error over half a frame and relabels whole frames (`stats_.jumps++`) | `core.h:948-952`, `core.h:1026-1037` |
| fps change | `restart_pending_`, stream drains and restarts | `core.h:949`, `dev.cpp:343-346` |
| Reference stepped (new base, hotspot TSF reset) | `SyncClock::end_window()` residual over `jump_us` (50 ms): re-anchor, `windows_ok_ = 0` | `core.h:443-447`, `core.h:509` |
| Base beacon carries a new origin / rate | `BEACON` handler re-sets the timebase | `dev.cpp:249-253` |

The pairer's `session_changed_` flag (`take_session_changed()`, `core.h:661-665`) is not read anywhere in the device layer; a session change only resets the pairing ring.

### 2c. Origin ownership (`shared_origin_`)

`shared_origin_` is the network time of timecode 00:00:00:00 (net = hotspot TSF on the hotspot timeline, or the base's local µs on its own clock). It feeds the engine through `TIMEBASE` events and `follow_()`, the base's beacons (`radio.cpp:257`), and `tod_check_()`.

The seven writers (current lines):

| # | Line | Function | Writes | Who / when |
|---|---|---|---|---|
| W1 | `dev.cpp:61` | `start()` | `base_origin_` = `-start_frames * frame period` (timecode = `start_timecode` at net 0) | everyone at boot |
| W2 | `sched.cpp:284` | `master_timebase_()` | `tod_origin(local now, time of day)` | base on its own clock, `tod_.on`, `!time_anchored_`, host time valid; once per anchoring |
| W3 | `sched.cpp:320` | `jam()` | `net + base_origin_` (net = local µs, or hotspot time from `net_now_()` when `base_tsf_`); new `session_` | base without settings sync enabled, and not (`tod_.on` and time valid) |
| W4 | `sched.cpp:440` | `base_own_clock_()` | `own_origin_` (the base's origin before it started to follow) | base after 3 failed first windows |
| W5 | `sched.cpp:481` | `base_start_tsf_()` | `settings_.rev > 0 ? settings_.origin : base_origin_` | base starting to follow the hotspot |
| W6 | `settings.cpp:43` | `apply_settings_()` | `s.origin`, except a base on its own clock | boot restore (`load_settings_`), adopting a newer packet (`settings_loop_`), every local change (`local_change_`: Jam, fps, resync, online time, ToD, `tod_check_`) |
| W7 | `status.cpp:220` | `tod_check_()` | `origin + diff` (re-anchored to the time of day) | base on the hotspot timeline without settings sync enabled |

```mermaid
stateDiagram-v2
    [*] --> StartTc
    state "start_timecode (W1)" as StartTc
    state "Group settings (W6)" as Group
    state "Base own clock, ToD (W2)" as BaseTod
    state "Base Jam without sync (W3)" as BaseJam
    state "Base follows, group origin (W5)" as BaseFollow
    state "Base back on own origin (W4)" as BaseOwn
    state "Base ToD without sync (W7)" as BaseTodNoSync
    StartTc --> Group : receiver or following base, rev above 0 restored, adopted or local change
    Group --> Group : newer rev wins, tie by author
    StartTc --> BaseTod : base, time_of_day on, time valid
    StartTc --> BaseJam : base Jam
    BaseTod --> BaseJam : Jam with time not valid or ToD off
    BaseJam --> BaseTod : ToD on and time valid
    StartTc --> BaseFollow : base_start_tsf_
    BaseTod --> BaseFollow : base_start_tsf_
    BaseJam --> BaseFollow : base_start_tsf_
    BaseFollow --> Group : settings sync enabled
    BaseFollow --> BaseTodNoSync : ToD on, settings sync off
    BaseFollow --> BaseJam : Jam, settings sync off
    BaseFollow --> BaseOwn : 3 failed first windows
    BaseOwn --> BaseTod : time_anchored_ cleared, ToD on
```

| State | Represented by |
|---|---|
| start_timecode | `shared_origin_ == base_origin_` (W1); `settings_.rev == 0` |
| Group settings | `settings_` (rev, author, origin, rate, resync, online, ToD in `reserved`); `shared_origin_ = settings_.origin` |
| Base own clock, ToD | `time_anchored_ == true`, `base_tsf_ == false` |
| Base Jam without sync | `time_anchored_ == false`, new `session_`; on the own clock or, with `base_tsf_`, on the hotspot timeline |
| Base follows | `base_tsf_ == true`, `own_origin_` holds the own-clock origin |

Inputs and precedence:

| Input | Path | Precedence |
|---|---|---|
| `start_timecode` (YAML) | W1; also the default `settings_.origin` (`settings.cpp:22`) and the Jam offset (`base_origin_` in `dev.cpp:289`, `sched.cpp:320`) | lowest: replaced by any restored or adopted settings with `rev > 0` |
| Synced settings (rev, author) | `settings_loop_()` adopts a valid packet of the group from another author if `settings_newer()` (`settings.cpp:91-95`, `core.h:702-705`: higher rev, tie → higher author) | newest revision wins group-wide |
| Jam, synced (receiver following the hotspot, or base with `base_tsf_` and settings sync) | `jam()` posts `JAM` (`sched.cpp:303-309`); the task computes `to_net(now) + base_origin_` if the clock is valid (`dev.cpp:287-295`); `settings_loop_()` turns it into `local_change_()` (`settings.cpp:96-100`) → rev + 1 | a normal local change: rev + 1 |
| Jam, auto receiver following a base | `sync_now()` only (`sched.cpp:299-302`) | does not touch the origin |
| Jam, receiver without settings sync | `sync_now()` only (`sched.cpp:311-314`) | does not touch the origin |
| Jam, base not synced | W3, or re-anchor to ToD if `tod_.on` and time valid (`sched.cpp:315-316`) | base-local |
| time_of_day + UTC offset | group setting in `SettingsPacket::reserved` (`core.h:714-758`); `set_time_of_day()` / `set_utc_offset()` → `set_tod_()` (`settings.cpp:177-202`); adopted with `tod_adopt()` (old firmware's 0 keeps the local value) | as settings |
| ToD anchoring, receiver | `tod_check_()` every 60 s when online receiver with settings enabled, not following a base, host Wi-Fi connected, time valid, net time valid; if more than 2 frames off → `local_change_()`, then rev raised to at least UNIX minutes (`tod_revision`, `core.h:786-789`) and saved again (`status.cpp:197-238`) | wins over manual revisions lower than the current UNIX minute |
| ToD anchoring, base following | same check (`status.cpp:199`), through settings if enabled, else W7 | as above |
| ToD anchoring, base own clock | W2, once per `time_anchored_ == false` (cleared by `jam` `sched.cpp:315`, `base_own_clock_` `:444`, `base_start_tsf_` `:486`, `tod_changed_` `settings.cpp:173`) | overrides start_timecode and Jam on the own clock |
| Base own clock vs group settings | `apply_settings_()` keeps a base's own-clock origin (`settings.cpp:38-43`); a base on its own clock does not run `settings_loop_()` at all (`settings_enabled_()` needs `base_tsf_`, `dev.h:373`) | own clock never takes the group's origin |

Persistence:

| What | Saved | Line |
|---|---|---|
| `settings_` (including origin, ToD) | on every `apply_settings_(…, true)` (adopted or local change) and on the `tod_check_` revision bump; `reset_settings()` saves rev 0 | `settings.cpp:51`, `status.cpp:234`, `settings.cpp:208` |
| restored at boot | only if `settings_member_()`, valid for the group and `rev > 0` | `settings.cpp:27-30` |
| base own-clock origin (W2, W3, W4), `own_origin_` | not saved: after a reboot the base starts again at `start_timecode` (or ToD) | — |

Propagation:

| Path | What | Line |
|---|---|---|
| Base beacon, every 100 ms | `session_`, `shared_rate_`, `shared_origin_`, `prev_tx_net` (on the hotspot timeline converted with `nm_*`) | `radio.cpp:247-269` |
| Settings broadcast, every 1 s | online receivers (`wifi_phase_()` and connected), hosted base when connected, following and settings enabled; stand-alone devices never send (`own_wifi_` return) | `settings.cpp:101-125` |
| Settings receive | ESP-NOW `recv_cb_` (online, auto / audio / espnow radios) and promiscuous action frames during windows (`radio.cpp:173-178`) | `settings.cpp:72-79` |

## 3. State members of `LtcDevice`

Boolean and enum state (`dev.h`). "loop" = main loop, including runtime API calls.

| Member | Meaning | Written by | Read by |
|---|---|---|---|
| `audio_rx_` | receiver with audio on: radio stays on, 10 s windows | `start` `dev.cpp:56`, `audio_start_` failure `radio.cpp:282` | `node_schedule_`, `radio_on_/off_`, `go_low_power_`, `recv_cb_` |
| `audio_tx_` | base with audio on | `dev.cpp:55`, `radio.cpp:282` | `send_cb_`, `send_beacon_`, `base_espnow_down_`, `base_manager_` probe, `settings_loop_`, `audio_rate_` |
| `tx_busy_` | one ESP-NOW frame in flight (lock) | `tx_acquire_/release_`, `send_cb_` | `tx_acquire_` |
| `tx_kind_` | kind of the frame in flight | `tx_acquire_` | `send_cb_` |
| `win_needs_span_` | window must measure the rate (task → loop) | task `dev.cpp:272` | `node_schedule_` `sched.cpp:29` |
| `streaming_` | RMT stream running (task) | task | task |
| `radio_ready_` | Wi-Fi driver initialised (or host's) | `radio_init_` `radio.cpp:22` | `radio_on_` `radio.cpp:67` |
| `radio_on_flag_` | receiver: window / low-power radio on; base: set once at boot | `radio_on_`, `radio_off_` | `radio_on_/off_`, `send_beacon_`, `read_temperature_`, `state_text_`, `win_radio_active_` |
| `own_wifi_` | no host Wi-Fi: the device drives the radio | `start` `dev.cpp:35` | everywhere |
| `hs_bssid_known_` (volatile) | hotspot BSSID known: capture matches by BSSID, else by SSID | `radio_on_`, `promisc_cb_`, `forget_bssid_`, `win_radio_on_` | `promisc_cb_`, `go_low_power_`, probe end |
| `hs_channel_known_` | receiver: hotspot channel known, no scan; base: hotspot heard / found | `radio_on_`, `node_schedule_` (5 places), `base_manager_`, `base_own_clock_` | `radio_on_`, `node_schedule_`, `base_manager_`, `base_radio_up_` |
| `low_battery_` | below warning voltage | `battery_check_` | `snapshot` |
| `client_seen_` | an API client connected during this online period | `power_manager_`, `settings_changed_`, `go_online_` | `power_manager_` |
| `synced_` (lock) | clock synced within max age | task | `snapshot`, LED, stats |
| `model_learned_` (lock) | temperature model learned | task | `save_model_`, stats |
| `window_result_` (lock, int) | 0 pending, 1 ok, -1 failed | task, `node_schedule_` | `node_schedule_` |
| `win_state_` (enum) | sync window IDLE / OPEN / CLOSING | `node_schedule_` | `node_schedule_`, `power_manager_`, `base_manager_` |
| `ever_synced_` | first window succeeded (since boot or since the base started to follow) | `node_schedule_`, `base_start_tsf_` | `node_schedule_`, `power_manager_`, `go_low_power_` |
| `sync_now_` | open a window now | `sync_now()`, `node_schedule_` | `node_schedule_` |
| `time_anchored_` | base own clock anchored to the time of day | `master_timebase_`, `jam`, `base_own_clock_`, `base_start_tsf_`, `tod_changed_` | `master_timebase_` |
| `started_` | `start()` succeeded | `start` | `start`, `loop` |
| `wifi_off_pending_` | hybrid booted to low power: disable the host's Wi-Fi once | `start`, `loop` | `loop` |
| `following_` (enum, task) | auto: what the last good window followed | `follow_` | task, `follow_` |
| `following_shared_` (enum, lock) | copy for loop | `follow_` | `jam`, `radio_on_`, `tod_check_`, `state_text_`, loop log |
| `win_tsf_` (task) | current window has hotspot samples | task | task |
| `follow_changed_` (lock) | log the follow switch | `follow_`, `loop` | `loop` |
| `base_tsf_` | base disciplines its clock to the hotspot | `base_start_tsf_`, `base_own_clock_` | `loop`, `master_timebase_`, `jam`, `base_manager_`, `apply_settings_`, `settings_enabled_`, `tod_check_`, `read_temperature_`, `state_text_` |
| `base_tsf_shared_` (volatile, lock) | copy for the beacon timer | task `BASE_FOLLOW` / `BASE_OWN` | `send_beacon_` |
| `base_own_radio_` | hosted base switched the host's Wi-Fi off and runs the radio | `base_manager_`, `base_reconnect_` | `base_manager_`, `win_radio_on_/off_`, `settings_loop_` |
| `espnow_up_` | base: ESP-NOW initialised with the broadcast peer | `radio_on_` master path, `base_espnow_up_/down_` | `send_beacon_`, `espnow_send_`, `settings_loop_` |
| `capture_on_` | base: promiscuous capture on | `win_radio_on_/off_` | `win_radio_active_`, `read_temperature_` |
| `probe_listen_` (volatile) | base probe by listening (no samples) | `base_manager_` | `promisc_cb_`, `base_manager_` |
| `nm_valid_` (lock) | net-time snapshot valid | task | `send_beacon_`, `net_time`, `net_now_` |
| `hybrid_` | hybrid receiver | `start` | many |
| `online_` | hybrid receiver online | `start`, `go_online_`, `go_low_power_` | `wifi_phase_`, `power_manager_`, `loop`, `state_text_`, API |
| `want_online_` | go online at the next idle loop | `go_online`, `set_power_mode`, `power_manager_` | `power_manager_` |
| `keep_bssid_` | trust the BSSID learned while online in the first low-power windows | `go_low_power_`, `go_online_`, `forget_bssid_` | `radio_on_` |
| `charging_`, `ota_active_` | hold online (and `charging_`: no battery cutoff) | API | `power_manager_`, `battery_check_` |
| `power_mode_` (enum) | hybrid / low_power / always_online | `apply_config_`, `start`, `set_power_mode` | `always_online_()`, `low_power_mode_()` |
| `ssid_configured_` | hotspot SSID from YAML (wins over learned) | `start` | `go_low_power_`, `base_manager_` |
| `inbox_flag_` (lock) | a settings packet waits | `receive_settings_`, `settings_loop_` | `settings_loop_` |
| `jam_pending_` (lock) | the task computed a Jam origin | task `JAM`, `settings_loop_` | `settings_loop_` |
| `espnow_online_` | receiver: ESP-NOW up on the host's connection | `espnow_online_start_/stop_` | same, `settings_loop_` |

Counters that act as state: `base_fail_` (failed first windows of a base), `rearm_` (auto re-arms), `scan_skip_` (auto scan every 6th window), `low_count_` (low readings), `led_state_`, `pending_level_` (task), `session_` (timeline id), `last_probe_ms_` (0 = never probed).

## 4. Findings

Not fixed here. Each says why it is suspicious; "unclear" means the code alone does not decide it.

**Contradictions**

1. **A base never feeds temperature to its clock.** `read_temperature_()` requires `!radio_on_flag_ && !capture_on_` (`status.cpp:16`). A base sets `radio_on_flag_ = true` in `radio_on_()` at boot (`radio.cpp:122`, called `dev.cpp:175`) and nothing clears it for a base (`radio_off_()` is only called on receiver paths). So a base following the hotspot (`base_tsf_`) has `temperature_compensation` silently off. `win_radio_active_()` (`dev.h:328`) shows the intended split (base uses `capture_on_`).
2. **`radio_on_flag_` on a base means "ESP-NOW init succeeded at boot".** If `esp_now_init()` fails in the boot `radio_on_()` (`radio.cpp:102-105`), the flag stays false and `send_beacon_()` returns early forever (`radio.cpp:248`), even after `base_espnow_up_()` later brings ESP-NOW up (`sched.cpp:397-414`, it returns early because `espnow_up_` is checked, not the flag). Whether `esp_now_init()` can fail there (hosted base, host's Wi-Fi not started) is unclear from the code.
3. **Going online from low power lasts 60 s, not the online time.** `power_manager_()` always calls `go_online_(now + 60000)` (`sched.cpp:166`), but `set_power_mode("hybrid")` says "online for the regular online time" (`sched.cpp:261`) and `go_online()` extends by `online_timeout_ms_` only when already online (`sched.cpp:270-271`).
4. **Jam with time_of_day on is undone within a minute on synced nodes.** `jam()` on a settings-enabled node sets the origin to `start_timecode` (`sched.cpp:303-309`, `dev.cpp:289`); `tod_check_()` then finds it more than 2 frames off and re-anchors (`status.cpp:217-236`) at its next 60 s check. The base's own-clock path explicitly re-anchors instead (`sched.cpp:316`); the synced path has no such guard. The header says Jam on a master "re-takes the time of day" (`dev.h:94`), so a receiver's Jam with ToD on is at best a temporary jump.
5. **`set_fps()` on a receiver without settings sync does nothing to the output.** With `settings_enabled_()` false and role NODE it only sets `rate_` (`sched.cpp:344`); no `TIMEBASE` is posted (that is only done for MASTER, `sched.cpp:345-357`) and `shared_rate_` is unchanged, so `get_fps()` reports a rate the LTC does not use. For source espnow the rate comes from base beacons anyway.
6. **fps changed on a base on its own clock is not in `settings_`.** `set_fps()` on a base with `!base_tsf_` (settings not enabled) changes `rate_` / `shared_rate_` only (`sched.cpp:344-357`). When it later follows the hotspot, `base_start_tsf_()` uses `rate_` for its output (`sched.cpp:482`) but broadcasts the stale `settings_` (`settings.cpp:103-112`), so hotspot receivers keep the old fps while the base's beacons carry the new one. Same for `set_tod_()` without settings (`settings.cpp:183`: written to `settings_.reserved` without a revision, so no other node adopts it) and `set_resync_minutes` / `set_online_minutes` (`settings.cpp:148-151`, `:159-162`: local only, not persisted).
7. **The header comment on settings membership does not match the code.** `dev.h:368-369` says members are "receivers that follow the hotspot timeline"; `settings_member_()` (`dev.h:370-372`) includes auto receivers while they follow a base, and they keep adopting / sending the group's settings then (their `TIMEBASE` is dropped, `dev.cpp:326`).

**Dead or redundant**

8. `hears_base_()` (`dev.h:310`) is never called.
9. `BeaconPairer::take_session_changed()` (`core.h:661-665`) is never called by the device layer; a session change has no effect beyond the pairer reset.
10. Mirrored flags: `base_tsf_` / `base_tsf_shared_` and `following_` / `following_shared_` are two copies of one state, updated at different moments (loop immediately, task when it handles the event). Between `base_start_tsf_()` and the task handling `BASE_FOLLOW`, the beacon timer still sends with `base_tsf_shared_ == false` and the new `shared_origin_` (hotspot-timeline origin on the own-clock net) — unclear whether receivers can see one such beacon.
11. `hs_channel_known_` has two meanings: receiver "no scan needed" and base "hotspot heard / found". It has 11 write sites (section 3) across `radio_on_`, `node_schedule_`, `base_manager_` and `base_own_clock_`.
12. `is_online()` returns `!hybrid_ || online_` (`dev.h:100`): true for a stand-alone receiver that is never online.
13. ESP-NOW on a receiver has two owners: `espnow_online_start_()` is called from `radio_on_()` (source espnow online, or audio, `radio.cpp:46`, `:63`) and from `settings_loop_()`, and `settings_loop_()` stops it whenever not online (`settings.cpp:116-118`). With source wifi + audio, a disconnect stops the audio ESP-NOW while `radio_on_flag_` stays true; it comes back only when `settings_loop_()` sees the connection again. Low-power `radio_on_()` also calls `esp_now_init()` directly (`radio.cpp:93`, `:102`) without `espnow_online_`.

**Unclear or likely wrong combinations**

14. **Hosted base that cannot measure beacons oscillates.** Connected → `base_start_tsf_()` (output stopped, new session, beacons silent until measured) → 3 failed initial windows (≥ 27 s) → `base_own_clock_()` (another session, output restarts) → 60 s later `base_start_tsf_()` again (`sched.cpp:519`, `:72-77`, `:438`). Each cycle makes ESP-NOW receivers jump twice and leaves ~30 s without LTC on the base.
15. **A base that has followed once never returns to its own clock.** `base_own_clock_()` is only reached while `!ever_synced_` (`sched.cpp:69`). After a hotspot loss the base free-runs on the hotspot timeline indefinitely (`state_text_` "hotspot lost, free-run").
16. **A following base with audio scans channels every minute after losing the hotspot.** The listen probe is only used when `audio_tx_ && !base_tsf_` (`sched.cpp:562`); with `base_tsf_` and `hs_channel_known_ == false` (set by `sched.cpp:115`) a stand-alone or own-radio base runs the blocking scan (`sched.cpp:571-583`), leaving the broadcast channel for ~2 s every 60 s — the exact cut the listen probe was added to avoid.
17. **Order of failure branches for a base.** The `source == HOTSPOT && !hs_channel_known_` branch (`sched.cpp:62`) is checked before the base branch (`sched.cpp:69`) and does not check the role. A base's `cfg_.source` defaults to `hotspot` (`__init__.py:194`). `hs_channel_known_` is set just before `base_start_tsf_()` (`sched.cpp:508`, `:544`, `:573`), except on a hosted base when `esp_wifi_sta_get_ap_info()` fails (`sched.cpp:506`); then a failing base would retry every 5 s without counting `base_fail_` and never return to its own clock. Nothing enforces the order.
18. **Hybrid low-power boot: the first window races the host's Wi-Fi.** `next_win_ms_` starts at 0, so the first `loop()` opens a window (`sched.cpp:14`) and `radio_on_()` starts the radio and may scan (`radio.cpp:69-84`) while the host's Wi-Fi from boot is still connecting; `wifi_disable()` follows ≥ 100 ms later (`dev.cpp:480-483`) and may stop the radio mid-window. What `WiFiComponent::disable()` does to a running capture is not visible here.
19. **Hybrid / hosted "hotspot" is whatever AP the host connects to.** Online windows sniff the connected AP (`radio.cpp:50-66`) and `go_low_power_()` adopts its SSID as the hotspot (`sched.cpp:172-177`); a hosted base follows its AP (`sched.cpp:503-519`). If `wifi:` points at a router instead of the phone hotspot, online and low-power windows follow different timelines. Unclear whether this is supported.
20. **Auto receiver online without settings sync hears no base.** Online `radio_on_()` starts ESP-NOW only for audio (`radio.cpp:63`); base beacons arrive only through `espnow_online_` from `settings_loop_()`, which needs settings sync. So an online auto receiver with `settings_sync: false` can only follow the hotspot.
21. **Blocking scans in `loop()`.** `hotspot_find_channel_()` blocks ~2 s (`radio.cpp:150`, 13 channels × 150 ms) from `radio_on_()` and `base_manager_()`; everything else in `loop()` (LED, power manager, settings, ESPHome) waits. The LTC task is not affected.
22. **Own-clock ToD is anchored once.** `master_timebase_()` anchors when `!time_anchored_` and then never re-checks (`sched.cpp:277`), unlike `tod_check_()` every 60 s on the hotspot timeline; the own clock drifts from the time of day by its crystal error. Unclear whether intended.
23. **Two flash writes per ToD anchoring.** `tod_check_()` calls `local_change_()` (saves, `settings.cpp:51`) and then saves again with the raised revision (`status.cpp:232-235`).
24. **Audio receiver always shows "syncing".** `state_text_()` reports "syncing" whenever `radio_on_flag_` (`status.cpp:74-75`), which is permanently true with `audio_rx_`.

**Races between loop() and callbacks / tasks**

25. `promisc_cb_()` (Wi-Fi task) reads `hotspot_ssid_` (a `std::string`) and reads / writes `hs_bssid_` without a lock (`radio.cpp:181-191`), while `loop()` assigns `hotspot_ssid_` (`sched.cpp:173`, `:511`) and writes `hs_bssid_` (`radio.cpp:55`, `sched.cpp:374`). `go_low_power_()` assigns the SSID before it turns an audio receiver's capture off (`sched.cpp:173` vs `:180`). Normally `hs_bssid_known_` is true in those moments so the string is not read, but nothing guarantees it; a reallocation during a read would be a use-after-free.
26. `send_beacon_()` (timer task) reads `session_` outside `lock_` (`radio.cpp:254`) and the origin inside it, so a beacon can pair a new session with the old origin or the reverse (writers: `jam` `sched.cpp:321`, task `dev.cpp:308`, `:320`). It also reads `radio_on_flag_`, `espnow_up_` without the lock; `base_espnow_down_()` stops the timer first (`sched.cpp:418`), which covers `espnow_up_`.
27. `base_espnow_down_()` waits at most 50 ms for an audio frame in flight (`sched.cpp:419`) and deinitialises ESP-NOW even if it did not get the slot; the audio task can then call `esp_now_send()` during or after deinit (it checks `espnow_up_` without the lock, `radio.cpp:349`).
28. Plain fields read across contexts without the lock (benign on a 32-bit CPU but not formally synchronised): `follow_changed_` (`dev.cpp:473`), `following_shared_` (`radio.cpp:81`, `sched.cpp:299`, `status.cpp:201`, `:79`), `resync_ms_` in the task (`dev.cpp:356`, written by `apply_settings_` and the setters).

## What could not be determined from the code

- Whether `esp_now_init()` succeeds in the boot `radio_on_()` of a hosted base (finding 2), and what ESPHome's `WiFiComponent::disable()` does to a running capture (finding 18).
- Whether following a non-hotspot AP (router) is a supported setup (finding 19), and whether the own-clock ToD anchoring is meant to be one-shot (finding 22).
- Whether receivers can see a beacon sent between `base_start_tsf_()` and the task handling `BASE_FOLLOW` (finding 10).
