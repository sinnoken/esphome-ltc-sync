#include "ltc_device_priv.h"

namespace ltc_device {

// ---------------------------------------------------------------------------
// settings sync
// ---------------------------------------------------------------------------
static const uint32_t SETTINGS_TX_MS = 1000;

void LtcDevice::load_settings_() {
  group_hash_ = ltc_params::fnv1_hash(cfg_.sync_group);
  uint8_t mac[6];
  esp_efuse_mac_get_default(mac);
  my_id_ = ((uint32_t) mac[2] << 24) | ((uint32_t) mac[3] << 16) | ((uint32_t) mac[4] << 8) | mac[5];
  settings_ = {};
  settings_.magic = ltc_core::SETTINGS_MAGIC;
  settings_.version = ltc_core::SETTINGS_VERSION;
  settings_.group = group_hash_;
  settings_.rev = 0;
  settings_.author = 0;
  settings_.rate = (uint8_t) rate_;
  settings_.origin = base_origin_;
  settings_.resync_ms = resync_ms_;
  settings_.online_ms = online_timeout_ms_;
  settings_.tod = ltc_core::tod_encode(tod_);
  settings_.start_us = -base_origin_;
  settings_.after_change_ms = after_change_ms_;
  ltc_core::SettingsPacket p;
  bool have = store_->load(ltc_params::keys::SETTINGS, &p);
  if (!have) {
    // saved by firmware before #2 (packet version 1): the new group fields keep the YAML values
    ltc_core::SettingsPacketV1 v1;
    if (store_->load(ltc_params::keys::SETTINGS, &v1) && v1.version == 1) {
      p = ltc_core::settings_from_v1(v1, settings_);
      have = true;
    }
  }
  if (have && ltc_core::settings_valid(p, group_hash_) && p.rev > 0) {
    apply_settings_(p, false);
    ESP_LOGI(TAG, "Restored synced settings rev %" PRIu32 " (fps %s)", p.rev, ltc_params::fps_name((Rate) p.rate));
  }
  epoch_.reset(settings_.epoch);  // assume the clock will be on the group's AP timeline
}

void LtcDevice::apply_settings_(const ltc_core::SettingsPacket &s, bool save) {
  rate_ = (Rate) s.rate;
  resync_ms_ = s.resync_ms;
  online_timeout_ms_ = s.online_ms;
  after_change_ms_ = s.after_change_ms;
  base_origin_ = -s.start_us;  // the next Jam (and a base's next boot) starts here
  // before settings_ = s: set_origin_ compares with the previous settings
  set_origin_(OriginSource::SETTINGS, s.origin);
  // time_of_day + UTC offset: the packet's, or ours if it comes from older firmware
  ltc_core::TodSettings t = ltc_core::tod_adopt(s.tod, tod_);
  settings_ = s;
  settings_.tod = ltc_core::tod_encode(t);
  tod_changed_(t);
  if (save && store_->save(ltc_params::keys::SETTINGS, settings_)) store_->flush();  // a power switch has no shutdown hook
}

// ---------------------------------------------------------------------------
// timecode origin (#48)
// ---------------------------------------------------------------------------
// shared_origin_ is the net time of timecode 00:00:00:00 (net = AP TSF on the
// AP timeline, the base's local us on its own clock). This is its only
// writer. Who may replace it:
//
//   source     caller               new origin                            applies when
//   START      start()              start_timecode (base_origin_)         boot, before load_settings_
//   SETTINGS   apply_settings_()    the group's (restored rev > 0,        not on a base on its own clock
//                                   adopted newer rev / author, or a      (the group's origin is on the AP
//                                   local change: Jam, tod_check_, ...)   timeline): rate only
//   TOD_OWN    base_timebase_()     time of day                           base on its own clock, once per
//                                                                         anchoring (time_anchored_)
//   JAM_OWN    jam()                now + start_timecode, new session_    base on its own clock, ToD off
//                                                                         or no valid time
//   OWN_CLOCK  base_own_clock_()    own_origin_ (before it followed)      base gives up on the AP
//   AP_FOLLOW  base_start_tsf_()    the group's: settings_.origin if      base starts following the AP;
//                                   rev > 0, else start_timecode          own_origin_ keeps the old one
//
// Which of these may run is decided by the callers' guards (role, base_on_ap_,
// settings_enabled_(), time_anchored_, settings_newer()); the one rule kept
// here is SETTINGS not touching a base's own-clock origin.
//
// Side effects, all here: the write (with shared_rate_, own_origin_,
// session_) is one lock_ section; time_anchored_ (loop-owned) for the base
// sources; then the event to the task: TIMEBASE (SETTINGS only if rate or
// origin changed), OWN_CLOCK first BASE_OWN, AP_FOLLOW BASE_FOLLOW carrying
// the timebase, START none (start() posts the first TIMEBASE once the task
// runs). Nothing is saved here: SETTINGS is saved and broadcast by
// apply_settings_() / settings_loop_(); the base's own-clock origins are
// never saved. Base beacons carry shared_origin_ (send_beacon_).
void LtcDevice::set_origin_(OriginSource src, int64_t origin) {
  // a base on its own clock keeps its own origin (the group's is on the AP timeline)
  bool keep = src == OriginSource::SETTINGS && cfg_.role == Role::BASE && !base_on_ap_;
  // SETTINGS: called before settings_ = s, so settings_ still holds the previous ones
  bool changed = src != OriginSource::SETTINGS || (uint8_t) rate_ != settings_.rate ||
                 (!keep && origin != settings_.origin);
  portENTER_CRITICAL(&lock_);
  switch (src) {
    case OriginSource::JAM_OWN:
      session_ = esp_random();  // a new own timeline: receivers re-pair
      break;
    case OriginSource::OWN_CLOCK:
      origin = own_origin_;
      break;
    case OriginSource::AP_FOLLOW:
      own_origin_ = shared_origin_;
      origin = settings_.rev > 0 ? settings_.origin : base_origin_;
      break;
    default:
      break;
  }
  if (!keep) shared_origin_ = origin;
  if (src == OriginSource::START || src == OriginSource::SETTINGS || src == OriginSource::AP_FOLLOW)
    shared_rate_ = rate_;
  Rate r = shared_rate_;
  int64_t o = shared_origin_;
  portEXIT_CRITICAL(&lock_);

  if (src == OriginSource::TOD_OWN) time_anchored_ = true;
  if (src == OriginSource::JAM_OWN || src == OriginSource::OWN_CLOCK || src == OriginSource::AP_FOLLOW)
    time_anchored_ = false;

  if (src == OriginSource::START || !changed) return;
  Event e = {};
  if (src == OriginSource::OWN_CLOCK) {
    e.type = Event::BASE_OWN;
    post_(e);
    e = {};
  }
  // AP_FOLLOW: the timebase comes with the switch, so the output restarts on it directly
  e.type = src == OriginSource::AP_FOLLOW ? Event::BASE_FOLLOW : Event::TIMEBASE;
  e.local_us = o + cfg_.output_offset_us;
  e.value = (double) (int) r;
  post_(e);
}

void LtcDevice::local_change_(ltc_core::SettingsPacket s, uint32_t min_rev) {
  s.magic = ltc_core::SETTINGS_MAGIC;
  s.version = ltc_core::SETTINGS_VERSION;
  s.group = group_hash_;
  s.rev = settings_.rev + 1;  // settings_ is always the newest we have seen
  if (s.rev < min_rev) s.rev = min_rev;
  s.author = my_id_;
  apply_settings_(s, true);
  ESP_LOGI(TAG, "Settings changed locally -> rev %" PRIu32 ", broadcasting", s.rev);
  last_settings_tx_ms_ = 0;  // send right away
}

void LtcDevice::receive_settings_(const uint8_t *body) {
  ltc_core::SettingsPacket p;
  memcpy(&p, body, sizeof(p));
  portENTER_CRITICAL(&lock_);
  inbox_ = p;
  inbox_flag_ = true;
  portEXIT_CRITICAL(&lock_);
}

// AP restart (#11): the task reports every good window on the AP timeline
// with the step of its clock; a step moves the group's origin with it (see
// ltc_core::OriginEpoch), through the settings like any change.
void LtcDevice::tsf_window_() {
  portENTER_CRITICAL(&lock_);
  bool w = tsf_win_pending_;
  int64_t jump = tsf_jump_us_;
  tsf_win_pending_ = false;
  portEXIT_CRITICAL(&lock_);
  if (!w) return;
  ltc_core::SettingsPacket s;
  switch (epoch_.on_window(settings_, jump, &s)) {
    case ltc_core::OriginEpoch::Window::NONE:
      break;
    case ltc_core::OriginEpoch::Window::CAUGHT_UP:
      ESP_LOGI(TAG, "AP restarted (TSF stepped %+.0f ms): the group's origin has already moved", (double) jump / 1000.0);
      break;
    case ltc_core::OriginEpoch::Window::REANCHOR:
      ESP_LOGI(TAG, "AP restarted (TSF stepped %+.0f ms): origin moved, timecode continues", (double) jump / 1000.0);
      local_change_(s);
      break;
  }
  origin_ahead_ = epoch_.ahead();
}

void LtcDevice::settings_loop_() {
  tsf_window_();
  // incoming
  portENTER_CRITICAL(&lock_);
  bool have = inbox_flag_;
  ltc_core::SettingsPacket in = inbox_;
  inbox_flag_ = false;
  bool jam = jam_pending_;
  int64_t jn = jam_net_;
  jam_pending_ = false;
  portEXIT_CRITICAL(&lock_);
  if (have && ltc_core::settings_valid(in, group_hash_) && in.author != my_id_ && ltc_core::settings_newer(in, settings_)) {
    ESP_LOGI(TAG, "Adopting settings rev %" PRIu32 " from %08" PRIX32 " (fps %s)", in.rev, in.author,
             ltc_params::fps_name((Rate) in.rate));
    switch (epoch_.on_adopt(&in, settings_)) {
      case ltc_core::OriginEpoch::Adopt::PLAIN:
        apply_settings_(in, true);
        break;
      case ltc_core::OriginEpoch::Adopt::AHEAD:
        // the group moved its origin after an AP restart this clock has not seen yet
        ESP_LOGI(TAG, "Origin is on a newer AP timeline: syncing now");
        apply_settings_(in, true);
        if (win_state_ == WinState::IDLE) sync_now_ = true;
        break;
      case ltc_core::OriginEpoch::Adopt::CONVERT:
        // from a node that missed the AP restart: its origin moved to this timeline
        ESP_LOGI(TAG, "Settings rev %" PRIu32 " are from before the AP restart: origin moved", in.rev);
        local_change_(in, in.rev + 1);
        break;
    }
    origin_ahead_ = epoch_.ahead();
  }
  if (jam) {
    ltc_core::SettingsPacket s = settings_;
    s.origin = jn + base_origin_;  // now = start_timecode
    local_change_(s);
  }
  // outgoing: only while online (connected), so low-power nodes never transmit
  if (own_wifi_) return;  // never online without the host's Wi-Fi: receive only
  if (cfg_.role == Role::BASE) {  // ESP-NOW is up all the time on a base
    if (base_own_radio_() || !espnow_up_ || !host_->wifi_connected()) return;
    uint32_t now = now_ms_();
    if (last_settings_tx_ms_ == 0 || now - last_settings_tx_ms_ >= SETTINGS_TX_MS) {
      last_settings_tx_ms_ = now;
      if (audio_tx_)
        espnow_send_(TX_OTHER, (const uint8_t *) &settings_, sizeof(settings_), 0);  // busy: next second
      else
        esp_now_send(BROADCAST, (const uint8_t *) &settings_, sizeof(settings_));
    }
    return;
  }
  bool online = wifi_phase_() && host_->wifi_connected();
  if (!online) {
    // a window's radio_on_() may use it too (source auto, audio):
    // radio_off_() / go_low_power_() end it then
    if (!win_radio_) espnow_online_stop_();
    return;
  }
  espnow_online_start_();
  uint32_t now = now_ms_();
  if (espnow_online_ && (last_settings_tx_ms_ == 0 || now - last_settings_tx_ms_ >= SETTINGS_TX_MS)) {
    last_settings_tx_ms_ = now;
    esp_now_send(BROADCAST, (const uint8_t *) &settings_, sizeof(settings_));
  }
}

void LtcDevice::espnow_online_start_() {
  if (espnow_online_) return;
  if (esp_now_init() != ESP_OK) return;
  esp_now_register_recv_cb(recv_cb_);
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, BROADCAST, 6);
  peer.channel = 0;
  peer.ifidx = WIFI_IF_STA;
  peer.encrypt = false;
  esp_now_add_peer(&peer);
  espnow_online_ = true;
}

void LtcDevice::espnow_online_stop_() {
  if (!espnow_online_) return;
  esp_now_deinit();
  espnow_online_ = false;
}

// Group settings: recorded in settings_ (a base on its own clock too, so it
// broadcasts them once it follows the AP).
void LtcDevice::set_resync_minutes(float m) {
  ltc_core::SettingsPacket s = settings_;
  s.resync_ms = ltc_params::minutes_to_ms(m);
  // 0 or at least 1 min: the group rejects anything shorter (settings_valid, #59)
  if (s.resync_ms > 0 && s.resync_ms < ltc_params::limits::RESYNC_MIN_MS) s.resync_ms = ltc_params::limits::RESYNC_MIN_MS;
  if (s.resync_ms != settings_.resync_ms) local_change_(s);
  settings_changed_();
}

void LtcDevice::set_online_minutes(float m) {
  ltc_core::SettingsPacket s = settings_;
  s.online_ms = ltc_params::minutes_to_ms(m);
  if (s.online_ms != settings_.online_ms) local_change_(s);
  settings_changed_();
}

void LtcDevice::set_after_change_minutes(float m) {
  ltc_core::SettingsPacket s = settings_;
  s.after_change_ms = ltc_params::minutes_to_ms(m);
  if (s.after_change_ms != settings_.after_change_ms) local_change_(s);
  settings_changed_();
}

std::string LtcDevice::get_start_timecode() const {
  char b[16];
  ltc_core::format_timecode(ltc_core::frames_to_timecode(ltc_core::start_us_to_frames(-base_origin_, rate_), rate_), b,
                            sizeof b);
  return b;
}

// The group's start_timecode at the current fps; applies at the next Jam
// (the running timecode does not change).
bool LtcDevice::set_start_timecode(const std::string &tc) {
  int64_t frames;
  if (ltc_params::parse_timecode(tc.c_str(), rate_, &frames) != nullptr) return false;
  ltc_core::SettingsPacket s = settings_;
  s.start_us = ltc_core::start_frames_to_us(frames, rate_);
  if (s.start_us != settings_.start_us) local_change_(s);
  settings_changed_();
  return true;
}

void LtcDevice::tod_changed_(const ltc_core::TodSettings &t) {
  if (t == tod_) return;
  tod_ = t;
  last_tod_ms_ = 0;        // check (re-anchor) at the next loop
  time_anchored_ = false;  // base on its own clock: anchor again
  ESP_LOGI(TAG, "Time of day %s, UTC offset %s", t.on ? "on" : "off", ltc_params::utc_offset_name(t.offset_min).c_str());
}

void LtcDevice::set_tod_(const ltc_core::TodSettings &t) {
  ltc_core::SettingsPacket s = settings_;
  s.tod = ltc_core::tod_encode(t);
  if (t != tod_) local_change_(s);  // apply_settings_ takes it over
  settings_changed_();
}

void LtcDevice::set_time_of_day(bool on) {
  ltc_core::TodSettings t = tod_;
  t.on = on;
  set_tod_(t);
}

bool LtcDevice::set_utc_offset(const std::string &offset) {
  int m;
  if (!ltc_params::parse_utc_offset(offset, &m)) return false;
  ltc_core::TodSettings t = tod_;
  t.offset_min = m;
  set_tod_(t);
  return true;
}

void LtcDevice::reset_settings() {
  ltc_core::SettingsPacket s = settings_;
  s.rev = 0;
  if (store_->save(ltc_params::keys::SETTINGS, s)) store_->flush();
  ESP_LOGI(TAG, "Synced settings cleared; YAML defaults apply after restart");
}

void LtcDevice::settings_changed_() {
  online_timer_.client_seen = true;  // someone is using it
  if (hybrid_ && online_()) online_timer_.until_ms = now_ms_() + after_change_ms_;
}

}  // namespace ltc_device
