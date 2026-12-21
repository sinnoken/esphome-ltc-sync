#include "ltc_device_priv.h"

namespace ltc_device {

using ltc_sched::BASE_NO_WIFI_MS;
using ltc_sched::BASE_PROBE_MS;
using ltc_sched::OFFLINE_GRACE_MS;
using ltc_sched::PROBE_LISTEN_MS;

// Sync windows: the decisions are in ltc_sched.h, this performs them.
void LtcDevice::node_schedule_() {
  uint32_t t = now_ms_() - boot_ms_;
  switch (win_state_) {
    case WinState::IDLE:
      if (ltc_sched::window_due(t, sync_now_, next_win_ms_, probe_listen_)) {
        sync_now_ = false;
        win_radio_on_();
        Event e = {};
        e.type = Event::WINDOW_BEGIN;
        post_(e);
        win_end_ms_ = t + ltc_sched::window_length(ever_synced_, cfg_.window_ms, cfg_.initial_window_ms);
        win_start_ms_ = t;
        win_state_ = WinState::OPEN;
      }
      break;
    case WinState::OPEN: {
      portENTER_CRITICAL(&lock_);
      int n = win_samples_;
      int64_t span = win_span_us_;
      bool need = win_needs_span_;
      portEXIT_CRITICAL(&lock_);
      if (ltc_sched::window_should_end(t, win_start_ms_, win_end_ms_, n, span, need)) {
        portENTER_CRITICAL(&lock_);
        window_result_ = 0;
        portEXIT_CRITICAL(&lock_);
        Event e = {};
        e.type = Event::WINDOW_END;
        post_(e);
        win_state_ = WinState::CLOSING;
      }
      break;
    }
    case WinState::CLOSING: {
      portENTER_CRITICAL(&lock_);
      int r = window_result_;
      int wn = win_samples_;
      portEXIT_CRITICAL(&lock_);
      ltc_sched::WinCloseIn in;
      in.result = r;
      in.base = cfg_.role == Role::BASE;
      in.source_ap = cfg_.source == Source::AP;
      in.ap_channel_known = ap_channel_known_;
      in.ever_synced = ever_synced_;
      ltc_sched::WinClose c = ltc_sched::window_close(in, &base_fail_);
      if (c == ltc_sched::WinClose::PENDING) break;
      ESP_LOGD(TAG, "Sync window closed after %u ms: %d samples, %s", (unsigned) (t - win_start_ms_), wn,
               r > 0 ? "ok" : "failed");
      switch (c) {
        case ltc_sched::WinClose::PENDING:
          break;
        case ltc_sched::WinClose::OK:
          if (!audio_rx_) win_radio_off_();  // audio: the radio stays on for the stream
          if (base_probing_) {
            base_probing_ = false;
            base_start_tsf_(true);  // measured in the background: switch now (one jump)
          }
          if (!ever_synced_) {
            ever_synced_ = true;
            sched_.restart();
            ESP_LOGI(TAG, "Initial sync done, free-running");
          }
          next_win_ms_ = ltc_sched::next_window_ok(
              t, sched_.after_success(t, resync_ms_, wifi_phase_() || cfg_.role == Role::BASE), audio_rx_);
          break;
        case ltc_sched::WinClose::AP_NOT_FOUND:
          // AP not found: rescan on the next window
          win_radio_off_();
          forget_bssid_();
          next_win_ms_ = t + ltc_sched::retry_ap_not_found_ms(ever_synced_);
          break;
        case ltc_sched::WinClose::BASE_GIVE_UP:
          // base: the AP timeline could not be measured; go back to the own
          // clock so output and broadcast continue (measured in the
          // background: still on it, just stop measuring)
          win_radio_off_();
          win_state_ = WinState::IDLE;
          if (base_probing_)
            base_probe_(false);
          else
            base_own_clock_();
          return;
        case ltc_sched::WinClose::BASE_RETRY: {
          Event e = {};
          e.type = Event::WINDOW_BEGIN;
          post_(e);
          win_end_ms_ = t + cfg_.initial_window_ms;
          win_start_ms_ = t;
          win_state_ = WinState::OPEN;
          ESP_LOGW(TAG, "Base: no AP beacons yet (try %u of %u)", (unsigned) base_fail_, (unsigned) ltc_sched::BASE_TRIES);
          return;
        }
        case ltc_sched::WinClose::REARM: {
          // nothing heard yet: keep listening (re-arm, e.g. wifi just connected)
          if (ltc_sched::rearm_rescan(cfg_.source == Source::AUTO, !ap_ssid_.empty(), wifi_phase_(), &rearm_)) {
            radio_off_();  // AUTO: the AP may have come up since: scan again
            ap_channel_known_ = false;
          }
          if (!win_radio_active_()) win_radio_on_();
          Event e = {};
          e.type = Event::WINDOW_BEGIN;
          post_(e);
          win_end_ms_ = t + cfg_.initial_window_ms;
          win_start_ms_ = t;
          win_state_ = WinState::OPEN;
          ap_channel_known_ = false;
          if (cfg_.source == Source::AP)
            ESP_LOGW(TAG, "No beacons from AP '%s' yet", ap_ssid_.c_str());
          else
            ESP_LOGW(TAG, "No beacons from AP '%s' or a base yet (channel %u)", ap_ssid_.c_str(), channel_);
          return;
        }
        case ltc_sched::WinClose::FAILED: {
          win_radio_off_();
          ap_channel_known_ = false;  // the AP may have moved channel
          forget_bssid_();            // ... and a restarted phone hotspot has a new BSSID
          uint32_t retry = ltc_sched::retry_failed_ms(audio_rx_);
          next_win_ms_ = t + retry;
          ESP_LOGW(TAG, "Sync window failed, retrying in %u s", (unsigned) (retry / 1000));
          break;
        }
      }
      win_state_ = WinState::IDLE;
      break;
    }
  }
}

// ---------------------------------------------------------------------------
// hybrid power management: online (ESPHome wifi: HA, OTA) <-> low power
// ---------------------------------------------------------------------------
bool LtcDevice::usb_host_connected_() {
#if SOC_USB_SERIAL_JTAG_SUPPORTED
  return cfg_.usb_keeps_online && usb_serial_jtag_is_connected();
#else
  return false;
#endif
}

void LtcDevice::power_manager_() {
  uint32_t now = now_ms_();
  bool hold = charging_ || ota_active_ || always_online_() || usb_host_connected_();
  bool win_idle = win_state_ == WinState::IDLE;
  if (online_) {
    if (hold) {
      online_timer_.hold(now);
      return;
    }
    bool can_sleep = ever_synced_ || source_ready_();
    bool connected = host_->wifi_connected();
    bool client = host_->client_connected();
    switch (ltc_sched::online_step(online_timer_, now, connected, client, cfg_.online_idle_ms, win_idle, can_sleep)) {
      case ltc_sched::OnlineStep::STAY:
        break;
      case ltc_sched::OnlineStep::NO_CLIENT:
        // nobody (Home Assistant) came to use the online time: save it
        ESP_LOGI(TAG, "No client connected for %u s", (unsigned) (cfg_.online_idle_ms / 1000));
        go_low_power_();
        break;
      case ltc_sched::OnlineStep::NO_NETWORK:
        // online without a network (AP off / out of range) only costs power
        ESP_LOGI(TAG, "No Wi-Fi connection for %u s", (unsigned) (OFFLINE_GRACE_MS / 1000));
        go_low_power_();
        break;
      case ltc_sched::OnlineStep::TIME_UP:
        go_low_power_();
        break;
    }
  } else if (ltc_sched::should_go_online(hold, want_online_, win_idle)) {
    uint32_t stay = ltc_sched::online_stay_ms(want_online_, online_timeout_ms_);
    want_online_ = false;
    go_online_(now + stay);
  }
}

void LtcDevice::go_low_power_() {
  if (!hybrid_) return;
  if (!ssid_configured_ && !learned_ssid_.empty() && learned_ssid_ != ap_ssid_) {
    ap_ssid_ = learned_ssid_;
    publish_ssid_();
    ltc_params::SsidRecord sp{};
    strncpy(sp.ssid, ap_ssid_.c_str(), sizeof(sp.ssid) - 1);
    if (store_->save(ltc_params::keys::AP_SSID, sp)) store_->flush();
  }
  keep_bssid_ = ap_bssid_known_;  // same AP session as while online
  ESP_LOGI(TAG, "Entering low-power mode (AP '%s', channel %u)", ap_ssid_.c_str(), channel_);
  if (audio_rx_) radio_off_();  // the online radio (kept on for audio) is handed back first
  espnow_online_stop_();
  online_ = false;
  host_->wifi_disable();
  // resync on the normal low-power schedule from now on
  next_win_ms_ = sched_.on_low_power(now_ms_() - boot_ms_, resync_ms_, next_win_ms_, ever_synced_);
  // audio: own radio back on for the stream
  next_win_ms_ = ltc_sched::low_power_next_window(now_ms_() - boot_ms_, next_win_ms_, audio_rx_);
}

// A phone hotspot that was switched off and on comes back with a new random
// BSSID (and often another channel). The BSSID learned while online is only
// trusted until the first failed window; then match by SSID again.
void LtcDevice::forget_bssid_() {
  keep_bssid_ = false;
  ap_bssid_known_ = false;
}

void LtcDevice::go_online_(uint32_t until_ms) {
  if (!hybrid_) return;
  ESP_LOGI(TAG, "Going online (Wi-Fi, API, OTA)");
  radio_off_();
  online_ = true;
  keep_bssid_ = false;
  online_timer_.start(now_ms_(), until_ms);
  host_->wifi_enable();
  next_win_ms_ = (now_ms_() - boot_ms_) + 15000;  // resync once connected
}

void LtcDevice::enter_low_power() {
  if (!hybrid_) return;
  if (always_online_()) set_power_mode("hybrid");  // the button means "now", so it also ends always-online
  if (online_) online_timer_.until_ms = now_ms_();
}

bool LtcDevice::set_role(const std::string &role) {
  Role r;
  if (!ltc_params::parse_role(role, &r)) return false;
  uint8_t b = (uint8_t) r;
  if (!store_->save(ltc_params::keys::ROLE, b)) return false;
  store_->flush();
  ESP_LOGI(TAG, "Role: %s (applied after restart)", ltc_params::role_name(r));
  return true;
}

bool LtcDevice::set_source(const std::string &source) {
  Source x;
  bool always_online;  // the old value "wifi" = ap + always_online
  if (!ltc_params::parse_source(source, &x, &always_online)) return false;
  if (cfg_.role == Role::BASE) ESP_LOGW(TAG, "A base has no time source: '%s' only applies as a receiver", source.c_str());
  uint8_t b = (uint8_t) x;
  if (!store_->save(ltc_params::keys::SOURCE, b)) return false;
  if (always_online && hybrid_) set_power_mode("always_online");  // flushes too
  store_->flush();
  ESP_LOGI(TAG, "Time source: %s%s (applied after restart)", ltc_params::source_name(x),
           always_online ? ", power mode always_online" : "");
  return true;
}

bool LtcDevice::set_audio(const std::string &audio) {
  ltc_params::Audio a;
  if (!ltc_params::parse_audio(audio, &a)) return false;
  uint8_t b = (uint8_t) a;
  if (!store_->save(ltc_params::keys::AUDIO, b)) return false;
  store_->flush();
  ESP_LOGI(TAG, "Audio: %s (applied after restart)", ltc_params::audio_name(a));
  return true;
}

bool LtcDevice::set_power_mode(const std::string &mode) {
  ltc_params::PowerMode m;
  if (!ltc_params::parse_power_mode(mode, &m)) return false;
  if (!hybrid_) return false;  // only nodes that can go online (AP source with the host's Wi-Fi)
  if (m == power_mode_) return true;
  power_mode_ = m;
  uint8_t b = (uint8_t) m;
  if (store_->save(ltc_params::keys::POWER_MODE, b)) store_->flush();
  ESP_LOGI(TAG, "Power mode: %s", ltc_params::power_mode_name(m));
  uint32_t now = now_ms_();
  switch (ltc_sched::power_mode_change(m, online_)) {
    case ltc_sched::ModeChange::NONE:
      break;
    case ltc_sched::ModeChange::WANT_ONLINE:  // online for the regular online time
      want_online_ = true;
      break;
    case ltc_sched::ModeChange::LEAVE_AFTER_GRACE:  // low power after the usual grace time
      online_timer_.until_ms = now + cfg_.after_change_ms;
      break;
  }
  return true;
}

void LtcDevice::go_online() {
  if (!hybrid_) return;
  if (online_)
    online_timer_.until_ms = now_ms_() + online_timeout_ms_;
  else
    want_online_ = true;
}

void LtcDevice::base_timebase_() {
  if (!tod_.on || time_anchored_ || !host_->time_valid()) return;
  if (base_on_ap_) return;  // on the AP timeline: tod_check_()
  struct timeval tv;
  gettimeofday(&tv, nullptr);
  int64_t net = esp_timer_get_time();
  int64_t tod = ltc_core::time_of_day_us(tv.tv_sec, (int32_t) tv.tv_usec, tod_.offset_min);
  portENTER_CRITICAL(&lock_);
  shared_origin_ = ltc_core::tod_origin(net, tod);
  Rate r = shared_rate_;
  int64_t o = shared_origin_;
  portEXIT_CRITICAL(&lock_);
  time_anchored_ = true;
  Event e = {};
  e.type = Event::TIMEBASE;
  e.local_us = o + cfg_.output_offset_us;
  e.value = (double) (int) r;
  post_(e);
  ESP_LOGI(TAG, "Timecode anchored to time of day");
}

void LtcDevice::jam() {
  // AUTO receiver following a base: the base's timeline is not the group's
  if (cfg_.source == Source::AUTO && cfg_.role == Role::RECEIVER && following_shared_ == Follow::BASE) {
    sync_now();
    return;
  }
  if (settings_enabled_()) {
    // timecode restarts at start_timecode now, on every node (synced)
    Event e = {};
    e.type = Event::JAM;
    post_(e);
    settings_changed_();
    return;
  }
  // base on its own clock (W3): restart its own timeline
  time_anchored_ = false;
  if (tod_.on && host_->time_valid()) return;  // loop() re-anchors to time of day
  int64_t net = esp_timer_get_time();  // own clock: net = local time
  portENTER_CRITICAL(&lock_);
  shared_origin_ = net + base_origin_;
  session_ = esp_random();
  Rate r = shared_rate_;
  int64_t o = shared_origin_;
  portEXIT_CRITICAL(&lock_);
  Event e = {};
  e.type = Event::TIMEBASE;
  e.local_us = o + cfg_.output_offset_us;
  e.value = (double) (int) r;
  post_(e);
}

bool LtcDevice::set_fps(const std::string &fps) {
  Rate r;
  if (!ltc_params::parse_fps(fps, &r)) return false;
  // recorded in the group settings (every device is a member); a base on its
  // own clock too, so it broadcasts the same fps once it follows the AP
  // (apply_settings_ keeps its own origin)
  if ((uint8_t) r != settings_.rate) {
    ltc_core::SettingsPacket s = settings_;
    s.rate = (uint8_t) r;
    local_change_(s);
  }
  settings_changed_();
  return true;
}

// ---------------------------------------------------------------------------
// base: follow the AP timeline when there is one, otherwise be the clock
// ---------------------------------------------------------------------------
void LtcDevice::win_radio_on_() {
  if (cfg_.role != Role::BASE) {
    radio_on_();
    return;
  }
  if (capture_on_) return;
  if (!base_own_radio_ && !own_wifi_) {
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
      portENTER_CRITICAL(&lock_);
      memcpy(ap_bssid_, ap.bssid, 6);
      ap_bssid_known_ = true;
      portEXIT_CRITICAL(&lock_);
    }
    esp_wifi_get_ps(&saved_ps_);
    esp_wifi_set_ps(WIFI_PS_NONE);
  } else {
    ap_bssid_known_ = false;  // own radio: match the AP by name
  }
  start_beacon_capture_();
  capture_on_ = true;
}

void LtcDevice::win_radio_off_() {
  if (cfg_.role != Role::BASE) {
    radio_off_();
    return;
  }
  if (!capture_on_) return;
  esp_wifi_set_promiscuous(false);
  if (!base_own_radio_ && !own_wifi_) esp_wifi_set_ps(saved_ps_);
  capture_on_ = false;
}

void LtcDevice::base_espnow_up_() {
  if (espnow_up_) return;
  if (esp_now_init() != ESP_OK) {
    ESP_LOGE(TAG, "esp_now_init failed");
    return;
  }
  esp_now_register_send_cb(send_cb_);
  esp_now_register_recv_cb(recv_cb_);
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, BROADCAST, 6);
  peer.channel = 0;  // current channel
  peer.ifidx = WIFI_IF_STA;
  peer.encrypt = false;
  esp_now_add_peer(&peer);
  audio_rate_();
  portENTER_CRITICAL(&lock_);
  espnow_up_ = true;
  portEXIT_CRITICAL(&lock_);
  if (beacon_timer_ != nullptr && !esp_timer_is_active(beacon_timer_)) esp_timer_start_periodic(beacon_timer_, 100000);
}

void LtcDevice::base_espnow_down_() {
  if (!espnow_up_) return;
  if (beacon_timer_ != nullptr) esp_timer_stop(beacon_timer_);  // no more beacons
  // senders check espnow_up_ under the lock: none starts after this, and a
  // beacon (timer callback already running) or audio frame that passed the
  // check is waited for, so no esp_now_send() runs during or after deinit
  portENTER_CRITICAL(&lock_);
  espnow_up_ = false;
  portEXIT_CRITICAL(&lock_);
  for (;;) {
    portENTER_CRITICAL(&lock_);
    int busy = espnow_sending_;
    portEXIT_CRITICAL(&lock_);
    if (busy == 0) break;
    vTaskDelay(1);
  }
  esp_now_deinit();
  if (audio_tx_) tx_release_();  // no send callback comes for a frame still in the air
}

void LtcDevice::base_reconnect_() {
  base_espnow_down_();
  esp_wifi_stop();
  base_own_radio_ = false;
  base_lost_ms_ = now_ms_();
  host_->wifi_enable();
  ESP_LOGI(TAG, "Base: AP found, reconnecting");
}

void LtcDevice::base_own_clock_() {
  base_on_ap_ = false;
  base_fail_ = 0;
  ap_channel_known_ = false;
  last_probe_ms_ = now_ms_();
  portENTER_CRITICAL(&lock_);
  shared_origin_ = own_origin_;
  Rate r = shared_rate_;
  int64_t o = shared_origin_;
  portEXIT_CRITICAL(&lock_);
  time_anchored_ = false;
  Event e = {};
  e.type = Event::BASE_OWN;
  post_(e);
  e = {};
  e.type = Event::TIMEBASE;
  e.local_us = o + cfg_.output_offset_us;
  e.value = (double) (int) r;
  post_(e);
  ESP_LOGW(TAG, "Base: could not follow the AP, back to the own clock");
}

bool LtcDevice::net_now_(int64_t *net) {
  int64_t now = esp_timer_get_time();
  portENTER_CRITICAL(&lock_);
  bool valid = nm_valid_;
  double n = nm_net_ + nm_rate_ * (double) (now - nm_local_);
  portEXIT_CRITICAL(&lock_);
  if (valid) *net = (int64_t) llround(n);
  return valid;
}

void LtcDevice::base_radio_up_() {
  esp_wifi_set_mode(WIFI_MODE_STA);
  esp_wifi_start();
  esp_wifi_set_ps(WIFI_PS_NONE);
  if (cfg_.channel != 0 && !ap_channel_known_) channel_ = cfg_.channel;
  esp_wifi_set_channel(channel_, WIFI_SECOND_CHAN_NONE);
  base_espnow_up_();
}

// Base on its own clock (hosted, or stand-alone on its own radio): sync
// windows measure the AP into a separate clock while output, beacons, audio
// and session carry on unchanged. Success: base_start_tsf_(true). Failure:
// stop measuring (own radio: back to the broadcast channel), try again
// BASE_PROBE_MS later; nothing else changes.
void LtcDevice::base_probe_(bool on) {
  base_probing_ = on;
  base_fail_ = 0;
  if (on) {
    ever_synced_ = false;  // first windows: initial length, rate span
    next_win_ms_ = 0;
  } else {
    last_probe_ms_ = now_ms_();
    if (own_wifi_ && channel_ != probe_channel_) {
      channel_ = probe_channel_;
      ap_channel_known_ = false;
      esp_wifi_set_channel(channel_, WIFI_SECOND_CHAN_NONE);
    }
  }
  Event e = {};
  e.type = Event::BASE_PROBE;
  e.value = on ? 1 : 0;
  post_(e);
  if (on)
    ESP_LOGI(TAG, "Base: measuring the AP (output stays on the own clock)");
  else
    ESP_LOGW(TAG, "Base: could not measure the AP, staying on the own clock (retry in %u s)",
             (unsigned) (BASE_PROBE_MS / 1000));
}

// Follow the AP once it is measured (in the background, the output stays on
// the own clock); without memory for a second clock, measure on the output's
void LtcDevice::base_follow_ap_() {
  if (probe_clock_ != nullptr)
    base_probe_(true);
  else
    base_start_tsf_();
}

void LtcDevice::base_start_tsf_(bool measured) {
  base_on_ap_ = true;
  base_fail_ = 0;
  portENTER_CRITICAL(&lock_);
  own_origin_ = shared_origin_;
  // the group's origin on the AP timeline (synced settings, else start_timecode)
  shared_origin_ = settings_.rev > 0 ? settings_.origin : base_origin_;
  shared_rate_ = rate_;
  Rate r = shared_rate_;
  int64_t o = shared_origin_;
  portEXIT_CRITICAL(&lock_);
  time_anchored_ = false;
  if (!measured) {
    ever_synced_ = false;
    next_win_ms_ = 0;
  }
  // the timebase comes with the switch, so the output restarts on it directly
  Event e = {};
  e.type = Event::BASE_FOLLOW;
  e.local_us = o + cfg_.output_offset_us;
  e.value = (double) (int) r;
  post_(e);
  ESP_LOGI(TAG, "Base: following the AP timeline (receivers jump once)");
}

void LtcDevice::base_manager_() {
  uint32_t now = now_ms_();
  ltc_sched::BaseIn in;
  in.now = now;
  in.hosted = !own_wifi_ && !base_own_radio_;
  in.connected = in.hosted && host_->wifi_connected();
  in.own_wifi = own_wifi_;
  in.ssid_known = !ap_ssid_.empty();
  in.channel_set = cfg_.channel != 0;
  in.win_idle = win_state_ == WinState::IDLE;
  in.probe_listen = probe_listen_;
  in.probing = base_probing_;
  in.on_ap = base_on_ap_;
  in.ap_channel_known = ap_channel_known_;
  in.audio_tx = audio_tx_;
  in.lost_ms = base_lost_ms_;
  in.probe_until_ms = probe_until_ms_;
  in.last_probe_ms = last_probe_ms_;
  ltc_sched::BaseStep step = ltc_sched::base_step(in);
  switch (step) {
    case ltc_sched::BaseStep::NONE:
      return;
    case ltc_sched::BaseStep::CONNECTED: {
      base_lost_ms_ = now;
      wifi_ap_record_t ap;
      if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        channel_ = ap.primary;
        ap_channel_known_ = true;
        std::string ssid((const char *) ap.ssid);
        if (!ssid_configured_ && !ssid.empty() && ssid != ap_ssid_) {
          ap_ssid_ = ssid;
          publish_ssid_();
          ltc_params::SsidRecord sp{};
          strncpy(sp.ssid, ssid.c_str(), sizeof(sp.ssid) - 1);
          if (store_->save(ltc_params::keys::AP_SSID, sp)) store_->flush();
        }
      }
      base_espnow_up_();  // after the host's Wi-Fi came back
      // follow the AP once it is measured (in the background, the output
      // stays on the own clock); after a failed attempt wait a minute
      if (ltc_sched::base_connected_follow(now, base_on_ap_, base_probing_, last_probe_ms_)) base_follow_ap_();
      return;
    }
    case ltc_sched::BaseStep::OWN_RADIO: {
      // no network: a scanning Wi-Fi stack hops channels, so run the radio
      // ourselves on the broadcast channel (without an AP name it stays on it)
      if (base_probing_) {
        base_probing_ = false;  // the measurement needs the network: stop it quietly
        Event e = {};
        e.type = Event::BASE_PROBE;
        e.value = 0;
        post_(e);
      }
      win_radio_off_();
      base_espnow_down_();
      host_->wifi_disable();
      base_own_radio_ = true;
      base_radio_up_();
      last_probe_ms_ = now;
      ESP_LOGI(TAG, "Base: no Wi-Fi for %u s, broadcasting on channel %u%s", (unsigned) (BASE_NO_WIFI_MS / 1000), channel_,
               ap_ssid_.empty() ? " (no AP name: staying on it)" : "");
      return;
    }
    case ltc_sched::BaseStep::LISTEN_END: {
      bool heard = ap_bssid_known_;
      win_radio_off_();
      probe_listen_ = false;
      if (!heard) return;
      ap_channel_known_ = true;
      ESP_LOGI(TAG, "Base: AP '%s' heard on channel %u", ap_ssid_.c_str(), channel_);
      switch (ltc_sched::base_found(own_wifi_, base_on_ap_)) {
        case ltc_sched::BaseFound::NOTHING:
          break;
        case ltc_sched::BaseFound::RECONNECT:
          base_reconnect_();  // back to the network (Home Assistant, OTA); follows once connected
          break;
        case ltc_sched::BaseFound::FOLLOW:
          probe_channel_ = channel_;  // same channel: nothing to restore on failure
          base_follow_ap_();
          break;
      }
      return;
    }
    case ltc_sched::BaseStep::RECONNECT:
      last_probe_ms_ = now;
      base_reconnect_();  // the AP is there (windows hear it): back to Home Assistant
      return;
    case ltc_sched::BaseStep::LISTEN_START:
      // Broadcasting audio: a channel scan leaves this channel for ~2 s and cuts
      // the stream every probe. Listen for the AP here instead (also while
      // following it and it was lost); an AP that came back on another
      // channel is found once audio is off.
      last_probe_ms_ = now;
      probe_listen_ = true;  // before the capture starts: no samples from the probe
      win_radio_on_();
      probe_until_ms_ = now + PROBE_LISTEN_MS;
      return;
    case ltc_sched::BaseStep::SCAN: {
      last_probe_ms_ = now;
      uint8_t ch = channel_;
      if (ap_find_channel_()) {
        ap_channel_known_ = true;
        switch (ltc_sched::base_found(own_wifi_, base_on_ap_)) {
          case ltc_sched::BaseFound::RECONNECT:
            base_reconnect_();  // back to the network (Home Assistant, OTA); follows once connected
            break;
          case ltc_sched::BaseFound::NOTHING:
          case ltc_sched::BaseFound::FOLLOW:
            // measuring needs the AP's channel; beacons and audio go with it, and
            // come back to the broadcast channel if the measurement fails
            esp_wifi_set_channel(channel_, WIFI_SECOND_CHAN_NONE);
            if (!base_on_ap_) {
              probe_channel_ = ch;
              base_follow_ap_();
            }
            break;
        }
      } else {
        channel_ = ch;
        esp_wifi_set_channel(channel_, WIFI_SECOND_CHAN_NONE);  // back to the broadcast channel
      }
      return;
    }
  }
}

}  // namespace ltc_device
