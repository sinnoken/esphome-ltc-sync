#include "ltc_device_priv.h"

// Base manager: hosted / own radio / stand-alone, background measurement of
// the AP and probes for it. Decisions in ltc_sched.h; radio, Wi-Fi and channel
// changes go through the radio executor (ltc_device_radio.cpp).

namespace ltc_device {

using ltc_sched::BASE_NO_WIFI_MS;
using ltc_sched::BASE_PROBE_MS;
using ltc_sched::PROBE_LISTEN_MS;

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
    next_win_ms_ = ltc_core::NodeSchedule::at(now_ms_() - boot_ms_);  // now (0 is not "now" after 24.8 days, #59)
  } else {
    last_probe_ms_ = now_ms_();
    if (own_wifi_ && channel_ != probe_channel_) {
      ap_channel_known_ = false;
      set_channel_(probe_channel_);  // back to the broadcast channel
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

void LtcDevice::base_manager_() {
  uint32_t now = now_ms_();
  ltc_sched::BaseIn in;
  in.now = now;
  in.hosted = radio_state_ == RadioState::BASE_HOSTED;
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
      uint8_t ch;
      std::string ssid;
      if (host_ap_info_(&ch, &ssid)) {
        channel_ = ch;
        ap_channel_known_ = true;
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
      radio_enter_(RadioState::BASE_OWN_RADIO);  // capture off, ESP-NOW down, host Wi-Fi off, own radio up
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
          radio_enter_(RadioState::BASE_HOSTED);  // AP found: back to the network (Home Assistant, OTA); follows once connected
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
      radio_enter_(RadioState::BASE_HOSTED);  // the AP is there (windows hear it): back to Home Assistant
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
            radio_enter_(RadioState::BASE_HOSTED);  // AP found: back to the network (Home Assistant, OTA); follows once connected
            break;
          case ltc_sched::BaseFound::NOTHING:
          case ltc_sched::BaseFound::FOLLOW:
            // measuring needs the AP's channel; beacons and audio go with it, and
            // come back to the broadcast channel if the measurement fails
            set_channel_(channel_);
            if (!base_on_ap_) {
              probe_channel_ = ch;
              base_follow_ap_();
            }
            break;
        }
      } else {
        set_channel_(ch);  // back to the broadcast channel
      }
      return;
    }
  }
}

}  // namespace ltc_device
