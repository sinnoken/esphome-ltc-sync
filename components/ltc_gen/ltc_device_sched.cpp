#include "ltc_device_priv.h"

// Timebase and per-node runtime API: role / source / audio, Jam, fps, the
// base's timebase (own clock / AP timeline). The scheduler moved to
// ltc_device_window.cpp, ltc_device_power.cpp and ltc_device_base.cpp (#58).
namespace ltc_device {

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

}  // namespace ltc_device
