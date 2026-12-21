#include "ltc_device_priv.h"

// Hybrid receiver: online (host Wi-Fi: HA, OTA) <-> low power. Decisions in
// ltc_sched.h; the owner changes go through radio_enter_() (ltc_device_radio.cpp).

namespace ltc_device {

using ltc_sched::OFFLINE_GRACE_MS;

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
  if (online_()) {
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
  radio_enter_(RadioState::LOW_POWER);  // audio: window radio off first; ESP-NOW off, host Wi-Fi off
  // resync on the normal low-power schedule from now on
  next_win_ms_ = sched_.on_low_power(now_ms_() - boot_ms_, resync_ms_, next_win_ms_, ever_synced_);
  // audio: own radio back on for the stream
  next_win_ms_ = ltc_sched::low_power_next_window(now_ms_() - boot_ms_, next_win_ms_, audio_rx_);
}

void LtcDevice::go_online_(uint32_t until_ms) {
  if (!hybrid_) return;
  ESP_LOGI(TAG, "Going online (Wi-Fi, API, OTA)");
  radio_enter_(RadioState::ONLINE);  // window radio off (low-power path), host Wi-Fi on
  keep_bssid_ = false;
  online_timer_.start(now_ms_(), until_ms);
  next_win_ms_ = ltc_core::NodeSchedule::at((now_ms_() - boot_ms_) + 15000);  // resync once connected
}

void LtcDevice::enter_low_power() {
  if (!hybrid_) return;
  if (always_online_()) set_power_mode("hybrid");  // the button means "now", so it also ends always-online
  if (online_()) online_timer_.until_ms = now_ms_();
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
  switch (ltc_sched::power_mode_change(m, online_())) {
    case ltc_sched::ModeChange::NONE:
      break;
    case ltc_sched::ModeChange::WANT_ONLINE:  // online for the regular online time
      want_online_ = true;
      break;
    case ltc_sched::ModeChange::LEAVE_AFTER_GRACE:  // low power after the usual grace time
      online_timer_.until_ms = now + after_change_ms_;
      break;
  }
  return true;
}

void LtcDevice::go_online() {
  if (!hybrid_) return;
  if (online_())
    online_timer_.until_ms = now_ms_() + online_timeout_ms_;
  else
    want_online_ = true;
}

// Hybrid booted to low power (wifi_off_pending_): the host's Wi-Fi from boot
// goes off once, BOOT_WIFI_OFF_MS after boot, unless it went online meanwhile
void LtcDevice::power_boot_step_(uint32_t now) {
  if (!wifi_off_pending_ || !ltc_sched::boot_wifi_off_due(now - boot_ms_)) return;
  wifi_off_pending_ = false;
  if (online_()) return;
  radio_boot_wifi_off_();
  // the first window starts our own radio: not before the host's Wi-Fi
  // (started at boot) is switched off, plus a margin for its stop events
  next_win_ms_ = ltc_sched::first_window_after_wifi_off(now - boot_ms_, next_win_ms_);
}

}  // namespace ltc_device
