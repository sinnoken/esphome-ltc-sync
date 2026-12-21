#include "ltc_device_priv.h"

// Sync windows (WinState): open, end, close and plan the next one. The
// decisions are in ltc_sched.h; the radio goes on / off through the radio
// executor (ltc_device_radio.cpp).

namespace ltc_device {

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
          next_win_ms_ = ltc_core::NodeSchedule::at(t + ltc_sched::retry_ap_not_found_ms(ever_synced_));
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
          uint8_t heard_on = channel_;
          hop_for_base_();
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
            ESP_LOGW(TAG, "No beacons from AP '%s' or a base yet (channel %u)", ap_ssid_.c_str(), heard_on);
          return;
        }
        case ltc_sched::WinClose::FAILED: {
          win_radio_off_();
          ap_channel_known_ = false;  // the AP may have moved channel
          forget_bssid_();            // ... and a restarted phone hotspot has a new BSSID
          hop_for_base_();            // ... and a base with it
          uint32_t retry = ltc_sched::retry_failed_ms(audio_rx_);
          next_win_ms_ = ltc_core::NodeSchedule::at(t + retry);
          ESP_LOGW(TAG, "Sync window failed, retrying in %u s", (unsigned) (retry / 1000));
          break;
        }
      }
      win_state_ = WinState::IDLE;
      break;
    }
  }
}

// A window heard nothing: an auto receiver without an AP name tries the next
// channel for a base (#17); with the radio on (re-armed window) right away.
void LtcDevice::hop_for_base_() {
  if (!ltc_sched::hop_for_base(cfg_.role == Role::RECEIVER, cfg_.source == Source::AUTO, !ap_ssid_.empty(),
                               wifi_phase_()))
    return;
  hop_ch_ = ltc_sched::next_channel(channel_);
  ESP_LOGI(TAG, "No base heard on channel %u: listening on channel %u", channel_, hop_ch_);
  if (win_radio_active_()) set_channel_(hop_ch_);
}

// A phone hotspot that was switched off and on comes back with a new random
// BSSID (and often another channel). The BSSID learned while online is only
// trusted until the first failed window; then match by SSID again.
void LtcDevice::forget_bssid_() {
  keep_bssid_ = false;
  ap_bssid_known_ = false;
}

}  // namespace ltc_device
