#include "ltc_device_priv.h"

namespace ltc_device {

static const uint32_t LED_BLINK_MS = 2000;   // blink mode: one flash every 2 s while locked
static const uint32_t LED_FLASH_MS = 60;
static const uint32_t TOD_CHECK_MS = 60000;

void LtcDevice::read_temperature_() {
#if SOC_TEMP_SENSOR_SUPPORTED
  if (tsens_ == nullptr) return;
  float t;
  if (temperature_sensor_get_celsius(tsens_, &t) != ESP_OK) return;
  last_temp_ = t;
  // Skip while the radio heats the die during a sync window (base: capture;
  // its ESP-NOW broadcast is always on) and while a base sends audio.
  if ((cfg_.role == Role::NODE || base_tsf_) && cfg_.temperature_compensation && !win_radio_active_() && !audio_tx_) {
    Event e = {};
    e.type = Event::TEMPERATURE;
    e.local_us = esp_timer_get_time();
    e.value = t;
    post_(e);
  }
#endif
}

std::string LtcDevice::timecode() const {
  portENTER_CRITICAL(const_cast<portMUX_TYPE *>(&lock_));
  ltc_core::Timecode tc = stats_.tc;
  portEXIT_CRITICAL(const_cast<portMUX_TYPE *>(&lock_));
  char b[16];
  ltc_core::format_timecode(tc, b, sizeof b);
  return b;
}

bool LtcDevice::is_locked() const {
  portENTER_CRITICAL(const_cast<portMUX_TYPE *>(&lock_));
  bool l = stats_.locked && synced_;
  portEXIT_CRITICAL(const_cast<portMUX_TYPE *>(&lock_));
  return l;
}

Snapshot LtcDevice::snapshot() {
  Snapshot r;
  portENTER_CRITICAL(&lock_);
  r.stats = stats_;
  r.synced = synced_;
  int64_t anchor = last_anchor_local_;
  char ssid[sizeof(hs_ssid_) + 1];
  uint8_t sl = hs_ssid_len_;
  memcpy(ssid, hs_ssid_, sl);
  uint8_t bssid[6];
  memcpy(bssid, hs_bssid_, 6);
  bool bssid_known = hs_bssid_known_;
  portEXIT_CRITICAL(&lock_);
  ssid[sl] = 0;
  // the AP ESPHome's wifi component is connected to wins while online
  std::string ap = wifi_phase_() && !learned_ssid_.empty() ? learned_ssid_ : std::string(ssid);
  if (!ap.empty() && bssid_known) {
    char b[24];
    snprintf(b, sizeof b, " (%02x:%02x:%02x:%02x:%02x:%02x)", bssid[0], bssid[1], bssid[2], bssid[3], bssid[4], bssid[5]);
    ap += b;
  }
  if (ap != last_ref_ap_) {
    // BSSID alone appearing for the same SSID is learning, not a change
    if (!last_ref_ap_.empty() && !ap.empty() &&
        !(ap.compare(0, last_ref_ap_.size(), last_ref_ap_) == 0 || last_ref_ap_.compare(0, ap.size(), ap) == 0))
      ESP_LOGW(TAG, "Reference AP changed: %s -> %s: all nodes of a group must use the same AP", last_ref_ap_.c_str(),
               ap.c_str());
    if (!ap.empty()) last_ref_ap_ = ap;
  }
  r.reference_ap = ap.empty() ? last_ref_ap_ : ap;
  r.locked = r.stats.locked && r.synced;
  r.temperature = last_temp_;
  r.battery_v = battery_v_;
  r.battery_readings = battery_readings_;
  r.low_battery = low_battery_;
  r.state = state_text_(r.stats, r.synced, anchor);
  return r;
}

std::string LtcDevice::state_text_(const ltc_core::Stats &st, bool synced, int64_t anchor) {
  std::string s;
  if (cfg_.role == Role::MASTER)
    s = !base_tsf_ ? "base, own clock" : synced ? "base, hotspot timeline" : "base, hotspot lost, free-run";
  else if (!st.clock_valid)
    s = cfg_.source == Source::ESPNOW ? "waiting for master"
        : cfg_.source == Source::WIFI ? "waiting for wifi"
        : cfg_.source == Source::AUTO ? "waiting for hotspot or base"
                                      : "waiting for hotspot";
  else if (cfg_.source == Source::WIFI)
    s = synced ? "online (beacon sync)" : "wifi lost, free-run";
  else if (hybrid_ && online_ && always_online_())
    s = synced ? "online (always)" : "online, waiting for sync";
  else if (hybrid_ && online_)
    s = synced ? "online, low power in " + std::to_string((int) ((int32_t) (online_until_ms_ - now_ms_()) / 60000 + 1)) + " min"
               : "online, waiting for sync";
  else if (win_state_ != WinState::IDLE)
    s = "syncing";
  else {
    int64_t mins = (esp_timer_get_time() - anchor) / 60000000LL;
    s = "free-run (" + std::to_string((int) mins) + " min since sync" +
        (cfg_.source == Source::AUTO && following_shared_ == Follow::BASE ? ", base)" : ")");
  }
  return s;
}

// One line with what the sensors show, for the serial log (ESPHome does not
// log sensor values at DEBUG any more). Enabled with `log_stats:`.
void LtcDevice::log_stats_(const ltc_core::Stats &st, bool synced, int64_t anchor) {
  char tc[16];
  ltc_core::format_timecode(st.tc, tc, sizeof tc);
  portENTER_CRITICAL(&lock_);
  bool learned = model_learned_;
  int npts = model_points_;
  double spread = model_spread_;
  portEXIT_CRITICAL(&lock_);
  if (audio_ != nullptr) audio_->log(true);
  if (cfg_.role == Role::MASTER) {
    ESP_LOGI(TAG, "stats: %s, tc %s", state_text_(st, synced, anchor).c_str(), tc);
    return;
  }
  char bat[24] = "";
  if (adc_ != nullptr && battery_readings_ > 0) snprintf(bat, sizeof bat, " | bat %.2f V", battery_v_);
  ESP_LOGI(TAG, "stats: %s | tc %s | locked %s | ppm %.3f | sync err %.0f us | phase rms %.1f us | %.1f C | model %s (%d pts, %.1f C spread)%s",
           state_text_(st, synced, anchor).c_str(), tc, (st.locked && synced) ? "yes" : "no", st.ppm,
           st.sync_residual_us, st.rms_err_us, last_temp_, learned ? "learned" : "not yet", npts, spread, bat);
}

void LtcDevice::note_window_progress_() {
  const ltc_core::SyncClock &wc = probing_ ? *probe_clock_ : engine_.clock();
  int n = wc.window_samples();
  int64_t span = wc.window_span_us();
  portENTER_CRITICAL(&lock_);
  win_samples_ = n;
  win_span_us_ = span;
  portEXIT_CRITICAL(&lock_);
}

void LtcDevice::save_model_() {
  portENTER_CRITICAL(&lock_);
  bool learned = model_learned_;
  ltc_params::TempModelRecord p = {ltc_params::TEMP_MODEL_MAGIC, model_c_[0], model_c_[1], model_c_[2], model_range_[0], model_range_[1]};
  int npts = model_points_;
  double spread = model_spread_;
  portEXIT_CRITICAL(&lock_);
  if (!learned) {
    ESP_LOGI(TAG, "Temperature model not learned yet (%d points, %.1f C spread; needs 3 points over 2 C): not saved",
             npts, spread);
    return;
  }
  if (store_->save(ltc_params::keys::TEMP_MODEL, p))
    ESP_LOGI(TAG, "Saved temperature model c0=%.3f c1=%.4f c2=%.5f (learned %.1f..%.1f C)", p.c0, p.c1, p.c2, p.lo,
             p.hi);
}

// ---------------------------------------------------------------------------
// locked LED and battery voltage (board features, same on every build)
// ---------------------------------------------------------------------------
void LtcDevice::update_led_() {
  if (hw_.led_pin < 0) return;
  portENTER_CRITICAL(&lock_);
  int on = (stats_.locked && synced_) ? 1 : 0;
  portEXIT_CRITICAL(&lock_);
  if (on && cfg_.led_mode == ltc_params::LedMode::BLINK) on = (now_ms_() % LED_BLINK_MS) < LED_FLASH_MS ? 1 : 0;
  if (on != led_state_) {
    led_state_ = on;
    gpio_set_level((gpio_num_t) hw_.led_pin, on);
  }
}

// Battery: warning flag (entity), and below the cutoff for 3 readings 5 s
// apart: stop the LTC and deep sleep, so the cell is not drained (a Li-ion
// without protection is damaged below ~3.0 V). Not while USB / charging power
// it, and not without a battery (reading near 0 V).
void LtcDevice::battery_check_(float v) {
  bool present = v > 0.5f;
  float warn = cfg_.low_battery_warning_v, cut = cfg_.low_battery_cutoff_v;
  if (warn > 0 && present) {
    if (!low_battery_ && v < warn) {
      low_battery_ = true;
      ESP_LOGW(TAG, "Low battery: %.2f V", v);
    } else if (low_battery_ && v > warn + 0.1f) {
      low_battery_ = false;
    }
  }
  bool powered = charging_;
#if SOC_USB_SERIAL_JTAG_SUPPORTED
  powered = powered || usb_serial_jtag_is_connected();
#endif
  if (cut > 0 && present && !powered && v < cut) {
    if (++low_count_ >= 3) low_battery_shutdown_();
  } else {
    low_count_ = 0;
  }
}

void LtcDevice::low_battery_shutdown_() {
  ESP_LOGE(TAG, "Battery %.2f V below %.2f V: LTC off, deep sleep (charge, then power cycle)", battery_v_,
           cfg_.low_battery_cutoff_v);
  if (chan_ != nullptr) rmt_disable(chan_);
  for (int p : {hw_.pin, hw_.line_pin, hw_.pps_pin, hw_.led_pin}) {
    if (p < 0) continue;
    gpio_reset_pin((gpio_num_t) p);
    gpio_set_direction((gpio_num_t) p, GPIO_MODE_INPUT);  // nothing driven while asleep
  }
  if (store_ != nullptr) store_->flush();
  host_->before_deep_sleep();
  esp_wifi_stop();
  vTaskDelay(pdMS_TO_TICKS(200));  // let the log line out
  esp_deep_sleep_start();          // no wake-up source: sleeps until reset / power cycle
}

// Timecode = time of day (the group's time_of_day switch). A receiver online
// with a valid clock (SNTP / Home Assistant), or a base on the hotspot
// timeline, compares the group's origin with the time of day (UTC + the
// group's offset) every minute and, if it is off by more than 2 frames (start,
// hotspot TSF reset, crystal drift, offset change), sets it as a synced
// setting: the whole group moves together, so the nodes stay aligned to each
// other. The revision is the time in minutes, so it wins over the group's
// counter even if it was missed.
void LtcDevice::tod_check_() {
  if (!tod_.on) return;
  bool base = cfg_.role == Role::MASTER && base_tsf_;
  bool recv = cfg_.role == Role::NODE && settings_enabled_() &&
              !(cfg_.source == Source::AUTO && following_shared_ == Follow::BASE) && host_->wifi_connected();
  if (!base && !recv) return;
  uint32_t now_ms = now_ms_();
  if (last_tod_ms_ != 0 && now_ms - last_tod_ms_ < TOD_CHECK_MS) return;
  if (!host_->time_valid()) return;
  int64_t net;
  if (!net_now_(&net)) return;
  last_tod_ms_ = now_ms;
  struct timeval tv;
  gettimeofday(&tv, nullptr);
  int64_t tod = ltc_core::time_of_day_us(tv.tv_sec, (int32_t) tv.tv_usec, tod_.offset_min);
  portENTER_CRITICAL(&lock_);
  int64_t cur = shared_origin_;
  Rate r = shared_rate_;
  portEXIT_CRITICAL(&lock_);
  int64_t origin, diff;
  if (!ltc_core::tod_check(net, tod, cur, r, &origin, &diff)) return;
  if (!settings_enabled_()) {  // base without settings sync
    portENTER_CRITICAL(&lock_);
    shared_origin_ = origin;
    portEXIT_CRITICAL(&lock_);
    Event e = {};
    e.type = Event::TIMEBASE;
    e.local_us = origin + cfg_.output_offset_us;
    e.value = (double) (int) r;
    post_(e);
  } else {
    ltc_core::SettingsPacket sp = settings_;
    sp.origin = origin;
    // one save: the revision is raised to the UNIX minute inside local_change_
    local_change_(sp, ltc_core::tod_revision(settings_.rev + 1, tv.tv_sec));
  }
  ESP_LOGI(TAG, "Timecode anchored to time of day (was off by %.0f ms)", (double) diff / 1000.0);
}

void LtcDevice::battery_init_() {
  if (hw_.battery_pin < 0) return;
  adc_unit_t unit;
  if (adc_oneshot_io_to_channel(hw_.battery_pin, &unit, &adc_ch_) != ESP_OK) {
    ESP_LOGE(TAG, "battery_pin GPIO%d is not an ADC pin", hw_.battery_pin);
    return;
  }
  adc_oneshot_unit_init_cfg_t ucfg = {};
  ucfg.unit_id = unit;
  if (adc_oneshot_new_unit(&ucfg, &adc_) != ESP_OK) {
    ESP_LOGE(TAG, "ADC unit %d busy (another adc sensor?): no battery voltage", (int) unit + 1);
    adc_ = nullptr;
    return;
  }
  adc_oneshot_chan_cfg_t ccfg = {};
  ccfg.atten = ADC_ATTEN_DB_12;  // up to ~3.1 V at the pin
  ccfg.bitwidth = ADC_BITWIDTH_DEFAULT;
  adc_oneshot_config_channel(adc_, adc_ch_, &ccfg);
  // factory calibration (eFuse), as ESPHome's adc sensor does
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
  adc_cali_curve_fitting_config_t cal = {};
  cal.unit_id = unit;
  cal.chan = adc_ch_;
  cal.atten = ADC_ATTEN_DB_12;
  cal.bitwidth = ADC_BITWIDTH_DEFAULT;
  if (adc_cali_create_scheme_curve_fitting(&cal, &cali_) != ESP_OK) cali_ = nullptr;
#elif ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED
  adc_cali_line_fitting_config_t cal = {};
  cal.unit_id = unit;
  cal.atten = ADC_ATTEN_DB_12;
  cal.bitwidth = ADC_BITWIDTH_DEFAULT;
  if (adc_cali_create_scheme_line_fitting(&cal, &cali_) != ESP_OK) cali_ = nullptr;
#endif
  if (cali_ == nullptr) ESP_LOGW(TAG, "ADC not calibrated: battery voltage is approximate");
}

void LtcDevice::read_battery_() {
  int sum = 0, n = 0;
  for (int i = 0; i < 8; i++) {
    int raw;
    if (adc_oneshot_read(adc_, adc_ch_, &raw) != ESP_OK) continue;
    int mv;
    if (cali_ != nullptr) {
      if (adc_cali_raw_to_voltage(cali_, raw, &mv) != ESP_OK) continue;
    } else {
      mv = raw * 3100 / 4095;
    }
    sum += mv;
    n++;
  }
  if (n == 0) return;
  battery_v_ = (float) sum / n / 1000.0f * hw_.battery_divider;
  battery_readings_++;
  battery_check_(battery_v_);
}

}  // namespace ltc_device
