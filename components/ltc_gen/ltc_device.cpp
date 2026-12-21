#include "ltc_device_priv.h"

namespace ltc_device {

static const uint32_t TEMP_PERIOD_MS = 5000;
static const uint32_t BATTERY_PERIOD_MS = 60000;
static const uint32_t LED_PERIOD_MS = 20;
static const uint32_t AUDIO_LOG_MS = 10000;       // audio statistics at DEBUG

LtcDevice *LtcDevice::instance_ = nullptr;

// Working copies of the values that change at run time (synced settings,
// per-node settings, scan results); everything else is read from cfg_.
void LtcDevice::apply_config_() {
  rate_ = cfg_.rate;
  level_ = cfg_.output_level;
  ap_ssid_ = cfg_.ap_ssid;
  channel_ = cfg_.channel != 0 ? cfg_.channel : 1;
  resync_ms_ = cfg_.resync_ms;
  online_timeout_ms_ = cfg_.online_timeout_ms;
  after_change_ms_ = cfg_.after_change_ms;
  power_mode_ = cfg_.power_mode;
}

// ---------------------------------------------------------------------------
// setup
// ---------------------------------------------------------------------------
bool LtcDevice::start(const ltc_params::Config &cfg, const Hardware &hw, ltc_params::Store &store, Host *host) {
  static Host no_host;
  if (started_) return false;
  cfg_ = cfg;
  cfg_.has_line_pin = hw.line_pin >= 0;
  hw_ = hw;
  store_ = &store;
  host_ = host != nullptr ? host : &no_host;
  own_wifi_ = !host_->owns_wifi();
  // role and time source changed at run time (saved per node, applied at boot)
  uint8_t rec;
  bool was_wifi = false;  // saved source "wifi" (retired, #56): ap + always_online
  bool migrated = false;
  if (store_->load(ltc_params::keys::ROLE, &rec) && rec <= 1) cfg_.role = (Role) rec;
  if (store_->load(ltc_params::keys::SOURCE, &rec)) {
    Source src;
    if (ltc_params::migrate_source(rec, &src, &was_wifi)) {
      cfg_.source = src;
      if (rec != (uint8_t) src) {  // retired value: store the new one, once
        uint8_t b = (uint8_t) src;
        migrated = store_->save(ltc_params::keys::SOURCE, b);
        ESP_LOGI(TAG, "Saved time source '%s' is now '%s'%s", rec == ltc_params::SOURCE_RETIRED_WIFI ? "wifi" : "espnow",
                 ltc_params::source_name(src), was_wifi ? " with power mode always_online" : "");
      }
    }
  }
  if (store_->load(ltc_params::keys::AUDIO, &rec) && rec <= 1) cfg_.audio = (ltc_params::Audio) rec;
  // A base has no time source: keep the receiver-only auto paths (AP wins a
  // window, following a base) off, also when the default (#10) or a source
  // saved as a receiver before a role change is auto. The saved value stays.
  if (cfg_.role == Role::BASE) cfg_.source = Source::AP;
  const char *err = ltc_params::validate(cfg_);
  if (err == nullptr && hw_.pin < 0) err = "no LTC output pin";
  if (err != nullptr) {
    ESP_LOGE(TAG, "Invalid configuration: %s", err);
    return false;
  }
  instance_ = this;
  boot_ms_ = now_ms_();
  apply_config_();
  // audio reference track: a base sends, a receiver plays (ltc_audio.h)
  audio_tx_ = cfg_.audio == ltc_params::Audio::ON && cfg_.role == Role::BASE;
  audio_rx_ = cfg_.audio == ltc_params::Audio::ON && cfg_.role == Role::RECEIVER;

  // timebase defaults from YAML, possibly replaced by synced settings
  base_origin_ = -ltc_core::start_frames_to_us(cfg_.start_frames, rate_);
  set_origin_(OriginSource::START, base_origin_);
  tod_.on = cfg_.time_of_day;
  tod_.offset_min = cfg_.utc_offset_min;
  load_settings_();
  pairer_.set_group(group_hash_);  // before the task starts
  // a base on its own clock starts at the group's start_timecode (restored)
  if (cfg_.role == Role::BASE) set_origin_(OriginSource::START, base_origin_);

  // Hybrid: a receiver whose host has Wi-Fi is online (HA, OTA) for a while
  // and syncs on its own radio in low power (AP beacons or base beacons).
  hybrid_ = !own_wifi_ && cfg_.role == Role::RECEIVER;
  if (hybrid_) {
    // AP name: YAML wins; otherwise the one learned while online (kept in flash)
    ssid_configured_ = !ap_ssid_.empty();
    if (!ssid_configured_) {
      ltc_params::SsidRecord sp{};
      if (store_->load(ltc_params::keys::AP_SSID, &sp)) {
        sp.ssid[32] = 0;
        ap_ssid_ = sp.ssid;
      }
    }
    uint8_t pm, ao;
    if (store_->load(ltc_params::keys::POWER_MODE, &pm) && pm <= 2) {
      power_mode_ = (ltc_params::PowerMode) pm;
    } else if (store_->load(ltc_params::keys::ALWAYS_ONLINE, &ao) && ao == 1) {
      power_mode_ = ltc_params::PowerMode::ALWAYS_ONLINE;  // saved by an older version
    }
    if (was_wifi && power_mode_ != ltc_params::PowerMode::ALWAYS_ONLINE) {
      power_mode_ = ltc_params::PowerMode::ALWAYS_ONLINE;
      uint8_t b = (uint8_t) power_mode_;
      store_->save(ltc_params::keys::POWER_MODE, b);
    }
    // without a known AP name we must go online once to learn it,
    // even with online_timeout 0 (otherwise the node could never sync)
    uint32_t first_online = low_power_mode_() ? 0 : online_timeout_ms_;
    bool online = always_online_() || ltc_core::hybrid_starts_online(first_online, source_ready_());
    radio_state_ = ltc_sched::boot_radio_state(false, false, online);
    online_timer_.until_ms = boot_ms_ + first_online;
    online_timer_.since_ms = boot_ms_;
    // straight to low power: the host's Wi-Fi may already have started (switched off in loop())
    wifi_off_pending_ = !online;
  }
  if (migrated) store_->flush();

  if (cfg_.role == Role::BASE) {
    // AP name to look for: configured, else learned while connected
    ssid_configured_ = !ap_ssid_.empty();
    if (!ssid_configured_) {
      ltc_params::SsidRecord sp{};
      if (store_->load(ltc_params::keys::AP_SSID, &sp)) {
        sp.ssid[32] = 0;
        ap_ssid_ = sp.ssid;
      }
    }
    base_lost_ms_ = boot_ms_;
  }
  publish_ssid_();

  q_ = xQueueCreate(64, sizeof(Event));
  if (q_ == nullptr) return false;

  // --- output level (per node, not synced) ---
  if (hw_.line_pin >= 0) {
    uint8_t lv;
    if (store_->load(ltc_params::keys::OUTPUT_LEVEL, &lv) && lv <= 1) level_ = lv;
  } else {
    level_ = 0;
  }

  // --- RMT ---
  rmt_copy_encoder_config_t ecfg = {};
  if (rmt_new_copy_encoder(&ecfg, &enc_) != ESP_OK) return false;
  if (!build_channel_(level_)) return false;

  if (hw_.led_pin >= 0) {
    gpio_reset_pin((gpio_num_t) hw_.led_pin);
    gpio_set_direction((gpio_num_t) hw_.led_pin, GPIO_MODE_OUTPUT);
    gpio_set_level((gpio_num_t) hw_.led_pin, 0);
  }
  battery_init_();

  if (hw_.pps_pin >= 0) {
    gpio_reset_pin((gpio_num_t) hw_.pps_pin);
    gpio_set_direction((gpio_num_t) hw_.pps_pin, GPIO_MODE_OUTPUT);
    gpio_set_level((gpio_num_t) hw_.pps_pin, 0);
  }

  // --- engine ---
  engine_.set_depth(5);
  engine_.set_idle_level(false);
  engine_.clock().set_reference(cfg_.role == Role::BASE);
  if (cfg_.role == Role::RECEIVER) {
    ltc_params::TempModelRecord p;
    if (store_->load(ltc_params::keys::TEMP_MODEL, &p) && p.magic == ltc_params::TEMP_MODEL_MAGIC) {
      engine_.clock().model().set_coeffs(p.c0, p.c1, p.c2, p.lo, p.hi);
      ESP_LOGI(TAG, "Loaded temperature model c0=%.3f c1=%.4f c2=%.5f (learned %.1f..%.1f C)", p.c0, p.c1, p.c2,
               p.lo, p.hi);
    }
  }

  // --- base timebase ---
  session_ = esp_random();
  {
    // base: its own clock; receiver: timecode = AP TSF + start_timecode (an
    // auto receiver following a base takes the base's timebase instead)
    Event e = {};
    e.type = Event::TIMEBASE;
    e.local_us = shared_origin_ + cfg_.output_offset_us;
    e.value = (double) (int) rate_;
    post_(e);
  }

  // --- temperature sensor ---
#if SOC_TEMP_SENSOR_SUPPORTED
  temperature_sensor_config_t tcfg = TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
  if (temperature_sensor_install(&tcfg, &tsens_) == ESP_OK) {
    temperature_sensor_enable(tsens_);
  } else {
    ESP_LOGW(TAG, "Temperature sensor unavailable (is internal_temperature also configured?)");
    tsens_ = nullptr;
  }
#endif

  // --- radio ---
  radio_init_();
  if (cfg_.role == Role::BASE) {
    probe_clock_ = new (std::nothrow) ltc_core::SyncClock;  // ~13 kB, base only (#55)
    radio_state_ = ltc_sched::boot_radio_state(true, own_wifi_, false);
    base_radio_boot_();
    esp_timer_create_args_t targs = {};
    targs.callback = beacon_timer_cb_;
    targs.arg = this;
    targs.name = "ltc_beacon";
    esp_timer_create(&targs, &beacon_timer_);
    esp_timer_start_periodic(beacon_timer_, 100000);
  }

  // --- real-time task (high priority, small) ---
  xTaskCreate(task_entry_, "ltc_gen", 6144, this, configMAX_PRIORITIES - 3, &task_handle_);
  started_ = true;
  audio_start_();  // after the LTC task: its own task, lower priority
  return true;
}


// ---------------------------------------------------------------------------
// real-time task
// ---------------------------------------------------------------------------
void LtcDevice::post_(const Event &e) {
  if (q_ != nullptr) xQueueSend(q_, &e, pdMS_TO_TICKS(10));
}

bool LtcDevice::rmt_done_cb_(rmt_channel_handle_t ch, const rmt_tx_done_event_data_t *ed, void *ctx) {
  LtcDevice *self = static_cast<LtcDevice *>(ctx);
  Event e;
  e.type = Event::FRAME_DONE;
  e.local_us = esp_timer_get_time();
  uint32_t started = ++self->isr_done_;
  if (self->hw_.pps_pin >= 0) gpio_set_level((gpio_num_t) self->hw_.pps_pin, self->pps_flag_[started % RING]);
  BaseType_t woken = pdFALSE;
  xQueueSendFromISR(self->q_, &e, &woken);
  return woken == pdTRUE;
}

// AUTO receiver, real-time task: the window that just ended followed the
// AP (TSF) or a base. Switch the timebase with it: the AP timeline
// uses the group's settings (start / synced origin), a base sends its own.
// A switch is a jump in timecode, once, like any change of reference.
void LtcDevice::follow_(Follow f) {
  if (f == following_) return;
  following_ = f;
  if (f == Follow::AP) {
    portENTER_CRITICAL(&lock_);
    Rate r = shared_rate_;
    int64_t o = shared_origin_;
    portEXIT_CRITICAL(&lock_);
    engine_.set_timebase(r, o + cfg_.output_offset_us);
  } else if (pairer_.have_info()) {
    engine_.set_timebase(pairer_.rate(), pairer_.origin() + cfg_.output_offset_us);
  }
  portENTER_CRITICAL(&lock_);
  following_shared_ = f;
  follow_changed_ = true;
  portEXIT_CRITICAL(&lock_);
}

void LtcDevice::task_entry_(void *arg) { static_cast<LtcDevice *>(arg)->task_(); }

void LtcDevice::task_() {
  Event e;
  for (;;) {
    if (xQueueReceive(q_, &e, pdMS_TO_TICKS(20)) == pdTRUE) {
      switch (e.type) {
        case Event::FRAME_DONE:
          engine_.on_frame_done(e.local_us);
          break;
        case Event::BEACON: {
          int64_t lo, ne;
          if (pairer_.on_beacon(e.beacon, e.local_us, &lo, &ne) && !(cfg_.source == Source::AUTO && win_tsf_)) {
            engine_.clock().add_sample(lo, ne);
            note_window_progress_();
          }
          bool base_tb = cfg_.source == Source::AUTO && following_ == Follow::BASE;
          if (base_tb && pairer_.have_info()) {
            int64_t o = pairer_.origin() + cfg_.output_offset_us;
            if (pairer_.rate() != engine_.rate() || o != engine_.origin()) engine_.set_timebase(pairer_.rate(), o);
          }
          break;
        }
        case Event::TSF_SAMPLE:
          if (cfg_.source == Source::AUTO && !win_tsf_) {
            // the AP wins: drop the base samples of this window
            engine_.clock().begin_window();
            win_tsf_ = true;
          }
          if (probing_) {
            probe_clock_->add_sample(e.local_us, e.aux);
            note_window_progress_();
            break;
          }
          engine_.clock().add_sample(e.local_us, e.aux);
          note_window_progress_();
          break;
        case Event::WINDOW_BEGIN: {
          ltc_core::SyncClock &wc = probing_ ? *probe_clock_ : engine_.clock();
          wc.begin_window();
          win_tsf_ = false;
          bool need = wc.needs_rate_span();
          portENTER_CRITICAL(&lock_);
          win_samples_ = 0;
          win_span_us_ = 0;
          win_needs_span_ = need;
          portEXIT_CRITICAL(&lock_);
          break;
        }
        case Event::WINDOW_END: {
          bool ok = probing_ ? probe_clock_->end_window() : engine_.clock().end_window();
          // a window that stays on the AP timeline (not a probe, not a switch
          // between base and AP): its clock step is an AP restart (#11)
          bool ap_win = ok && !probing_ &&
                        (cfg_.role == Role::BASE || cfg_.source == Source::AP || (win_tsf_ && following_ == Follow::AP));
          int64_t jump = ap_win ? (int64_t) llround(engine_.clock().last_jump_us()) : 0;
          // move the output's origin with the step at once, so the timecode
          // continues; the loop moves the group's origin the same way (unless it
          // already moved: then the engine has that origin, origin_ahead_)
          if (jump != 0 && !origin_ahead_) engine_.set_timebase(engine_.rate(), engine_.origin() + jump);
          if (ok && cfg_.source == Source::AUTO) follow_(win_tsf_ ? Follow::AP : Follow::BASE);
          portENTER_CRITICAL(&lock_);
          window_result_ = ok ? 1 : -1;
          if (ap_win) {
            tsf_win_pending_ = true;
            tsf_jump_us_ = jump;
          }
          portEXIT_CRITICAL(&lock_);
          break;
        }
        case Event::TEMPERATURE:
          engine_.clock().update_temperature(e.local_us, e.value);
          break;
        case Event::JAM:
          // net time now; the loop adds the group's start (base_origin_ is loop-owned)
          if (engine_.clock().valid()) {
            int64_t n = (int64_t) llround(engine_.clock().to_net(esp_timer_get_time()));
            portENTER_CRITICAL(&lock_);
            jam_net_ = n;
            jam_pending_ = true;
            portEXIT_CRITICAL(&lock_);
          }
          break;
        case Event::SET_LEVEL:
          if ((uint8_t) e.value != level_) pending_level_ = (int) e.value;
          break;
        case Event::BASE_PROBE:
          // hosted base: measure the AP in the background, the output
          // stays on the own clock (engine_.clock() is not touched)
          probing_ = e.value != 0 && probe_clock_ != nullptr;
          if (probing_) {
            *probe_clock_ = engine_.clock();      // same settings and temperature model
            probe_clock_->set_reference(false);  // as set_reference(false) below
          }
          break;
        case Event::BASE_FOLLOW:
          // the base leaves its own clock for the AP timeline: stop the
          // output and restart it on the new timebase (a jump, once). Measured
          // in the background: take that clock, the output restarts at once;
          // otherwise measure the AP like a receiver first.
          if (streaming_) {
            streaming_ = false;
            engine_.stop();
          }
          if (probing_) {
            engine_.clock() = *probe_clock_;
            probing_ = false;
          } else {
            engine_.clock().set_reference(false);
          }
          engine_.set_timebase((Rate) (int) e.value, e.local_us);
          portENTER_CRITICAL(&lock_);
          session_ = esp_random();  // receivers re-pair: the timeline changes once
          base_on_ap_shared_ = true;
          nm_valid_ = false;
          portEXIT_CRITICAL(&lock_);
          break;
        case Event::BASE_OWN:
          if (streaming_) {
            streaming_ = false;
            engine_.stop();
          }
          engine_.clock().set_reference(true);
          portENTER_CRITICAL(&lock_);
          session_ = esp_random();
          base_on_ap_shared_ = false;
          portEXIT_CRITICAL(&lock_);
          break;
        case Event::TIMEBASE:
          // AUTO following a base: its beacons carry the timebase, not the settings
          if (cfg_.source == Source::AUTO && following_ == Follow::BASE) break;
          engine_.set_timebase((Rate) (int) e.value, e.local_us);
          break;
      }
    }

    // stream management
    // output level switch: let the queued frames drain, rebuild the channel on
    // the other pin, restart the stream (short gap in the LTC, set-up only)
    if (pending_level_ >= 0 && (!streaming_ || engine_.in_flight() == 0)) {
      build_channel_((uint8_t) pending_level_);
      pending_level_ = -1;
      if (streaming_) {
        streaming_ = false;
        engine_.stop();
      }
    }
    if (streaming_ && engine_.restart_pending() && engine_.in_flight() == 0) {
      streaming_ = false;
      engine_.stop();
    }
    if (!streaming_ && engine_.clock().valid()) start_stream_();
    if (streaming_ && !engine_.restart_pending() && pending_level_ < 0) {
      while (engine_.in_flight() < engine_.depth()) queue_frame_();
    }

    // share statistics with the main loop
    const ltc_core::Stats &st = engine_.stats();
    int64_t now = esp_timer_get_time();
    uint32_t resync = resync_ms_;  // atomic: written by loop (finding 28)
    int64_t max_age = resync > 0 ? 3LL * resync * 1000LL + 60000000LL : INT64_MAX;
    double c0, c1, c2, lo, hi;
    engine_.clock().model().get_coeffs(&c0, &c1, &c2);
    engine_.clock().model().get_range(&lo, &hi);
    int npts = engine_.clock().model().points();
    double spread = engine_.clock().model().temp_spread();
    portENTER_CRITICAL(&lock_);
    stats_ = st;
    synced_ = engine_.clock().synced(now, max_age);
    last_anchor_local_ = engine_.clock().last_anchor_local();
    model_c_[0] = c0;
    model_c_[1] = c1;
    model_c_[2] = c2;
    model_learned_ = engine_.clock().model().learned_temperature_terms();
    model_range_[0] = lo;
    model_range_[1] = hi;
    model_points_ = npts;
    model_spread_ = spread;
    nm_local_ = now;
    nm_net_ = engine_.clock().to_net(now);
    nm_rate_ = engine_.clock().rate();
    nm_valid_ = engine_.clock().valid();
    portEXIT_CRITICAL(&lock_);
  }
}

static void release_pin(int gpio) {
  if (gpio < 0) return;
  gpio_reset_pin((gpio_num_t) gpio);
  gpio_set_direction((gpio_num_t) gpio, GPIO_MODE_INPUT);  // high impedance
  gpio_set_pull_mode((gpio_num_t) gpio, GPIO_FLOATING);
}

// level 0 = mic tap (pin), 1 = line tap (line_pin). The unused tap is left
// floating, so its resistor carries no current and does not load the output.
bool LtcDevice::build_channel_(uint8_t level) {
  if (chan_ != nullptr) {
    rmt_disable(chan_);
    rmt_del_channel(chan_);
    chan_ = nullptr;
  }
  int active = (level == 1 && hw_.line_pin >= 0) ? hw_.line_pin : hw_.pin;
  int idle = (hw_.line_pin < 0) ? -1 : (active == hw_.pin ? hw_.line_pin : hw_.pin);
  release_pin(idle);
  rmt_tx_channel_config_t cfg = {};
  cfg.gpio_num = (gpio_num_t) active;
  cfg.clk_src = RMT_CLK_SRC_DEFAULT;
  cfg.resolution_hz = 10000000;
  cfg.mem_block_symbols = SOC_RMT_MEM_WORDS_PER_CHANNEL;
  cfg.trans_queue_depth = RING;
  cfg.flags.invert_out = cfg_.invert;
  if (rmt_new_tx_channel(&cfg, &chan_) != ESP_OK) {
    ESP_LOGE(TAG, "rmt_new_tx_channel failed");
    chan_ = nullptr;
    return false;
  }
  rmt_tx_event_callbacks_t cbs = {};
  cbs.on_trans_done = rmt_done_cb_;
  rmt_tx_register_event_callbacks(chan_, &cbs, this);
  rmt_enable(chan_);
  level_ = level;
  return true;
}

bool LtcDevice::set_output_level(const std::string &level) {
  int parsed = ltc_params::parse_level(level);
  if (parsed < 0) return false;
  uint8_t lv = (uint8_t) parsed;
  if (lv == 1 && hw_.line_pin < 0) return false;
  if (hw_.line_pin >= 0 && store_->save(ltc_params::keys::OUTPUT_LEVEL, lv)) store_->flush();  // rare: write now
  Event e = {};
  e.type = Event::SET_LEVEL;
  e.value = lv;
  post_(e);
  return true;
}

void LtcDevice::start_stream_() {
  int64_t start_local;
  if (!engine_.plan_start(esp_timer_get_time(), 5000, &start_local)) return;
  isr_done_ = 0;
  queued_tx_ = 0;
  int64_t wait = start_local - esp_timer_get_time();
  if (wait > 3000) vTaskDelay(pdMS_TO_TICKS((wait - 2000) / 1000));
  while (esp_timer_get_time() < start_local) {
  }
  for (int i = 0; i < engine_.depth(); i++) queue_frame_();
  streaming_ = true;
}

void LtcDevice::queue_frame_() {
  if (chan_ == nullptr) return;
  ltc_core::QueuedFrame qf;
  engine_.next_frame(&qf);
  uint32_t q = queued_tx_++;
  rmt_symbol_word_t *b = buf_[q % RING];
  int nw = qf.nseg / 2;
  for (int i = 0; i < nw; i++) {
    b[i].duration0 = qf.seg[2 * i].ticks;
    b[i].level0 = qf.seg[2 * i].level;
    b[i].duration1 = qf.seg[2 * i + 1].ticks;
    b[i].level1 = qf.seg[2 * i + 1].level;
  }
  pps_flag_[q % RING] = qf.second_mark ? 1 : 0;
  rmt_transmit_config_t tc = {};
  tc.loop_count = 0;
  tc.flags.eot_level = 0;
  esp_err_t err = rmt_transmit(chan_, enc_, b, nw * sizeof(rmt_symbol_word_t), &tc);
  if (err != ESP_OK) ESP_LOGW(TAG, "rmt_transmit: %s", esp_err_to_name(err));
}

// ---------------------------------------------------------------------------
// main loop: radio schedule, temperature, base timebase, publishing
// ---------------------------------------------------------------------------
void LtcDevice::loop() {
  if (!started_) return;
  uint32_t now = now_ms_();
  if (follow_changed_) {  // atomic: set by the task (finding 28)
    portENTER_CRITICAL(&lock_);
    Follow f = following_shared_;
    follow_changed_ = false;
    portEXIT_CRITICAL(&lock_);
    ESP_LOGI(TAG, "Time source: following the %s", f == Follow::BASE ? "base (ESP-NOW)" : "AP");
  }
  power_boot_step_(now);
  if ((cfg_.role == Role::RECEIVER || base_on_ap_ || base_probing_) && !wifi_off_pending_) node_schedule_();
  if (cfg_.role == Role::BASE) base_manager_();
  tod_check_();
  if (hybrid_) power_manager_();
  if (settings_enabled_()) settings_loop_();
  if (cfg_.role == Role::BASE) base_timebase_();
  if (now - last_led_ms_ >= LED_PERIOD_MS) {
    last_led_ms_ = now;
    update_led_();
  }
  uint32_t bat_period = low_count_ > 0 ? 5000 : BATTERY_PERIOD_MS;  // confirm a low reading quickly
  if (adc_ != nullptr && (battery_readings_ == 0 || now - last_battery_ms_ >= bat_period)) {
    last_battery_ms_ = now;
    read_battery_();
  }
  if (now - last_temp_ms_ >= TEMP_PERIOD_MS) {
    last_temp_ms_ = now;
    read_temperature_();
  }
  if (audio_ != nullptr && cfg_.log_stats_ms == 0 && now - last_audio_log_ms_ >= AUDIO_LOG_MS) {
    last_audio_log_ms_ = now;
    audio_->log(false);  // DEBUG every 10 s (with log_stats: INFO next to the stats line)
  }
  if (cfg_.log_stats_ms > 0 && now - last_stats_ms_ >= cfg_.log_stats_ms) {
    last_stats_ms_ = now;
    portENTER_CRITICAL(&lock_);
    ltc_core::Stats st = stats_;
    bool synced = synced_;
    int64_t anchor = last_anchor_local_;
    portEXIT_CRITICAL(&lock_);
    log_stats_(st, synced, anchor);
  }
  if (cfg_.role == Role::RECEIVER && now - last_save_ms_ >= 1800000) {
    last_save_ms_ = now;
    save_model_();
  }
}

}  // namespace ltc_device
