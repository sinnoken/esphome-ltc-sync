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
  settings_.reserved = ltc_core::tod_encode(tod_);
  ltc_core::SettingsPacket p;
  if (store_->load(ltc_params::keys::SETTINGS, &p) && ltc_core::settings_valid(p, group_hash_) && p.rev > 0) {
    apply_settings_(p, false);
    ESP_LOGI(TAG, "Restored synced settings rev %" PRIu32 " (fps %s)", p.rev, ltc_params::fps_name((Rate) p.rate));
  }
}

void LtcDevice::apply_settings_(const ltc_core::SettingsPacket &s, bool save) {
  bool tb_changed = s.rate != settings_.rate || s.origin != settings_.origin;
  rate_ = (Rate) s.rate;
  resync_ms_ = s.resync_ms;
  online_timeout_ms_ = s.online_ms;
  // a base on its own clock keeps its own origin (the group's is on the hotspot timeline)
  bool own_clock = cfg_.role == Role::MASTER && !base_tsf_;
  if (own_clock) tb_changed = s.rate != settings_.rate;
  portENTER_CRITICAL(&lock_);
  shared_rate_ = rate_;
  if (!own_clock) shared_origin_ = s.origin;
  int64_t origin = shared_origin_;
  portEXIT_CRITICAL(&lock_);
  // time_of_day + UTC offset: the packet's, or ours if it comes from older firmware
  ltc_core::TodSettings t = ltc_core::tod_adopt(s.reserved, tod_);
  settings_ = s;
  settings_.reserved = ltc_core::tod_encode(t);
  tod_changed_(t);
  if (save && store_->save(ltc_params::keys::SETTINGS, settings_)) store_->flush();  // a power switch has no shutdown hook
  if (tb_changed && q_ != nullptr) {
    Event e = {};
    e.type = Event::TIMEBASE;
    e.local_us = origin + cfg_.output_offset_us;
    e.value = (double) (int) rate_;
    post_(e);
  }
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

void LtcDevice::settings_loop_() {
  // incoming
  portENTER_CRITICAL(&lock_);
  bool have = inbox_flag_;
  ltc_core::SettingsPacket in = inbox_;
  inbox_flag_ = false;
  bool jam = jam_pending_;
  int64_t jo = jam_origin_;
  jam_pending_ = false;
  portEXIT_CRITICAL(&lock_);
  if (have && ltc_core::settings_valid(in, group_hash_) && in.author != my_id_ && ltc_core::settings_newer(in, settings_)) {
    ESP_LOGI(TAG, "Adopting settings rev %" PRIu32 " from %08" PRIX32 " (fps %s)", in.rev, in.author,
             ltc_params::fps_name((Rate) in.rate));
    apply_settings_(in, true);
  }
  if (jam) {
    ltc_core::SettingsPacket s = settings_;
    s.origin = jo;
    local_change_(s);
  }
  // outgoing: only while online (connected), so low-power nodes never transmit
  if (own_wifi_) return;  // never online without the host's Wi-Fi: receive only
  if (cfg_.role == Role::MASTER) {  // ESP-NOW is up all the time on a base
    if (base_own_radio_ || !espnow_up_ || !host_->wifi_connected()) return;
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
    // a window's radio_on_() may use it too (source espnow, auto, audio):
    // radio_off_() / go_low_power_() end it then
    if (!radio_on_flag_) espnow_online_stop_();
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

// Group settings: a member records them in settings_ (a base on its own clock
// too, so it broadcasts them once it follows the hotspot); others keep them local.
void LtcDevice::set_resync_minutes(float m) {
  if (!settings_member_()) {
    resync_ms_ = ltc_params::minutes_to_ms(m);
    return;
  }
  ltc_core::SettingsPacket s = settings_;
  s.resync_ms = ltc_params::minutes_to_ms(m);
  if (s.resync_ms != settings_.resync_ms) local_change_(s);
  settings_changed_();
}

void LtcDevice::set_online_minutes(float m) {
  if (!settings_member_()) {
    online_timeout_ms_ = ltc_params::minutes_to_ms(m);
    return;
  }
  ltc_core::SettingsPacket s = settings_;
  s.online_ms = ltc_params::minutes_to_ms(m);
  if (s.online_ms != settings_.online_ms) local_change_(s);
  settings_changed_();
}

void LtcDevice::tod_changed_(const ltc_core::TodSettings &t) {
  if (t == tod_) return;
  tod_ = t;
  last_tod_ms_ = 0;        // check (re-anchor) at the next loop
  time_anchored_ = false;  // base on its own clock: anchor again
  ESP_LOGI(TAG, "Time of day %s, UTC offset %s", t.on ? "on" : "off", ltc_params::utc_offset_name(t.offset_min).c_str());
}

void LtcDevice::set_tod_(const ltc_core::TodSettings &t) {
  if (settings_member_()) {
    ltc_core::SettingsPacket s = settings_;
    s.reserved = ltc_core::tod_encode(t);
    if (t != tod_) local_change_(s);  // apply_settings_ takes it over
  } else {
    settings_.reserved = ltc_core::tod_encode(t);  // sent with the next change once synced
    tod_changed_(t);
  }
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
  if (!settings_member_()) return;
  ltc_core::SettingsPacket s = settings_;
  s.rev = 0;
  if (store_->save(ltc_params::keys::SETTINGS, s)) store_->flush();
  ESP_LOGI(TAG, "Synced settings cleared; YAML defaults apply after restart");
}

void LtcDevice::settings_changed_() {
  client_seen_ = true;  // someone is using it
  if (hybrid_ && online_) online_until_ms_ = now_ms_() + cfg_.after_change_ms;
}

}  // namespace ltc_device
