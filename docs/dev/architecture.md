# Device layer architecture and state

How the device layer (`LtcDevice`) keeps its state: which task runs what, who owns the radio, where the timecode comes from and who sets its origin. Everything here is read from the code as of commit `5451505` (2026-12-21), updated for the fixes of #53; references are `file:line` in `components/ltc_gen/` after #53. Where the code does not make the behaviour clear, this document says so instead of guessing. Written for issue #46; the findings at the end feed the mode inventory (#47) and the refactors (#48–#50).

**Mode reductions (#56):** `source: wifi` (now `ap` + `power_mode: always_online`) and `source: espnow` (now `auto`) are gone from the device layer, settings sync is always on (`settings_member_()` removed: every device is a member), temperature compensation is automatic and the temperature model always saved. The states and paths this removed are marked **Removed (#56)** below; their `file:line` references point at the code before #56. Stored values: a saved source 1 (`espnow`) loads as `auto`, 2 (`wifi`) as `ap` with power mode `always_online`, and the new value is saved once (`ltc_params::migrate_source()`, `start()`).

Files: [ltc_device.h](../../components/ltc_gen/ltc_device.h), [ltc_device.cpp](../../components/ltc_gen/ltc_device.cpp) (start, real-time task, `loop()`), [ltc_device_radio.cpp](../../components/ltc_gen/ltc_device_radio.cpp) (radio, callbacks, beacon timer, audio link), [ltc_device_sched.cpp](../../components/ltc_gen/ltc_device_sched.cpp) (timebase, jam / fps, role / source / audio; until #58 also sync windows, hybrid power and base manager, now [ltc_device_window.cpp](../../components/ltc_gen/ltc_device_window.cpp), [ltc_device_power.cpp](../../components/ltc_gen/ltc_device_power.cpp), [ltc_device_base.cpp](../../components/ltc_gen/ltc_device_base.cpp)), [ltc_sched.h](../../components/ltc_gen/ltc_sched.h) (scheduler decisions, #49), [ltc_device_settings.cpp](../../components/ltc_gen/ltc_device_settings.cpp) (settings sync, time of day settings), [ltc_device_status.cpp](../../components/ltc_gen/ltc_device_status.cpp) (temperature, state text, `tod_check_()`, battery), [ltc_device_priv.h](../../components/ltc_gen/ltc_device_priv.h); shared core [ltc_core.h](../../components/ltc_gen/ltc_core.h).

Names: role `NODE` = receiver, role `MASTER` = base (`ltc_device.h:35`, YAML names in `__init__.py:79`).

Short file names below: `dev.cpp` = `ltc_device.cpp`, `radio.cpp`, `sched.cpp`, `settings.cpp`, `status.cpp` = `ltc_device_<name>.cpp`, `dev.h` = `ltc_device.h`, `core.h` = `ltc_core.h`.

## 1. Overview

### Threads and contexts

| Context | Entry | Runs | Owns |
|---|---|---|---|
| Real-time LTC task (`ltc_gen`, priority `configMAX_PRIORITIES - 3`) | `task_()` `ltc_device.cpp:236`, created `ltc_device.cpp:186` | Blocks on queue `q_` (20 ms timeout) for `Event`s; feeds `engine_` (clock samples, windows, timebase, temperature); starts / stops / refills the RMT stream (`:336-352`); publishes `stats_`, `synced_`, model and net-time snapshot `nm_*` under `lock_` every iteration (`:354-379`) | `engine_`, `pairer_`, `streaming_`, `following_`, `win_tsf_`, `level_` (via `build_channel_`) |
| Main loop | `loop()` `ltc_device.cpp:471`; called by ESPHome `LtcGen::loop()` (`ltc_gen.cpp:94`) or the native main task every ~10 ms (`firmware/idf/main/main.cpp:126`) | In order: follow log, `wifi_off_pending_`, `node_schedule_()` (receiver, or base with `base_on_ap_`), `base_manager_()` (base), `tod_check_()`, `power_manager_()` (hybrid), `settings_loop_()` (settings enabled), `base_timebase_()` (base), LED, battery, temperature, stats log, model save (`:474-526`). All runtime API calls (`set_fps`, `jam`, `set_power_mode`, ...) also run here: ESPHome entities and the native console (`console.cpp`, "run_in_main") call from the loop task. | Almost every flag in section 4 |
| RMT ISR | `rmt_done_cb_()` `ltc_device.cpp:200` | PPS pin, `FRAME_DONE` event | `isr_done_` |
| Wi-Fi task: promiscuous capture | `promisc_cb_()` `ltc_device_radio.cpp:180` | Action frames → `receive_settings_()` (`:187-192`); beacons of the AP → `TSF_SAMPLE` (`:217-223`); learns `ap_bssid_` by SSID (`:195-215`); drops samples while `probe_listen_` (`:216`) | writes `ap_bssid_`, `ap_bssid_known_` |
| Wi-Fi task: ESP-NOW receive | `recv_cb_()` `ltc_device_radio.cpp:226` | Audio packets → audio engine; settings packets → `receive_settings_()`; base beacons → `BEACON` (receivers only, `:243`) | — |
| Wi-Fi task: ESP-NOW send done | `send_cb_()` `ltc_device_radio.cpp:252` | Stamps the send time of the last beacon (`tx_stamp_`), frees `tx_busy_` | `tx_stamp_*`, `tx_busy_` (under `lock_`) |
| esp_timer task: beacon timer (base only, 100 ms) | `beacon_timer_cb_` → `send_beacon_()` `ltc_device_radio.cpp:269-299`; created `ltc_device.cpp:177-182`, stopped / started by `base_espnow_down_/up_` (`ltc_device_sched.cpp:432`, `:427`) | Broadcasts `Beacon{session_, shared_rate_, shared_origin_, seq_, prev_tx_net}` | `seq_`, `last_sent_seq_` |
| Audio task (`ltc_audio_tx` / `ltc_audio_rx`, `ltc_audio.cpp:89`, `:217`) | `AudioEngine` via the `Link` interface | Calls `net_time()`, `timeline_id()`, `send()` (`ltc_device_radio.cpp:318-337`) | — |

Shared data between these contexts goes through `lock_` (a `portMUX`; since #53 also `ap_bssid_`, the SSID copy `ap_ssid_raw_`, `espnow_up_` and `session_` in beacons), the event queue, or `volatile` flags (`ap_bssid_known_`, `probe_listen_`, `base_on_ap_shared_`, `pending_level_`, `pps_flag_`, `isr_done_`). Several plain fields are also read across contexts without the lock; see the findings.

### Host interface

`Host` (`ltc_device.h:42-58`) is what the surrounding firmware provides. `own_wifi_ = !host_->owns_wifi()` (`ltc_device.cpp:35`) decides the build flavour for everything below.

| Method | ESPHome (`EspHomeHost`, `ltc_gen.cpp:50-76`) | Native (`NativeHost`, `firmware/idf/main/native_host.{h,cpp}`) | Used by the device at |
|---|---|---|---|
| `owns_wifi()` | `true` with `wifi:` (`USE_WIFI`), else `false` | `true` only when a Wi-Fi network is configured | `ltc_device.cpp:35` |
| `wifi_enable()` | `WiFiComponent::enable()` | STA, start, connect, retry every 2 s | `go_online_` `sched.cpp:212`, `base_reconnect_` `sched.cpp:455` |
| `wifi_disable()` | `WiFiComponent::disable()` | disconnect, `esp_wifi_stop()` | `loop()` `ltc_device.cpp:483`, `go_low_power_` `sched.cpp:189`, `base_manager_` `sched.cpp:555` |
| `wifi_connected()` | `is_connected()` | associated with IP | `power_manager_`, `base_manager_`, `settings_loop_`, `tod_check_` |
| `time_valid()` | time component valid | year >= 2019 (SNTP) | `base_timebase_`, `jam`, `tod_check_` |
| `client_connected()` | API client connected | always `false` | `power_manager_` `sched.cpp:149` |
| `before_deep_sleep()` | safe shutdown hooks | stop reconnecting | `low_battery_shutdown_` `status.cpp:184` |

### Configurations derived at boot (`start()`, `dev.cpp:27-190`)

| Derived | Rule | Line |
|---|---|---|
| role / source / audio | YAML, overridden by the per-node flash value (applied at boot only) | `dev.cpp:38-40` |
| ~~receiver with source `wifi` but no host Wi-Fi~~ | ~~forced to `ap`~~ **Removed (#56).** Saved `wifi` / `espnow` are migrated instead | `dev.cpp:41-44` |
| `audio_tx_` / `audio_rx_` | audio on and base / receiver | `dev.cpp:55-56` |
| `hybrid_` | `!own_wifi_ && NODE` (before #56 also `source != WIFI`) | `dev.cpp:68` |
| `power_mode_` | YAML, then flash (`POWER_MODE`, else old `ALWAYS_ONLINE` key); only loaded for hybrid | `dev.cpp:80-84` |
| `online_` at boot | always_online, or `hybrid_starts_online(first_online, source_ready_())` = `first_online > 0 \|\| ssid unknown` (`core.h:857`); `first_online = 0` in low_power mode | `dev.cpp:87-89` |
| radio driver | `radio_init_()` always (before #56: not for a receiver with source `wifi`) | `dev.cpp:174` |
| base radio | `radio_on_()` at boot and the 100 ms beacon timer | `dev.cpp:175-183` |

The resulting device kinds (input combinations for #47):

| Kind | Condition | Radio owner |
|---|---|---|
| Hybrid receiver | host Wi-Fi, receiver, source ap / auto | host while online, device in low power |
| ~~Wi-Fi receiver~~ | ~~host Wi-Fi, receiver, source wifi~~ | **Removed (#56):** a hybrid receiver with `power_mode: always_online` |
| Stand-alone receiver | no host Wi-Fi (native without network, ESPHome without `wifi:`), source ap / auto | device |
| Hosted base | host Wi-Fi, base | host, or device after `BASE_NO_WIFI_MS` without a connection (`base_own_radio_`) |
| Stand-alone base | no host Wi-Fi, base | device |

`power_mode` only exists for hybrid receivers: `set_power_mode()` returns false otherwise (`sched.cpp:256`).

## 2. State diagrams

### 2a. Radio and power

Three diagrams: the receiver's power states, the sync window that runs inside them, and the base.

**Scheduler (#49, #58).** Since the refactor the decisions are plain functions in [ltc_sched.h](../../components/ltc_gen/ltc_sched.h) (no ESP-IDF: `window_due` / `window_should_end` / `window_close`, `online_step` / `should_go_online`, `base_step` / `base_connected_follow` / `base_found`), and every radio change is performed in [ltc_device_radio.cpp](../../components/ltc_gen/ltc_device_radio.cpp). The radio's owner is one explicit state, `radio_state_` (`ltc_sched::RadioState`); the window radio (`win_radio_`) and a base's listen probe (`probe_listen_`) run on top of it without changing the owner. The `file:line` references in 2a below are from before the refactor (`sched.cpp` = the old `ltc_device_sched.cpp`); the functions keep their names and now live in `ltc_device_window.cpp` (`node_schedule_`), `ltc_device_power.cpp` (`power_manager_`, `go_online_`, `go_low_power_`, `power_boot_step_`), `ltc_device_base.cpp` (`base_manager_`, `base_probe_`, `base_follow_ap_`) and `ltc_device_radio.cpp` (`radio_on_/off_`, `win_radio_on_/off_`, `base_espnow_up_/down_`, `base_radio_up_`, `radio_enter_`).

| `RadioState` | Diagram state | Radio owner |
|---|---|---|
| `STANDALONE` | 2a-1 Stand-alone (receiver) | device, radio per window |
| `ONLINE` | 2a-1 Online | host Wi-Fi |
| `LOW_POWER` | 2a-1 Low power (with `wifi_off_pending_`: Wi-Fi off pending) | device, radio per window (audio: stays on) |
| `BASE_HOSTED` | 2a-3 Hosted, not connected / connected | host Wi-Fi; ESP-NOW on its channel |
| `BASE_OWN_RADIO` | 2a-3 Own radio (probes on top) | device, broadcast channel |
| `BASE_STANDALONE` | 2a-3 Stand-alone (probes on top) | device since boot |

| Transition | Performed by `radio_enter_()` (order of steps unchanged) | Called from |
|---|---|---|
| boot | `start()`: `boot_radio_state()`; a base runs `base_radio_boot_()` (stand-alone: start, PS none, channel; ESP-NOW + peer) | `start()` |
| `LOW_POWER` → `ONLINE` | `radio_off_()` (low-power path), state, `wifi_enable()` | `go_online_()` |
| `ONLINE` → `LOW_POWER` | audio: `radio_off_()` (online path); `espnow_online_stop_()`, state, `wifi_disable()` | `go_low_power_()` |
| `LOW_POWER` (Wi-Fi off pending) | `radio_boot_wifi_off_()` = `wifi_disable()` once, 100 ms after boot | `power_boot_step_()` |
| `BASE_HOSTED` → `BASE_OWN_RADIO` | `win_radio_off_()`, `base_espnow_down_()`, `wifi_disable()`, state, `base_radio_up_()` | `base_manager_()` (`OWN_RADIO`) |
| `BASE_OWN_RADIO` → `BASE_HOSTED` | `base_espnow_down_()`, `esp_wifi_stop()`, state, `base_lost_ms_`, `wifi_enable()` (was `base_reconnect_()`) | `base_manager_()` (`RECONNECT`, probe heard / found) |
| channel | `set_channel_()` (base probe result, end of a failed background measurement; receiver searching for a base, #17) | `base_manager_()`, `base_probe_()`, `hop_for_base_()` |

Any other transition is refused with an error log (`radio_transition_ok()`).

#### 2a-1. Receiver: online / low power

```mermaid
stateDiagram-v2
    [*] --> Boot
    state "start()" as Boot
    state "Stand-alone, windows on own radio" as Standalone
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
    Boot --> Online : hybrid and online_ at boot
    Boot --> WifiOffPending : hybrid and not online_ at boot
    WifiOffPending --> LowPower : loop after 100 ms, wifi_disable, first window 500 ms later
    Online --> LowPower : go_low_power_, radio_enter_(LOW_POWER) (timeout, no network, no client)
    LowPower --> Online : go_online_, radio_enter_(ONLINE) (hold or want_online_)
    Online --> Online : hold extends online_until_ (charging, OTA, always_online, USB)
```

The window states (`LpWindow`, and the same windows while `Online`, `Standalone`) are in 2a-2. The former "Wi-Fi source, always associated" state was removed in #56 (it is `Online` held by `always_online`).

| State | Represented by | Radio owner, what is on |
|---|---|---|
| Stand-alone | `own_wifi_ == true`, `hybrid_ == false`, role NODE | Device: `radio_on_()` starts the Wi-Fi driver per window (`radio.cpp:71-76`) and stops it after (`radio.cpp:141`, `:145`) |
| ~~Wi-Fi source~~ | ~~`cfg_.source == WIFI`, `hybrid_ == false`; `wifi_phase_()` always true~~ **Removed (#56).** `wifi_phase_()` is now `hybrid_ && online_` | — |
| Online | `hybrid_ && online_` (`wifi_phase_()` true) | Host Wi-Fi associated. Windows sniff the connected AP's beacons on its channel (`radio.cpp:50-69`); ~~source espnow listens with ESP-NOW on the AP channel instead (`radio.cpp:38-49`)~~ (removed in #56: auto captures the AP and listens to ESP-NOW); ESP-NOW for settings via `espnow_online_` (`settings.cpp:116-128`) |
| Wi-Fi off pending | `wifi_off_pending_ == true` (set `dev.cpp:92`) | Host Wi-Fi still running from boot; cleared in `loop()` once `now - boot_ms_ >= 100` (`dev.cpp:481-490`) |
| Low power, radio off | `hybrid_ && !online_ && !radio_on_flag_`, `win_state_ == IDLE` | Nothing: host Wi-Fi disabled, `esp_wifi_stop()` |
| Low power, window | `radio_on_flag_ == true`, `win_state_ != IDLE` | Device: `esp_wifi_set_mode(STA)` + `esp_wifi_start()` (`radio.cpp:72-76`), passive scan if channel unknown (`radio.cpp:82-87`), promiscuous on `channel_`; ESP-NOW receive for auto / audio (`radio.cpp:95-98`); ~~or for source espnow (`radio.cpp:103-126`)~~ (removed in #56: that path is base-only now) |
| Low power, audio | `audio_rx_ && radio_on_flag_` between windows | Device; radio not turned off after a good window (`sched.cpp:53`), windows every `AUDIO_RESYNC_MS` = 10 s (`sched.cpp:61-62`, `priv.h:28`) |

| Transition | Trigger / condition | Function (file:line) |
|---|---|---|
| Boot → Online / Wi-Fi off pending | `online_ = always_online_() \|\| hybrid_starts_online(...)`; `wifi_off_pending_ = !online_` | `start()` `dev.cpp:88-92` |
| Wi-Fi off pending → Low power | first `loop()` at least 100 ms after boot, and still `!online_`; `node_schedule_()` does not run while `wifi_off_pending_`, and the first window is pushed to at least 500 ms after `wifi_disable()` (#53, finding 18) | `loop()` `dev.cpp:481-490` |
| Online → Low power | `online_until_ms_` reached, or no Wi-Fi connection for `OFFLINE_GRACE_MS` = 120 s, or no API client for `online_idle_ms`; all only with `win_state_ == IDLE` and `can_sleep = ever_synced_ \|\| source_ready_()`, and no hold | `power_manager_()` `sched.cpp:142-164` → `go_low_power_()` `sched.cpp:175-193` |
| Low power → Online | hold (`charging_`, `ota_active_`, always_online, USB host) or `want_online_`, with `win_state_ == IDLE`; online until `now + max(online_timeout_ms_, 60 s)` when `want_online_` (Go Online, power mode), else `now + 60 s` (hold only; the hold keeps extending it) | `power_manager_()` `sched.cpp:165-172` → `go_online_()` `sched.cpp:203-214` |
| Online, hold | extends `online_until_ms_` to at least now + 60 s | `sched.cpp:143-145` |
| Online, shorten | `enter_low_power()` sets `online_until_ms_ = now` (and leaves always_online) | `sched.cpp:216-220` |
| Online, shorten / extend | `set_power_mode(low_power / hybrid)` → `now + after_change_ms`; any setting change → `settings_changed_()` → `now + after_change_ms` | `sched.cpp:265-269`, `settings.cpp:217-220` |
| Low power → want online | `go_online()` (`sched.cpp:274-280`), `set_power_mode(always_online / hybrid)` (`sched.cpp:263-267`) | sets `want_online_` |
| go_low_power_ side effects | saves the learned SSID if not configured (`sched.cpp:177-183`); `keep_bssid_ = ap_bssid_known_`; audio: `radio_off_()` first; `espnow_online_stop_()`; `online_ = false`; `wifi_disable()`; `next_win_ms_ = sched_.on_low_power(...)` (`core.h:837-841`); audio: window in 1 s | `sched.cpp:175-193` |
| go_online_ side effects | `radio_off_()` (still with `online_ == false`, so the low-power path), `online_ = true`, `keep_bssid_ = false`, `client_seen_ = false`, `wifi_enable()`, next window in 15 s | `sched.cpp:203-214` |

Every place that turns the receiver's radio on or off:

| Action | Where |
|---|---|
| `radio_on_()` | `win_radio_on_()` `sched.cpp:377` (from `node_schedule_` `sched.cpp:17`, `:93`) |
| `radio_off_()` | `win_radio_off_()` `sched.cpp:400` (from `sched.cpp:53`, `:65`, `:74`, `:115`); directly `sched.cpp:90` (auto re-arm), `go_low_power_` `sched.cpp:186` (audio), `go_online_` `sched.cpp:206` |
| `esp_wifi_start()` | `radio_on_()` `radio.cpp:74` (stand-alone or hybrid low power) |
| `esp_wifi_stop()` | `radio_off_()` `radio.cpp:141`, `:145`; `low_battery_shutdown_()` `status.cpp:185` |
| host `wifi_enable()` / `wifi_disable()` | `go_online_` `sched.cpp:212` / `loop()` `dev.cpp:483`, `go_low_power_` `sched.cpp:189` |
| promiscuous on / off | `start_beacon_capture_()` `radio.cpp:28-34` from `radio.cpp:64`, `:93` / `radio.cpp:134`, `:139` |
| ESP-NOW init / deinit | `radio.cpp:96`, `:105`, `espnow_online_start_()` `settings.cpp:131-142` (from `radio.cpp:46`, `:65`, `settings.cpp:123`) / `radio.cpp:140`, `:144`, `espnow_online_stop_()` `settings.cpp:144-148` (from `sched.cpp:187`, `settings.cpp:118`) |
| channel scan (blocking, ~2 s) | `ap_find_channel_()` `radio.cpp:157-176` from `radio.cpp:86` |

`radio_on_()` and `radio_off_()` (receivers only since #58; the base's boot path is `base_radio_boot_()`) choose their path from `wifi_phase_()` (= `radio_state_ == ONLINE`) and `cfg_.source` at the time of the call (`radio.cpp:38`, `:50`, `:77`, `:133`, `:138`); nothing records which path turned the radio on. `radio_enter_()` calls `radio_off_()` before it changes `radio_state_` so that the same path is taken.

#### 2a-2. Sync window (`WinState`)

`node_schedule_()` (`sched.cpp:10-126`) runs for every receiver and for a base while `base_on_ap_` or `base_probing_` (`dev.cpp:515`). Times are ms since boot.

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
    Closing --> Idle : base failed 3 times, base_own_clock_ or end background measurement
```

| State | Represented by |
|---|---|
| IDLE | `win_state_ == WinState::IDLE`; next window at `next_win_ms_` (`NodeSchedule::NEVER` = never) |
| OPEN | `win_state_ == OPEN`; `win_start_ms_`, `win_end_ms_`; the task counts `win_samples_`, `win_span_us_` (`status.cpp:107-114`) |
| CLOSING | `win_state_ == CLOSING`; waits for the task's `window_result_` (0 pending, 1 ok, -1 failed) |

| Transition | Condition | Line |
|---|---|---|
| IDLE → OPEN | `sync_now_` or `t >= next_win_ms_`, not while a base's listen probe runs (`probe_listen_`); length `window_ms` after the first sync, else `initial_window_ms` | `sched.cpp:13-25` |
| OPEN → CLOSING | `t >= win_end_ms_` or `window_can_end_early()` (`core.h:851-855`: at least 1.5 s and 12 samples, or 20 samples over 8.5 s when the rate must be measured) | `sched.cpp:26-43` |
| CLOSING → IDLE, ok | radio off unless `audio_rx_`; first success sets `ever_synced_` and restarts the calibration schedule; `next_win_ms_ = sched_.after_success(t, resync_ms_, wifi_phase_() \|\| MASTER)` (calibration at +1, +5, +15 min, then `resync_ms_`; online or base: at most 60 s, `core.h:825-833`); audio: at most 10 s | `sched.cpp:52-62` |
| CLOSING → IDLE, AP not found | receiver, `source == AP && !ap_channel_known_`: radio off, `forget_bssid_()`, retry in 5 s (never synced) or 60 s | `sched.cpp:63-69` |
| CLOSING → OPEN, base | base, never synced, fewer than 3 failures: new initial window | `sched.cpp:70-86` |
| CLOSING → IDLE, ok, background measurement | `base_probing_`: `base_start_tsf_(true)` switches to the AP timeline, then the normal success path | `sched.cpp:54-57` |
| CLOSING → IDLE, base gives up | third failure: radio off; measuring in the background: `base_probe_(false)` (nothing else changes), else `base_own_clock_()`; either way `node_schedule_` stops running | `sched.cpp:77-86` |
| CLOSING → OPEN, re-arm | receiver never synced: new initial window; auto: every 3rd re-arm turns the radio off so the next `radio_on_()` scans (`rearm_`); AP / auto: `ap_channel_known_ = false`; auto without an AP name: `hop_for_base_()` moves to the next channel (`set_channel_()`, #17) | `sched.cpp:87-109` |
| ~~CLOSING → IDLE, audio from a base~~ | ~~synced, `audio_rx_`, source espnow: radio stays on, retry in 10 s~~ **Removed (#56).** (an auto receiver with audio takes the normal failed path, retry in 10 s) | `sched.cpp:110-113` |
| CLOSING → IDLE, failed | radio off, `ap_channel_known_ = false`, `forget_bssid_()`, `hop_for_base_()` (auto without an AP name: next channel, #17), retry in 60 s (audio 10 s) | `sched.cpp:114-121` |

Inside the task: `WINDOW_BEGIN` clears the clock's window samples and `win_tsf_`; `WINDOW_END` calls `SyncClock::end_window()` and, for source auto, `follow_()`. While `probing_` (base measuring in the background, #55) `TSF_SAMPLE`, `WINDOW_BEGIN` and `WINDOW_END` use `probe_clock_` instead of `engine_.clock()` (`dev.cpp:257-290`).

#### 2a-3. Base: hosted / own radio / probes

`base_manager_()` (`sched.cpp:572-675`) runs every loop on a base.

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
    BootRadio --> HostedWait : host owns Wi-Fi (BASE_HOSTED)
    BootRadio --> Standalone : own_wifi_
    HostedWait --> HostedConn : wifi_connected
    HostedConn --> HostedWait : connection lost
    HostedWait --> OwnRadio : radio_enter_(BASE_OWN_RADIO), 30 s without Wi-Fi, window IDLE, SSID known or channel set (no SSID: stays, no probes)
    OwnRadio --> ProbeScan : every 60 s, no audio
    OwnRadio --> ProbeListen : every 60 s, audio_tx_
    Standalone --> ProbeScan : every 60 s unless following with channel known
    Standalone --> ProbeListen : every 60 s, audio_tx_, unless following with channel known
    ProbeScan --> OwnRadio : hosted build, not found
    ProbeScan --> Standalone : stand-alone build, base_probe_ if found
    ProbeListen --> OwnRadio : hosted build, not heard after 500 ms
    ProbeListen --> Standalone : stand-alone build, base_probe_ if heard
    ProbeScan --> HostedWait : found, radio_enter_(BASE_HOSTED)
    ProbeListen --> HostedWait : heard, radio_enter_(BASE_HOSTED)
    OwnRadio --> HostedWait : base_on_ap_ and channel known, radio_enter_(BASE_HOSTED)
```

| State | Represented by | Radio owner, what is on |
|---|---|---|
| Boot radio | `radio_on_()` at `dev.cpp:176`: base path `radio.cpp:102-127`; sets `espnow_up_`, `radio_on_flag_` (no longer read for a base); beacons depend only on `espnow_up_`; timer started `dev.cpp:182` | Host (hosted: ESP-NOW on whatever channel the host's Wi-Fi is on, `radio.cpp:104` skips the channel) or device (stand-alone: `esp_wifi_start()` and `channel_` = `channel:` or 1) |
| Hosted, not connected | `!own_wifi_ && !base_own_radio_ && !wifi_connected()` | Host (scanning / reconnecting: channel may hop) |
| Hosted, connected | same with `wifi_connected()`; `base_lost_ms_` refreshed; `channel_` and `ap_channel_known_` from the AP (`sched.cpp:528-542`) | Host; ESP-NOW (`base_espnow_up_()`, `sched.cpp:543`); capture only during windows (`win_radio_on_` saves PS, `sched.cpp:381-391`) |
| Own radio | `base_own_radio_ == true` | Device: `base_radio_up_()` `sched.cpp:491-498` (STA, start, PS none, `channel_`, ESP-NOW) |
| Stand-alone | `own_wifi_ == true` (`base_own_radio_` stays false) | Device since boot |
| Probe, scan | inline in `base_manager_()` `sched.cpp:598-610`; blocking `ap_find_channel_()` | Device; leaves the broadcast channel for the scan |
| Probe, listen | `probe_listen_ == true`, `probe_until_ms_`; `capture_on_` | Device; capture on the current channel, `promisc_cb_` only notes the BSSID (`radio.cpp:216`) |

| Transition | Trigger / condition | Function (file:line) |
|---|---|---|
| Hosted connected → measure the AP in the background | `!base_on_ap_`, `!base_probing_` and no failed attempt in the last `BASE_PROBE_MS` = 60 s: `base_probe_(true)`; output, beacons and session stay on the own clock; switch only after a window succeeds (see 2b). Without memory for `probe_clock_`: `base_start_tsf_()` as before #55 | `sched.cpp:576-584` |
| Hosted → own radio | AP name known or `channel:` set, `now - base_lost_ms_ >= BASE_NO_WIFI_MS` (30 s), `win_state_ == IDLE`: a running background measurement is stopped quietly, `win_radio_off_()`, `base_espnow_down_()`, `wifi_disable()`, `base_radio_up_()` on `channel:` (or the last AP channel, or 1) | `sched.cpp:597-616` |
| Hosted without SSID (#57) | only when `channel:` is set explicitly (`cfg_.channel != 0`): same switch after 30 s; with no AP name the own-radio branch never probes, so it stays on its own radio until reboot (the former `examples/ltc-master.yaml`). Without `channel:` it stays hosted and keeps reconnecting (HA, OTA, setup portal reachable) | `sched.cpp:597-618`, `:642` |
| Own radio → hosted | probe found / heard the AP, or windows hear it (`base_on_ap_ && ap_channel_known_`): `base_reconnect_()` = ESP-NOW down, `esp_wifi_stop()`, `base_own_radio_ = false`, `wifi_enable()` | `sched.cpp:450-457`, called from `:573`, `:585`, `:602` |
| Stand-alone probe found (#57) | set channel; if not following, `base_follow_ap_()`: measure in the background like a hosted base (`base_probe_(true)`), `probe_channel_` = the broadcast channel before the scan; no probes while `base_probing_` | `sched.cpp:630-635`, `:660-670` |
| Stand-alone, following | no probes while `base_on_ap_ && ap_channel_known_` | `sched.cpp:581` |
| Probe listen start | `audio_tx_` (also while following a lost AP): `probe_listen_ = true`, `win_radio_on_()`, 500 ms; no window opens meanwhile | `sched.cpp:588-596` |
| Probe listen end | `win_radio_off_()`, `probe_listen_ = false`, heard = `ap_bssid_known_` | `sched.cpp:564-579` |

Every place that turns the base's radio on or off:

| Action | Where |
|---|---|
| `radio_on_()` | `start()` `dev.cpp:176` only |
| capture on / off (`win_radio_on_/off_` base path, `capture_on_`) | windows `sched.cpp:17`, `:53`, `:65`, `:74`, `:115`; probe `sched.cpp:594`, `:567`; before own radio `sched.cpp:553` |
| `base_radio_up_()` | `sched.cpp:557` |
| `esp_wifi_stop()` | `base_reconnect_()` `sched.cpp:452`; `low_battery_shutdown_()` |
| ESP-NOW up / down | `base_espnow_up_()` `sched.cpp:409-428` (from `:497`, `:543`) / `base_espnow_down_()` `sched.cpp:430-448` (from `:451`, `:554`) |
| host `wifi_enable()` / `wifi_disable()` | `base_reconnect_()` `sched.cpp:455` / `sched.cpp:555` |
| channel set | `base_radio_up_()` `sched.cpp:496`; after a probe `sched.cpp:604`, `:609` |

### 2b. Time source

The receiver's source is fixed per boot: `ap` measures beacon TSF (`TSF_SAMPLE`); `auto` measures the TSF and base beacons (`BEACON` paired by `BeaconPairer`, `core.h:626-674`) and switches at run time (`Follow`). (Before #56 also `wifi` = TSF and `espnow` = base beacons only, without `Follow`; removed.) The base switches between its own clock and the AP timeline (`base_on_ap_`).

```mermaid
stateDiagram-v2
    state "AUTO receiver" as AutoRx {
        state "Follow NONE" as FNone
        state "Follow AP" as FHot
        state "Follow BASE" as FBase
        [*] --> FNone
        FNone --> FHot : window ok with TSF samples
        FNone --> FBase : window ok with base beacons only
        FHot --> FBase : window ok without TSF samples
        FBase --> FHot : window ok with TSF samples
    }
    state "Base" as Base {
        state "Own clock (reference)" as OwnClock
        state "Own clock, measuring the AP" as OwnProbe
        state "Following, not measured yet" as FollowPending
        state "Following the AP" as FollowOk
        state "AP lost, free-run" as FollowLost
        [*] --> OwnClock
        OwnClock --> OwnProbe : hosted, connected, base_probe_(true), BASE_PROBE
        OwnProbe --> FollowOk : window ok, base_start_tsf_(true), BASE_FOLLOW
        OwnProbe --> OwnClock : 3 failed windows, base_probe_(false), retry in 60 s
        OwnClock --> FollowPending : not hosted, base_start_tsf_, BASE_FOLLOW
        FollowPending --> FollowOk : first window ok
        FollowPending --> OwnClock : 3 failed windows, base_own_clock_, BASE_OWN
        FollowOk --> FollowLost : no good window for 3 x resync + 60 s
        FollowLost --> FollowOk : window ok
    }
```

| State | Represented by |
|---|---|
| Follow NONE / AP / BASE | `following_` (task-owned, `dev.h:319`), copied to `following_shared_` under `lock_` (`dev.cpp:228-231`); `follow_changed_` asks `loop()` to log it (`dev.cpp:474-480`) |
| Window has AP samples | `win_tsf_` (task): set on the first `TSF_SAMPLE` of a window, which also discards the base samples collected so far (`dev.cpp:258-262`); base samples are ignored once it is set (`dev.cpp:246`) |
| Base own clock | `base_on_ap_ == false`, `base_on_ap_shared_ == false`, `engine_.clock().reference() == true` (`dev.cpp:141`, `:319`) |
| Base own clock, measuring the AP (#55) | `base_on_ap_ == false`, `base_probing_` (loop) / `probing_` (task); window samples go to `probe_clock_` (a copy of the output clock, `set_reference(false)`); `engine_.clock()`, stream, `session_`, `base_on_ap_shared_` unchanged, so beacons and audio continue on the own clock; no temperature (`base_on_ap_` false) |
| Base following, not measured | `base_on_ap_ == true`, `ever_synced_ == false`, clock reset and not valid; stream stopped (`dev.cpp:303-306`) and not restarted until the clock is valid (`dev.cpp:349`); beacons silent while `!nm_valid_` (`radio.cpp:292`) |
| Base following | `base_on_ap_ && ever_synced_ && synced_` |
| Base AP lost | `base_on_ap_ && !synced_` (`state_text_` `status.cpp:62`); `synced()` max age `3 * resync_ms_ + 60 s` (`dev.cpp:357`, `core.h:488-491`) |

| Transition | Trigger / condition | Function (file:line) |
|---|---|---|
| Follow switch | `WINDOW_END` ok, source auto: `follow_(win_tsf_ ? AP : BASE)` | `dev.cpp:279`, `follow_()` `dev.cpp:216-232` |
| → AP timebase | `engine_.set_timebase(shared_rate_, shared_origin_ + offset)` | `dev.cpp:219-224` |
| → BASE timebase | `engine_.set_timebase(pairer_.rate(), pairer_.origin() + offset)`; afterwards every base beacon updates it (`dev.cpp:250-254`); `TIMEBASE` events are ignored while following a base (`dev.cpp:327`) | `dev.cpp:225-227` |
| Auto scanning cadence | in `radio_on_()`: only when `!ap_channel_known_` and the SSID is known; while following a base only every 6th window (`scan_skip_`); otherwise listen on the last AP channel / `channel:` / 1 | `radio.cpp:82-87` |
| Auto re-scan before first sync | every 3rd failed initial window, if not online: `radio_off_()` + `ap_channel_known_ = false` | `sched.cpp:89-92` |
| Auto re-scan after a failure | `ap_channel_known_ = false` on every failed window after the first sync | `sched.cpp:116` |
| Base → measure in the background | hosted and connected, or stand-alone and the AP found / heard (#57), via `base_follow_ap_()`: `base_probe_(true)`: `base_probing_`, `ever_synced_ = false`, window now; posts `BASE_PROBE` (task: `*probe_clock_ = engine_.clock()`, `set_reference(false)`, `probing_`) | `sched.cpp:512-530`, `dev.cpp:307-315` |
| Background measurement → follow | first window ok: `base_start_tsf_(true)` (keeps `ever_synced_` / schedule); task `BASE_FOLLOW` copies `probe_clock_` into `engine_.clock()`, so the stream restarts at once on the AP timeline | `sched.cpp:54-57` |
| Background measurement fails | 3 failed windows: `base_probe_(false)`, `last_probe_ms_` = now; output, session and timecode untouched; a stand-alone base returns to its broadcast channel (`probe_channel_`); next attempt after `BASE_PROBE_MS` (60 s) | `sched.cpp:77-86` |
| Base → follow, not measured | only a base without memory for `probe_clock_` (`base_follow_ap_()`). `base_start_tsf_()`: `base_on_ap_ = true`, `own_origin_` saved, group origin set, `ever_synced_ = false`, window now; posts `BASE_FOLLOW` with the timebase (task: stop stream, `set_reference(false)`, set timebase, new `session_`, `base_on_ap_shared_ = true`, `dev.cpp:316-337`) | `sched.cpp:532-555` |
| Base → own clock | 3 failed initial windows after an unmeasured switch | `base_own_clock_()` `sched.cpp:467-487`; task `BASE_OWN` `dev.cpp:338-348` |

When the timecode jumps (all visible on every node that follows):

| Cause | Mechanism | Line |
|---|---|---|
| Auto follow switch | new timebase from the other reference | `dev.cpp:216-232` |
| Base starts / stops following | stream stopped and restarted on the other timeline; new `session_` so ESP-NOW receivers re-pair. A hosted base switches only after a successful background measurement: one jump, none on failure | `dev.cpp:316-348` |
| Origin change at the same fps | `Engine::set_timebase()` changes `origin_` only; `on_frame_done()` sees an error over half a frame and relabels whole frames (`stats_.jumps++`) | `core.h:948-952`, `core.h:1026-1037` |
| fps change | `restart_pending_`, stream drains and restarts | `core.h:949`, `dev.cpp:344-347` |
| Reference stepped (new base, AP TSF reset) | `SyncClock::end_window()` residual over `jump_us` (50 ms): re-anchor, `windows_ok_ = 0`, the step in `last_jump_us()`. On the AP timeline (receiver `ap`, `auto` following the AP before and after the window, base on the AP; not a probe) **the timecode continues** (#11): the task moves the engine's origin by the step at once (unless `origin_ahead_`), reports it (`tsf_win_pending_` / `tsf_jump_us_`, same `lock_` section as `window_result_`), and `tsf_window_()` moves the group's origin (below) | `end_window()`, task `WINDOW_END` |
| Base beacon carries a new origin / rate | `BEACON` handler re-sets the timebase | `dev.cpp:250-254` |

A session change only resets the pairing ring (the unused `take_session_changed()` was removed in #58).

### 2c. Origin ownership (`shared_origin_`)

`shared_origin_` is the network time of timecode 00:00:00:00 (net = AP TSF on the AP timeline, or the base's local µs on its own clock). It feeds the engine through `TIMEBASE` events and `follow_()`, the base's beacons (`radio.cpp:280`), and `tod_check_()`.

Since #48 there is one writer: `set_origin_(OriginSource src, int64_t origin)` (`settings.cpp`, after `apply_settings_`). Every former write site calls it with its source; the function holds the precedence rule that is not a caller guard, the `lock_` section (with `shared_rate_`, `own_origin_`, `session_`), `time_anchored_`, and the event to the task. The W-numbers below are kept as the source names used in the diagrams.

| # | Source | Caller | New origin | Who / when | Also written | Posted to the task |
|---|---|---|---|---|---|---|
| W1 | `START` | `start()` | `base_origin_` = `-start_frames * frame period` (timecode = `start_timecode` at net 0); a base again after `load_settings_()` with the restored group start (`base_origin_ = -settings_.start_us`, #2) | everyone at boot, before `load_settings_()`; a base also after it | `shared_rate_ = rate_` | nothing (`q_` does not exist yet; `start()` posts the first `TIMEBASE` later, reading `shared_origin_`) |
| W2 | `TOD_OWN` | `base_timebase_()` | `tod_origin(local now, time of day)` | base on its own clock, `tod_.on`, `!time_anchored_`, host time valid; once per anchoring | `time_anchored_ = true` | `TIMEBASE` |
| W3 | `JAM_OWN` | `jam()` | `net + base_origin_` (net = local µs) | base on its own clock, and not (`tod_.on` and time valid) | new `session_` (same `lock_` section); `time_anchored_ = false` | `TIMEBASE` |
| W4 | `OWN_CLOCK` | `base_own_clock_()` | `own_origin_` (the base's origin before it started to follow) | base after 3 failed first windows | `time_anchored_ = false` | `BASE_OWN`, then `TIMEBASE` |
| W5 | `AP_FOLLOW` | `base_start_tsf_()` | `settings_.rev > 0 ? settings_.origin : base_origin_` | base starting to follow the AP (`base_on_ap_` already true) | `own_origin_ = ` old origin; `shared_rate_ = rate_`; `time_anchored_ = false` | `BASE_FOLLOW` carrying the timebase |
| W6 | `SETTINGS` | `apply_settings_()` | `s.origin`; **kept** on a base on its own clock (only the rate is taken) | boot restore (`load_settings_`), adopting a newer packet (`settings_loop_`), every local change (`local_change_`: Jam, fps, resync, online time, ToD, `tod_check_`) | `shared_rate_ = rate_` | `TIMEBASE` if the rate or (not kept) the origin differs from the previous `settings_`; called before `settings_ = s` |
| ~~W7~~ | — | ~~`tod_check_()`~~ | — | **Removed (#56).** a base on the AP timeline always goes through the settings (W6) | | |

`grep 'shared_origin_ =' components/ltc_gen/ltc_device*.cpp` finds only the line in `set_origin_()`.

**AP restart (#11).** An AP restart resets its TSF; every node's clock steps by J at its next window. The group's origin moves by J through W6 (a local change), so the timecode continues. `SettingsPacket::epoch` numbers the AP timelines an origin belongs to; `ltc_core::OriginEpoch` (loop-owned `epoch_`) keeps the epoch of this node's clock and decides:

| Event | `OriginEpoch` | Device |
|---|---|---|
| Good window on the AP timeline, no step | clock epoch = group's | — |
| ... with a step J, group epoch not newer than the clock's | `REANCHOR`: origin + J, epoch + 1 | `tsf_window_()` → `local_change_()` (rev + 1); the engine already moved in the task, so the `TIMEBASE` is a no-op |
| ... with a step J, group epoch already newer | `CAUGHT_UP` (another node moved it first) | nothing: the engine already has the adopted origin (`origin_ahead_` kept the task from moving it) |
| Adopting a packet of the same epoch | `PLAIN` | `apply_settings_()` |
| ... of a newer epoch | `AHEAD`: origin ahead of this clock | `apply_settings_()`, `sync_now_` (when idle); `origin_ahead_` set; `jam()` and `tod_check_()` wait for the next window |
| ... of an older epoch (a node that missed the restart, higher rev) | `CONVERT`: its origin + the last J (one epoch back; older: keep ours), our epoch | `local_change_(in, in.rev + 1)` re-issues it |

Two nodes that move the origin at the same revision converge like any change (tie → author). With `time_of_day` on, `tod_check_()` still anchors (revision = UNIX minutes), but the continued timecode is already within 2 frames of the time of day, so it does not fire.

Precedence (who may replace whom); the guards that decide whether a source runs stay with the callers (`role`, `base_on_ap_`, `settings_enabled_()`, `time_anchored_`, `settings_newer()`):

| Current origin → | replaced by |
|---|---|
| start_timecode (W1) | any other source |
| group settings (W6), receiver or base on the AP timeline | a newer group revision (W6: higher rev, tie → higher author; local changes rev + 1; `tod_check_` raises rev to the UNIX minute); a base leaving the AP (W4) |
| base own clock (W2, W3, W4) | W2 (once per `time_anchored_ == false`), W3 (Jam), W5 (start following); **never** by W6 (`set_origin_` keeps it, only the rate changes) |
| base following the AP (W5) | W6 (settings sync, always on), W4 (3 failed first windows: back to `own_origin_`) |

Every arrow is one `set_origin_()` call with the target state's source.

```mermaid
stateDiagram-v2
    [*] --> StartTc
    state "start_timecode (W1 START)" as StartTc
    state "Group settings (W6 SETTINGS)" as Group
    state "Base own clock, ToD (W2 TOD_OWN)" as BaseTod
    state "Base Jam without sync (W3 JAM_OWN)" as BaseJam
    state "Base follows, group origin (W5 AP_FOLLOW)" as BaseFollow
    state "Base back on own origin (W4 OWN_CLOCK)" as BaseOwn
    StartTc --> Group : receiver or following base, rev above 0 restored, adopted or local change
    Group --> Group : newer rev wins, tie by author
    StartTc --> BaseTod : base, time_of_day on, time valid
    StartTc --> BaseJam : base Jam
    BaseTod --> BaseJam : Jam with time not valid or ToD off
    BaseJam --> BaseTod : ToD on and time valid
    StartTc --> BaseFollow : base_start_tsf_
    BaseTod --> BaseFollow : base_start_tsf_
    BaseJam --> BaseFollow : base_start_tsf_
    BaseFollow --> Group : settings sync (always on)
    BaseFollow --> BaseOwn : 3 failed first windows
    Group --> BaseOwn : base, 3 failed first windows
    BaseOwn --> BaseJam : base Jam
    BaseOwn --> BaseFollow : base_start_tsf_
    BaseOwn --> BaseTod : time_anchored_ cleared, ToD on
```

| State | Represented by |
|---|---|
| start_timecode | `shared_origin_ == base_origin_` (W1); `settings_.rev == 0` |
| Group settings | `settings_` (rev, author, origin, rate, resync, online, ToD in `tod`, `start_us`, `after_change_ms`); `shared_origin_ = settings_.origin` |
| Base own clock, ToD | `time_anchored_ == true`, `base_on_ap_ == false` |
| Base Jam without sync | `time_anchored_ == false`, new `session_`; on the own clock only (on the AP timeline, removed in #56) |
| Base follows | `base_on_ap_ == true`, `own_origin_` holds the own-clock origin |

Inputs and precedence:

| Input | Path | Precedence |
|---|---|---|
| `start_timecode` (group setting since #2; YAML = first-boot default) | `settings_.start_us`; `apply_settings_()` sets `base_origin_ = -start_us` (loop-owned). W1; the default `settings_.origin`; the Jam offset (the task reports the net time of a Jam in `jam_net_`, `settings_loop_()` adds `base_origin_`; `jam()` on the own clock adds it directly). A change applies at the next Jam / boot, the running origin is not moved | lowest as an origin: replaced by any restored or adopted settings with `rev > 0` |
| Synced settings (rev, author) | `settings_loop_()` adopts a valid packet of the group from another author if `settings_newer()` (`settings.cpp:92-96`, `core.h:702-705`: higher rev, tie → higher author) | newest revision wins group-wide |
| Jam, synced (receiver following the AP, or base with `base_on_ap_`) | `jam()` posts `JAM` (`sched.cpp:309-315`); the task computes `to_net(now) + base_origin_` if the clock is valid (`dev.cpp:288-296`); `settings_loop_()` turns it into `local_change_()` (`settings.cpp:97-101`) → rev + 1 | a normal local change: rev + 1 |
| Jam, auto receiver following a base | `sync_now()` only (`sched.cpp:305-308`) | does not touch the origin |
| ~~Jam, receiver without settings sync~~ | ~~`sync_now()` only (`sched.cpp:317-320`)~~ **Removed (#56).** | — |
| Jam, base not synced | W3, or re-anchor to ToD if `tod_.on` and time valid (`sched.cpp:321-322`) | base-local |
| time_of_day + UTC offset | group setting in `SettingsPacket::tod` (the field that was `reserved` in packet v1); `set_time_of_day()` / `set_utc_offset()` → `set_tod_()` (`settings.cpp:182-207`); adopted with `tod_adopt()` (old firmware's 0 keeps the local value) | as settings |
| ToD anchoring, receiver | `tod_check_()` every 60 s when online receiver with settings enabled, not following a base, host Wi-Fi connected, time valid, net time valid; if more than 2 frames off → `local_change_()`, then rev raised to at least UNIX minutes (`tod_revision`, `core.h:786-789`) and saved again (`status.cpp:198-235`) | wins over manual revisions lower than the current UNIX minute |
| ToD anchoring, base following | same check (`status.cpp:200`), through the settings (W7 removed in #56) | as above |
| ToD anchoring, base own clock | W2, once per `time_anchored_ == false` (cleared by `jam()` before its ToD return, `set_origin_()` for W3 / W4 / W5, `tod_changed_()`) | overrides start_timecode and Jam on the own clock |
| Base own clock vs group settings | `set_origin_(SETTINGS, …)` keeps a base's own-clock origin; a base on its own clock does not run `settings_loop_()` at all (`settings_enabled_()` needs `base_on_ap_`, `dev.h:384`) | own clock never takes the group's origin |

Persistence:

| What | Saved | Line |
|---|---|---|
| `settings_` (including origin, ToD) | on every `apply_settings_(…, true)` (adopted or local change) and on the `tod_check_` revision bump; `reset_settings()` saves rev 0 | `settings.cpp:51`, `status.cpp:232`, `settings.cpp:213` |
| restored at boot | valid for the group and `rev > 0` (every device since #56; before only `settings_member_()`). A 36-byte v1 record of older firmware is loaded too (`settings_from_v1`: `start_us` / `after_change_ms` from the YAML) | `load_settings_()` |
| base own-clock origin (W2, W3, W4), `own_origin_` | not saved: after a reboot the base starts again at `start_timecode` (or ToD) | — |

Propagation:

| Path | What | Line |
|---|---|---|
| Base beacon, every 100 ms | `session_`, `shared_rate_`, `shared_origin_`, `prev_tx_net` (on the AP timeline converted with `nm_*`), `group` (v2, #2: `BeaconPairer` drops other groups) | `send_beacon_()` |
| Settings broadcast, every 1 s | online receivers (`wifi_phase_()` and connected), hosted base when connected, following and settings enabled; stand-alone devices never send (`own_wifi_` return) | `settings.cpp:102-128` |
| Settings receive | ESP-NOW `recv_cb_` (online, auto / audio radios) and promiscuous action frames during windows; packets are told apart by their magic (`espnow_magic`), then the length (`SettingsPacket` v2 = 52 B, `Beacon` v2 = 36 B, audio v2 header 36 B); a v1 packet of older firmware is ignored | `recv_cb_()`, `promisc_cb_()` |

## 3. State members of `LtcDevice`

Boolean and enum state (`dev.h`). "loop" = main loop, including runtime API calls.

| Member | Meaning | Written by | Read by |
|---|---|---|---|
| `audio_rx_` | receiver with audio on: radio stays on, 10 s windows | `start` `dev.cpp:56`, `audio_start_` failure `radio.cpp:312` | `node_schedule_`, `radio_on_/off_`, `go_low_power_`, `recv_cb_` |
| `audio_tx_` | base with audio on | `dev.cpp:55`, `radio.cpp:312` | `send_cb_`, `send_beacon_`, `base_espnow_down_`, `base_manager_` probe, `settings_loop_`, `audio_rate_` |
| `tx_busy_` | one ESP-NOW frame in flight (lock) | `tx_acquire_/release_`, `send_cb_` | `tx_acquire_` |
| `tx_kind_` | kind of the frame in flight | `tx_acquire_` | `send_cb_` |
| `win_needs_span_` | window must measure the rate (task → loop) | task `dev.cpp:273` | `node_schedule_` `sched.cpp:30` |
| `streaming_` | RMT stream running (task) | task | task |
| `radio_ready_` | Wi-Fi driver initialised (or host's) | `radio_init_` `radio.cpp:22` | `radio_on_` `radio.cpp:70` |
| `radio_state_` (enum, #58) | radio owner: `STANDALONE`, `ONLINE`, `LOW_POWER`, `BASE_HOSTED`, `BASE_OWN_RADIO`, `BASE_STANDALONE` (section 2a) | `start`, `radio_enter_` | `online_()`, `base_own_radio_()`, `wifi_phase_`, `win_radio_on_/off_`, `base_manager_` |
| `win_radio_` (#58) | window radio on: receiver `radio_on_()` done (with audio also between windows), base capture on (window or listen probe). Replaces `radio_on_flag_` (receiver; on a base set once at boot and never read) and `capture_on_` (base) | `radio_on_/off_`, `win_radio_on_/off_` | same, `settings_loop_` (keeps ESP-NOW while on), `win_radio_active_` (→ `read_temperature_`) |
| `own_wifi_` | no host Wi-Fi: the device drives the radio | `start` `dev.cpp:35` | everywhere |
| `ap_bssid_known_` (volatile; set with `ap_bssid_` under `lock_`) | AP BSSID known: capture matches by BSSID, else by SSID (`ap_ssid_raw_` copy) | `radio_on_`, `promisc_cb_`, `forget_bssid_`, `win_radio_on_` | `promisc_cb_`, `go_low_power_`, probe end |
| `ap_channel_known_` | receiver: AP channel known, no scan; base: AP heard / found | `radio_on_`, `node_schedule_` (5 places), `base_manager_`, `base_own_clock_` | `radio_on_`, `node_schedule_`, `base_manager_`, `base_radio_up_` |
| `low_battery_` | below warning voltage | `battery_check_` | `snapshot` |
| `online_timer_.client_seen` (`ltc_sched::OnlineTimer`, with `until_ms`, `since_ms`, `last_connected_ms`, #49) | an API client connected during this online period | `power_manager_` (`online_step`), `settings_changed_`, `go_online_` | `power_manager_` |
| `synced_` (lock) | clock synced within max age | task | `snapshot`, LED, stats |
| `model_learned_` (lock) | temperature model learned | task | `save_model_`, stats |
| `window_result_` (lock, int) | 0 pending, 1 ok, -1 failed | task, `node_schedule_` | `node_schedule_` |
| `win_state_` (enum) | sync window IDLE / OPEN / CLOSING | `node_schedule_` | `node_schedule_`, `power_manager_`, `base_manager_` |
| `ever_synced_` | first window succeeded (since boot or since the base started to follow) | `node_schedule_`, `base_start_tsf_` | `node_schedule_`, `power_manager_`, `go_low_power_` |
| `sync_now_` | open a window now | `sync_now()`, `node_schedule_` | `node_schedule_` |
| `time_anchored_` | base own clock anchored to the time of day | `set_origin_` (W2 true; W3, W4, W5 false), `jam` (before the ToD re-anchor return), `tod_changed_` | `base_timebase_` |
| `started_` | `start()` succeeded | `start` | `start`, `loop` |
| `wifi_off_pending_` | hybrid booted to low power: disable the host's Wi-Fi once | `start`, `loop` | `loop` |
| `following_` (enum, task) | auto: what the last good window followed | `follow_` | task, `follow_` |
| `following_shared_` (`std::atomic`, written under lock) | copy for loop | `follow_` | `jam`, `radio_on_`, `tod_check_`, `state_text_`, loop log |
| `win_tsf_` (task) | current window has AP samples | task | task |
| `follow_changed_` (`std::atomic`, written under lock) | log the follow switch | `follow_`, `loop` | `loop` |
| `base_on_ap_` | base disciplines its clock to the AP | `base_start_tsf_`, `base_own_clock_` | `loop`, `base_timebase_`, `jam`, `base_manager_`, `apply_settings_`, `settings_enabled_`, `tod_check_`, `read_temperature_`, `state_text_` |
| `base_on_ap_shared_` (volatile, lock) | copy for the beacon timer | task `BASE_FOLLOW` / `BASE_OWN` | `send_beacon_` |
| `base_probing_` | base on its own clock (hosted or stand-alone) measures the AP in the background (#55, #57) | `base_probe_`, `node_schedule_` (success) | `loop`, `node_schedule_`, `base_manager_` |
| `probing_`, `probe_clock_` (task) | window samples go to the background clock; `probe_clock_` allocated in `start()` for a base | task `BASE_PROBE` / `BASE_FOLLOW` | task `TSF_SAMPLE` / `WINDOW_*`, `note_window_progress_` |
| ~~`base_own_radio_`~~ | **Replaced (#58)** by `radio_state_ == BASE_OWN_RADIO` (`base_own_radio_()`) | `radio_enter_` | `is_online`, `settings_loop_` |
| `espnow_up_` (lock) | base: ESP-NOW initialised with the broadcast peer | `radio_on_` base path, `base_espnow_up_/down_` | `send_beacon_`, `espnow_send_` (under `lock_`, with `espnow_sending_`), `settings_loop_`, `is_online` |
| `espnow_sending_` (lock, int) | `esp_now_send()` calls in progress; `base_espnow_down_()` waits for 0 before deinit | `send_beacon_`, `espnow_send_` | `base_espnow_down_` |
| `ap_ssid_raw_`, `ap_ssid_raw_len_` (lock) | copy of `ap_ssid_` for `promisc_cb_` | `publish_ssid_()` (start, `go_low_power_`, `base_manager_`) | `promisc_cb_` |
| `probe_listen_` (volatile) | base probe by listening (no samples) | `base_manager_` | `promisc_cb_`, `base_manager_` |
| `nm_valid_` (lock) | net-time snapshot valid | task | `send_beacon_`, `net_time`, `net_now_` |
| `hybrid_` | hybrid receiver | `start` | many |
| ~~`online_`~~ | **Replaced (#58)** by `radio_state_ == ONLINE` (`online_()`) | `start`, `radio_enter_` | `wifi_phase_`, `power_manager_`, `power_boot_step_`, `state_text_`, API |
| `want_online_` | go online at the next idle loop | `go_online`, `set_power_mode`, `power_manager_` | `power_manager_` |
| `keep_bssid_` | trust the BSSID learned while online in the first low-power windows | `go_low_power_`, `go_online_`, `forget_bssid_` | `radio_on_` |
| `charging_`, `ota_active_` | hold online (and `charging_`: no battery cutoff) | API | `power_manager_`, `battery_check_` |
| `power_mode_` (enum) | hybrid / low_power / always_online | `apply_config_`, `start`, `set_power_mode` | `always_online_()`, `low_power_mode_()` |
| `ssid_configured_` | AP SSID from YAML (wins over learned) | `start` | `go_low_power_`, `base_manager_` |
| `inbox_flag_` (lock) | a settings packet waits | `receive_settings_`, `settings_loop_` | `settings_loop_` |
| `jam_pending_` (lock) | the task computed a Jam origin | task `JAM`, `settings_loop_` | `settings_loop_` |
| `espnow_online_` | receiver: ESP-NOW up on the host's connection | `espnow_online_start_/stop_` | same, `settings_loop_` |

Timebase values (lock): `shared_origin_`, `shared_rate_`, `own_origin_` are written only by `set_origin_()` (#48); `session_` by `start()`, `set_origin_()` (W3) and the task (`BASE_FOLLOW`, `BASE_OWN`); see §2c.

Counters that act as state: `base_fail_` (failed first windows of a base), `rearm_` (auto re-arms), `scan_skip_` (auto scan every 6th window), `low_count_` (low readings), `led_state_`, `pending_level_` (task), `session_` (timeline id), `last_probe_ms_` (0 = never probed).

## 4. Findings

Each says why it is suspicious; "unclear" means the code alone does not decide it. The bug-class findings were fixed in #53 (marked **Fixed (#53)**); the descriptions are kept as found, with line references moved to the current code.

**Contradictions**

1. **A base never feeds temperature to its clock.** `read_temperature_()` requires `!radio_on_flag_ && !capture_on_` (`status.cpp:16`). A base sets `radio_on_flag_ = true` in `radio_on_()` at boot (`radio.cpp:127`, called `dev.cpp:176`) and nothing clears it for a base (`radio_off_()` is only called on receiver paths). So a base following the AP (`base_on_ap_`) has `temperature_compensation` silently off. `win_radio_active_()` (`dev.h:334`) shows the intended split (base uses `capture_on_`). **Fixed (#53):** `read_temperature_()` now uses `!win_radio_active_()` (base: `capture_on_`, receiver: `radio_on_flag_`) and skips a base sending audio, like an audio receiver (`status.cpp:16-18`).
2. **`radio_on_flag_` on a base means "ESP-NOW init succeeded at boot".** If `esp_now_init()` fails in the boot `radio_on_()` (`radio.cpp:105-108`), the flag stays false and `send_beacon_()` returns early forever (`radio.cpp:272`), even after `base_espnow_up_()` later brings ESP-NOW up (`sched.cpp:409-428`, it returns early because `espnow_up_` is checked, not the flag). Whether `esp_now_init()` can fail there (hosted base, host's Wi-Fi not started) is unclear from the code. **Fixed (#53):** `send_beacon_()` no longer checks `radio_on_flag_`; it sends whenever `espnow_up_` (read under `lock_`), so a base whose boot `esp_now_init()` failed starts beaconing once `base_espnow_up_()` succeeds (`radio.cpp:271-298`).
3. **Going online from low power lasts 60 s, not the online time.** `power_manager_()` always calls `go_online_(now + 60000)` (`sched.cpp:171`), but `set_power_mode("hybrid")` says "online for the regular online time" (`sched.cpp:267`) and `go_online()` extends by `online_timeout_ms_` only when already online (`sched.cpp:276-277`). **Fixed (#53):** `power_manager_()` goes online until `now + max(online_timeout_ms_, 60 s)` when asked (`want_online_`: Go Online, power mode); a hold alone (USB, charging, OTA) still gets 60 s, which the hold keeps extending, so it stays online while held and leaves a minute after (`sched.cpp:165-172`).
4. **Jam with time_of_day on is undone within a minute on synced nodes.** `jam()` on a settings-enabled node sets the origin to `start_timecode` (`sched.cpp:309-315`, `dev.cpp:290`); `tod_check_()` then finds it more than 2 frames off and re-anchors (`status.cpp:218-233`) at its next 60 s check. The base's own-clock path explicitly re-anchors instead (`sched.cpp:322`); the synced path has no such guard. The header says Jam on a base "re-takes the time of day" (`dev.h:94`), so a receiver's Jam with ToD on is at best a temporary jump.
5. **`set_fps()` on a receiver without settings sync does nothing to the output.** With `settings_enabled_()` false and role NODE it only sets `rate_` (`sched.cpp:353`); no `TIMEBASE` is posted (that is only done for MASTER, `sched.cpp:354-367`) and `shared_rate_` is unchanged, so `get_fps()` reports a rate the LTC does not use. For source espnow the rate comes from base beacons anyway. **Fixed (#53):** `set_fps()` without settings sync posts `TIMEBASE` with the new rate for every receiver except source espnow (rate from the base's beacons) (`sched.cpp:338-370`). **Path removed (#56):** settings sync is always on, so `set_fps()` always goes through the group settings.
6. **fps changed on a base on its own clock is not in `settings_`.** `set_fps()` on a base with `!base_on_ap_` (settings not enabled) changes `rate_` / `shared_rate_` only (`sched.cpp:353-367`). When it later follows the AP, `base_start_tsf_()` uses `rate_` for its output (`sched.cpp:507`) but broadcasts the stale `settings_` (`settings.cpp:104-113`), so AP receivers keep the old fps while the base's beacons carry the new one. Same for `set_tod_()` without settings (`settings.cpp:188`: written to `settings_.reserved` without a revision, so no other node adopts it) and `set_resync_minutes` / `set_online_minutes` (`settings.cpp:153-156`, `:164-167`: local only, not persisted). **Fixed (#53):** `set_fps()`, `set_resync_minutes()`, `set_online_minutes()`, `set_tod_()` and `reset_settings()` use `settings_member_()`: a base on its own clock records the change in `settings_` (rev + 1, saved; `apply_settings_` keeps its own origin), so it broadcasts the same values once it follows the AP. **#56:** `settings_member_()` is gone (every device is a member); the non-member branches of these functions were removed.
7. **The header comment on settings membership does not match the code.** `dev.h:375-376` says members are "receivers that follow the AP timeline"; `settings_member_()` (`dev.h:381-383`) includes auto receivers while they follow a base, and they keep adopting / sending the group's settings then (their `TIMEBASE` is dropped, `dev.cpp:327`). **Fixed (#53):** Comment at `dev.h:373-378` now describes the members (receivers except espnow, auto included while following a base; a base, which exchanges settings only while following). **#56:** espnow is gone, so every receiver is a member.

**Dead or redundant**

8. `hears_base_()` (`dev.h:316`) is never called. **Fixed:** already gone before #58 (no longer in the code).
9. `BeaconPairer::take_session_changed()` (`core.h:661-665`) is never called by the device layer; a session change has no effect beyond the pairer reset. **Fixed (#58):** removed with its flag; the host test checks `session()` instead.
10. Mirrored flags: `base_on_ap_` / `base_on_ap_shared_` and `following_` / `following_shared_` are two copies of one state, updated at different moments (loop immediately, task when it handles the event). Between `base_start_tsf_()` and the task handling `BASE_FOLLOW`, the beacon timer still sends with `base_on_ap_shared_ == false` and the new `shared_origin_` (AP-timeline origin on the own-clock net) — unclear whether receivers can see one such beacon. **Kept (#58):** not redundant: the task copies change together with `session_`, `nm_valid_` and the engine in one `lock_` section, and merging them would change when beacons switch timeline (behaviour, so out of scope for the refactor). On a base the receiver-side mirror `radio_on_flag_` / `capture_on_` was merged into `win_radio_` instead (see section 3).
11. `ap_channel_known_` has two meanings: receiver "no scan needed" and base "AP heard / found". It has 11 write sites (section 3) across `radio_on_`, `node_schedule_`, `base_manager_` and `base_own_clock_`. **Fixed (#58), as one meaning:** in both roles it means "`channel_` is the AP's current channel" (a receiver need not scan; a base heard / found the AP on `channel_`, which `base_radio_up_()` and the probes rely on). The field and its write sites stay (they follow the window results); the channel itself only changes in the radio executor (`set_channel_()`, `radio_on_()`, `ap_find_channel_()`, `base_radio_up_()`).
12. `is_online()` returns `!hybrid_ || online_` (`dev.h:100`): true for a stand-alone receiver that is never online. **Fixed (#53):** `is_online()` = `hybrid_ ? online_ : (!own_wifi_ && !base_own_radio_)`: false for stand-alone devices and for a base running its own radio (`dev.h:100-102`).
13. ESP-NOW on a receiver has two owners: `espnow_online_start_()` is called from `radio_on_()` (source espnow online, or audio, `radio.cpp:46`, `:65`) and from `settings_loop_()`, and `settings_loop_()` stops it whenever not online (`settings.cpp:117-121`). With source wifi + audio, a disconnect stops the audio ESP-NOW while `radio_on_flag_` stays true; it comes back only when `settings_loop_()` sees the connection again. Low-power `radio_on_()` also calls `esp_now_init()` directly (`radio.cpp:96`, `:105`) without `espnow_online_`. **Fixed (#53):** `settings_loop_()` stops `espnow_online_` only while `radio_on_flag_` is false; a window's ESP-NOW (espnow, auto, audio) is ended by `radio_off_()` / `go_low_power_()` (`settings.cpp:116-122`). The direct `esp_now_init()` in low-power `radio_on_()` is unchanged (not online, `espnow_online_` is off then). **#56:** source espnow and wifi are gone; the online espnow path of `radio_on_()` was removed, so online the owners are the auto / audio window and `settings_loop_()`.

**Unclear or likely wrong combinations**

14. **Hosted base that cannot measure beacons oscillates.** Connected → `base_start_tsf_()` (output stopped, new session, beacons silent until measured) → 3 failed initial windows (≥ 27 s) → `base_own_clock_()` (another session, output restarts) → 60 s later `base_start_tsf_()` again (`sched.cpp:545`, `:73-78`, `:463`). Each cycle makes ESP-NOW receivers jump twice and leaves ~30 s without LTC on the base. **Fixed (#55):** A hosted base measures the AP in the background (`base_probe_()`, a second `SyncClock` `probe_clock_` in the task) while output, beacons, audio and session stay on its own clock; only a successful window switches it to the AP timeline (`base_start_tsf_(true)`, one jump, output restarts at once). Three failed windows end the measurement without side effects; it is retried every `BASE_PROBE_MS` (60 s). A base already following that loses the AP keeps free-running on its timeline (finding 15). **Stand-alone too (#57):** a stand-alone base that finds or hears the AP uses the same background measurement (`base_follow_ap_()`); while measuring after a channel scan its beacons and audio are on the AP's channel, and a failed measurement returns them to the broadcast channel. The listen probe with audio is unchanged (no channel change).
15. **A base that has followed once never returns to its own clock.** `base_own_clock_()` is only reached while `!ever_synced_` (`sched.cpp:70`). After an AP loss the base free-runs on the AP timeline indefinitely (`state_text_` "AP lost, free-run").
16. **A following base with audio scans channels every minute after losing the AP.** The listen probe is only used when `audio_tx_ && !base_on_ap_` (`sched.cpp:588`); with `base_on_ap_` and `ap_channel_known_ == false` (set by `sched.cpp:116`) a stand-alone or own-radio base runs the blocking scan (`sched.cpp:598-610`), leaving the broadcast channel for ~2 s every 60 s — the exact cut the listen probe was added to avoid. **Fixed (#53):** The listen probe is used whenever `audio_tx_` (also with `base_on_ap_` and the AP lost), and `node_schedule_()` opens no window while `probe_listen_` (`sched.cpp:14`, `:588`).
17. **Order of failure branches for a base.** The `source == AP && !ap_channel_known_` branch (`sched.cpp:63`) is checked before the base branch (`sched.cpp:70`) and does not check the role. A base's `cfg_.source` defaults to `ap` (`__init__.py:194`). `ap_channel_known_` is set just before `base_start_tsf_()` (`sched.cpp:533`, `:570`, `:600`), except on a hosted base when `esp_wifi_sta_get_ap_info()` fails (`sched.cpp:531`); then a failing base would retry every 5 s without counting `base_fail_` and never return to its own clock. Nothing enforces the order. **Fixed (#53):** The AP-not-found branch checks `cfg_.role == Role::RECEIVER` (`sched.cpp:63`), so a base always reaches its own failure branch.
18. **Hybrid low-power boot: the first window races the host's Wi-Fi.** `next_win_ms_` starts at 0, so the first `loop()` opens a window (`sched.cpp:15`) and `radio_on_()` starts the radio and may scan (`radio.cpp:72-87`) while the host's Wi-Fi from boot is still connecting; `wifi_disable()` follows ≥ 100 ms later (`dev.cpp:481-490`) and may stop the radio mid-window. What `WiFiComponent::disable()` does to a running capture is not visible here. **Fixed (#53):** `node_schedule_()` does not run while `wifi_off_pending_`; after `wifi_disable()` (synchronous in both hosts: ESPHome `disable()` → disconnect + `esp_wifi_stop()`, native the same) the first window waits at least another 500 ms (`dev.cpp:481-490`).
19. **Hybrid / hosted "AP" is whatever AP the host connects to.** Online windows sniff the connected AP (`radio.cpp:50-69`) and `go_low_power_()` adopts its SSID as the AP (`sched.cpp:177-183`); a hosted base follows its AP (`sched.cpp:528-545`). If `wifi:` points at a router instead of the phone hotspot, online and low-power windows follow different timelines. Unclear whether this is supported.
20. **Auto receiver online without settings sync hears no base.** Online `radio_on_()` starts ESP-NOW only for audio (`radio.cpp:65`); base beacons arrive only through `espnow_online_` from `settings_loop_()`, which needs settings sync. So an online auto receiver with `settings_sync: false` can only follow the AP. **Fixed (#53):** Online `radio_on_()` also starts `espnow_online_` for source auto (`radio.cpp:64-65`), so base beacons are heard without settings sync. **Moot (#56):** settings sync is always on.
21. **Blocking scans in `loop()`.** `ap_find_channel_()` blocks ~2 s (`radio.cpp:164`, 13 channels × 150 ms) from `radio_on_()` and `base_manager_()`; everything else in `loop()` (LED, power manager, settings, ESPHome) waits. The LTC task is not affected. **Isolated (#58), still blocking:** `ap_find_channel_()` is the only blocking radio call and lives in the radio executor; it is reached only from `radio_on_()` (receiver window start, channel unknown) and the base's `SCAN` probe (`base_step()`); timing unchanged.
22. **Own-clock ToD is anchored once.** `base_timebase_()` anchors when `!time_anchored_` and then never re-checks (`sched.cpp:283`), unlike `tod_check_()` every 60 s on the AP timeline; the own clock drifts from the time of day by its crystal error. Unclear whether intended.
23. **Two flash writes per ToD anchoring.** `tod_check_()` calls `local_change_()` (saves, `settings.cpp:51`) and then saves again with the raised revision (`status.cpp:232-232`). **Fixed (#53):** `local_change_()` takes a minimum revision; `tod_check_()` passes `tod_revision(rev + 1, now)` and saves once (`status.cpp:229-231`, `settings.cpp:61-66`).
24. **Audio receiver always shows "syncing".** `state_text_()` reports "syncing" whenever `radio_on_flag_` (`status.cpp:75-76`), which is permanently true with `audio_rx_`. **Fixed (#53):** "syncing" is shown while `win_state_ != IDLE` instead of `radio_on_flag_` (`status.cpp:75-76`).

**Races between loop() and callbacks / tasks**

25. `promisc_cb_()` (Wi-Fi task) reads `ap_ssid_` (a `std::string`) and reads / writes `ap_bssid_` without a lock (`radio.cpp:195-215`), while `loop()` assigns `ap_ssid_` (`sched.cpp:178`, `:536`) and writes `ap_bssid_` (`radio.cpp:56`, `sched.cpp:385`). `go_low_power_()` assigns the SSID before it turns an audio receiver's capture off (`sched.cpp:178` vs `:186`). Normally `ap_bssid_known_` is true in those moments so the string is not read, but nothing guarantees it; a reallocation during a read would be a use-after-free. **Fixed (#53):** `promisc_cb_()` copies `ap_bssid_known_`, `ap_bssid_` and a fixed `char ap_ssid_raw_[32]` copy of the SSID under `lock_` and writes the learned BSSID under `lock_`; `loop()` writes `ap_bssid_` under `lock_` and refreshes the SSID copy with `publish_ssid_()` after every `ap_ssid_` assignment.
26. `send_beacon_()` (timer task) reads `session_` outside `lock_` (`radio.cpp:277`) and the origin inside it, so a beacon can pair a new session with the old origin or the reverse (writers: `jam` `sched.cpp:327`, task `dev.cpp:309`, `:321`). It also reads `radio_on_flag_`, `espnow_up_` without the lock; `base_espnow_down_()` stops the timer first (`sched.cpp:432`), which covers `espnow_up_`. **Fixed (#53):** `session_` is read inside the same `lock_` section as the origin and rate (`radio.cpp:278`).
27. `base_espnow_down_()` waits at most 50 ms for an audio frame in flight (`sched.cpp:433`) and deinitialises ESP-NOW even if it did not get the slot; the audio task can then call `esp_now_send()` during or after deinit (it checks `espnow_up_` without the lock, `radio.cpp:379`). **Fixed (#53):** Senders check `espnow_up_` under `lock_` and count themselves in `espnow_sending_`; `base_espnow_down_()` clears `espnow_up_` under `lock_`, waits until `espnow_sending_ == 0` (also covers a beacon callback already running after `esp_timer_stop`), then deinitialises and frees the tx slot (`sched.cpp:430-448`).
28. Plain fields read across contexts without the lock (benign on a 32-bit CPU but not formally synchronised): `follow_changed_` (`dev.cpp:474`), `following_shared_` (`radio.cpp:84`, `sched.cpp:305`, `status.cpp:202`, `:80`), `resync_ms_` in the task (`dev.cpp:357`, written by `apply_settings_` and the setters). **Fixed (#58):** the three are `std::atomic` (same semantics: the writers still update `following_shared_` / `follow_changed_` inside `lock_`; the task reads `resync_ms_` once per iteration).

## What could not be determined from the code

- Whether `esp_now_init()` succeeds in the boot `radio_on_()` of a hosted base (finding 2), and what ESPHome's `WiFiComponent::disable()` does to a running capture (finding 18).
- Whether following a router is a supported setup (finding 19), and whether the own-clock ToD anchoring is meant to be one-shot (finding 22).
- Whether receivers can see a beacon sent between `base_start_tsf_()` and the task handling `BASE_FOLLOW` (finding 10).
