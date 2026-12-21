#include "ltc_log.h"  // first: ESPHome's log macros when built inside ESPHome
#include "ltc_device.h"

#include <cinttypes>
#include <cstring>
#include <new>
#include <sys/time.h>
#include <time.h>

#include <driver/gpio.h>
#include <esp_sleep.h>
#include <esp_adc/adc_cali_scheme.h>
#include <esp_event.h>
#include <esp_mac.h>
#include <esp_netif.h>
#include <esp_wifi.h>

#if SOC_USB_SERIAL_JTAG_SUPPORTED
#include <driver/usb_serial_jtag.h>
#endif

namespace ltc_device {

static const char *const TAG = "ltc_gen";
static const uint8_t BROADCAST[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
static const uint32_t TEMP_PERIOD_MS = 5000;
static const uint32_t BATTERY_PERIOD_MS = 60000;
static const uint32_t LED_PERIOD_MS = 20;
static const uint32_t LED_BLINK_MS = 2000;   // blink mode: one flash every 2 s while locked
static const uint32_t LED_FLASH_MS = 60;
static const uint32_t TOD_CHECK_MS = 60000;
static const uint32_t OFFLINE_GRACE_MS = 120000;
static const uint32_t BASE_NO_WIFI_MS = 30000;    // base: run the radio itself after this long without Wi-Fi
static const uint32_t BASE_PROBE_MS = 60000;      // base on its own radio: look for the hotspot this often
static const uint32_t PROBE_LISTEN_MS = 500;      // audio base: listen this long on its channel (~5 beacons)
static const uint32_t AUDIO_RESYNC_MS = 10000;    // receiver with audio: radio stays on, a window every 10 s
static const uint32_t AUDIO_LOG_MS = 10000;       // audio statistics at DEBUG

LtcDevice *LtcDevice::instance_ = nullptr;

using ltc_core::Rate;

// Working copies of the values that change at run time (synced settings,
// per-node settings, scan results); everything else is read from cfg_.
void LtcDevice::apply_config_() {
  rate_ = cfg_.rate;
  level_ = cfg_.output_level;
  hotspot_ssid_ = cfg_.hotspot_ssid;
  channel_ = cfg_.channel != 0 ? cfg_.channel : 1;
  resync_ms_ = cfg_.resync_ms;
  online_timeout_ms_ = cfg_.online_timeout_ms;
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
  if (store_->load(ltc_params::keys::ROLE, &rec) && rec <= 1) cfg_.role = (Role) rec;
  if (store_->load(ltc_params::keys::SOURCE, &rec) && rec <= 3) cfg_.source = (Source) rec;
  if (store_->load(ltc_params::keys::AUDIO, &rec) && rec <= 1) cfg_.audio = (ltc_params::Audio) rec;
  if (cfg_.role == Role::NODE && cfg_.source == Source::WIFI && own_wifi_) {
    ESP_LOGE(TAG, "source wifi needs a Wi-Fi connection (not available here): using the hotspot source");
    cfg_.source = Source::HOTSPOT;
  }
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
  audio_tx_ = cfg_.audio == ltc_params::Audio::ON && cfg_.role == Role::MASTER;
  audio_rx_ = cfg_.audio == ltc_params::Audio::ON && cfg_.role == Role::NODE;

  // timebase defaults from YAML, possibly replaced by synced settings
  shared_rate_ = rate_;
  base_origin_ = -(int64_t) llround((double) cfg_.start_frames * ltc_core::frame_period_us(rate_));
  shared_origin_ = base_origin_;
  if (settings_member_()) load_settings_();

  // Hybrid: a receiver whose host has Wi-Fi is online (HA, OTA) for a while
  // and syncs on its own radio in low power (hotspot beacons or base beacons).
  hybrid_ = !own_wifi_ && cfg_.role == Role::NODE && cfg_.source != Source::WIFI;
  if (hybrid_) {
    // hotspot name: YAML wins; otherwise the one learned while online (kept in flash)
    ssid_configured_ = !hotspot_ssid_.empty();
    if (!ssid_configured_ && hears_hotspot_()) {
      ltc_params::SsidRecord sp{};
      if (store_->load(ltc_params::keys::HOTSPOT_SSID, &sp)) {
        sp.ssid[32] = 0;
        hotspot_ssid_ = sp.ssid;
      }
    }
    uint8_t pm, ao;
    if (store_->load(ltc_params::keys::POWER_MODE, &pm) && pm <= 2) {
      power_mode_ = (ltc_params::PowerMode) pm;
    } else if (store_->load(ltc_params::keys::ALWAYS_ONLINE, &ao) && ao == 1) {
      power_mode_ = ltc_params::PowerMode::ALWAYS_ONLINE;  // saved by an older version
    }
    // without a known hotspot name we must go online once to learn it,
    // even with online_timeout 0 (otherwise the node could never sync)
    uint32_t first_online = low_power_mode_() ? 0 : online_timeout_ms_;
    online_ = always_online_() || ltc_core::hybrid_starts_online(first_online, source_ready_());
    online_until_ms_ = boot_ms_ + first_online;
    online_since_ms_ = boot_ms_;
    // straight to low power: the host's Wi-Fi may already have started (switched off in loop())
    wifi_off_pending_ = !online_;
  }

  if (cfg_.role == Role::MASTER) {
    // hotspot name to look for: configured, else learned while connected
    ssid_configured_ = !hotspot_ssid_.empty();
    if (!ssid_configured_) {
      ltc_params::SsidRecord sp{};
      if (store_->load(ltc_params::keys::HOTSPOT_SSID, &sp)) {
        sp.ssid[32] = 0;
        hotspot_ssid_ = sp.ssid;
      }
    }
    base_lost_ms_ = boot_ms_;
  }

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
  engine_.clock().set_reference(cfg_.role == Role::MASTER);
  if (cfg_.role == Role::NODE && cfg_.persist_model) {
    ltc_params::TempModelRecord p;
    if (store_->load(ltc_params::keys::TEMP_MODEL, &p) && p.magic == ltc_params::TEMP_MODEL_MAGIC) {
      engine_.clock().model().set_coeffs(p.c0, p.c1, p.c2, p.lo, p.hi);
      ESP_LOGI(TAG, "Loaded temperature model c0=%.3f c1=%.4f c2=%.5f (learned %.1f..%.1f C)", p.c0, p.c1, p.c2,
               p.lo, p.hi);
    }
  }

  // --- master timebase ---
  session_ = esp_random();
  if (cfg_.role == Role::MASTER || cfg_.source != Source::ESPNOW) {
    // master: its own clock; hotspot / wifi node: timecode = AP TSF + start_timecode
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
  if (!(cfg_.role == Role::NODE && cfg_.source == Source::WIFI)) radio_init_();
  if (cfg_.role == Role::MASTER) {
    radio_on_();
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
// radio
// ---------------------------------------------------------------------------
void LtcDevice::radio_init_() {
  if (own_wifi_) {
    esp_netif_init();
    esp_err_t err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) ESP_LOGW(TAG, "event loop: %s", esp_err_to_name(err));
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    cfg.nvs_enable = 0;
    if (esp_wifi_init(&cfg) != ESP_OK) {
      ESP_LOGE(TAG, "esp_wifi_init failed");
      return;
    }
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    esp_wifi_set_mode(WIFI_MODE_STA);
  }
  radio_ready_ = true;
}

// Timing always comes from the AP's beacon timestamps (promiscuous capture),
// in every mode, so nodes that are online and nodes in low-power mode share
// exactly the same reference (no beacon-airtime bias between them).
void LtcDevice::start_beacon_capture_() {
  wifi_promiscuous_filter_t f = {};
  f.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT;
  esp_wifi_set_promiscuous_filter(&f);
  esp_wifi_set_promiscuous_rx_cb(promisc_cb_);
  esp_wifi_set_promiscuous(true);
}

void LtcDevice::radio_on_() {
  if (radio_on_flag_) return;
  if (cfg_.role == Role::NODE && wifi_phase_() && cfg_.source == Source::ESPNOW) {
    // Online, associated: the base relays on the AP's channel; listen there
    // without leaving the network.
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) != ESP_OK) return;  // not connected: window will fail
    channel_ = ap.primary;
    esp_wifi_get_ps(&saved_ps_);
    esp_wifi_set_ps(WIFI_PS_NONE);
    espnow_online_start_();  // ESP-NOW receive (shared with settings sync)
    radio_on_flag_ = true;
    return;
  }
  if (cfg_.role == Role::NODE && wifi_phase_()) {
    // Associated through ESPHome's wifi component: sniff our own AP's beacons
    // on the current channel. No channel change, connection stays up.
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) != ESP_OK) return;  // not connected: window will fail
    memcpy(hs_bssid_, ap.bssid, 6);
    hs_bssid_known_ = true;
    channel_ = ap.primary;
    hs_channel_known_ = true;
    learned_ssid_ = std::string((const char *) ap.ssid);
    esp_wifi_get_ps(&saved_ps_);
    esp_wifi_set_ps(WIFI_PS_NONE);  // receive every beacon during the window
    start_beacon_capture_();
    if (audio_rx_) espnow_online_start_();  // audio packets on the AP's channel
    radio_on_flag_ = true;
    return;
  }
  if (!radio_ready_) return;
  bool start_radio = own_wifi_ || hybrid_;
  if (start_radio) {
    if (hybrid_) esp_wifi_set_mode(WIFI_MODE_STA);  // ESPHome's wifi is disabled now
    esp_wifi_start();
    esp_wifi_set_ps(WIFI_PS_NONE);
  }
  if (cfg_.role == Role::NODE && hears_hotspot_()) {
    bool auto_src = cfg_.source == Source::AUTO;
    if (cfg_.channel != 0) {
      channel_ = cfg_.channel;
      hs_channel_known_ = true;
    } else if (!hs_channel_known_ && !hotspot_ssid_.empty()) {
      // AUTO following a base: a 2 s scan only every 6th window
      bool scan = !auto_src || following_shared_ != Follow::BASE || scan_skip_ == 0;
      if (auto_src) scan_skip_ = (uint8_t) ((scan_skip_ + 1) % 6);
      if (scan) hs_channel_known_ = hotspot_find_channel_();
    }
    // AUTO without the hotspot: stay on the last hotspot channel (or channel:,
    // or 1), where the base relays / broadcasts too
    // Phones may randomise the BSSID per hotspot session: match by SSID again,
    // unless we just learned it while online.
    if (!keep_bssid_) hs_bssid_known_ = false;
    start_beacon_capture_();
    esp_wifi_set_channel(channel_, WIFI_SECOND_CHAN_NONE);
    if (auto_src || audio_rx_) {  // base beacons (auto) / audio packets on the same channel
      if (esp_now_init() == ESP_OK) esp_now_register_recv_cb(recv_cb_);
      else ESP_LOGE(TAG, "esp_now_init failed");
    }
    radio_on_flag_ = true;
    return;
  }
  // a configured channel wins over the one learned while online (base on its own channel)
  if (cfg_.role == Role::NODE && cfg_.channel != 0) channel_ = cfg_.channel;
  if (own_wifi_ || hybrid_) esp_wifi_set_channel(channel_, WIFI_SECOND_CHAN_NONE);
  if (esp_now_init() != ESP_OK) {
    ESP_LOGE(TAG, "esp_now_init failed");
    return;
  }
  if (cfg_.role == Role::MASTER) {
    esp_now_register_send_cb(send_cb_);
    esp_now_register_recv_cb(recv_cb_);  // settings from online receivers
    espnow_up_ = true;
    esp_now_peer_info_t peer = {};
    memcpy(peer.peer_addr, BROADCAST, 6);
    peer.channel = 0;  // current channel
    wifi_mode_t mode = WIFI_MODE_STA;
    esp_wifi_get_mode(&mode);
    peer.ifidx = (mode == WIFI_MODE_AP) ? WIFI_IF_AP : WIFI_IF_STA;
    peer.encrypt = false;
    esp_now_add_peer(&peer);
    audio_rate_();
  } else {
    esp_now_register_recv_cb(recv_cb_);
  }
  radio_on_flag_ = true;
}

void LtcDevice::radio_off_() {
  if (!radio_on_flag_) return;
  radio_on_flag_ = false;
  if (cfg_.role == Role::NODE && wifi_phase_()) {
    esp_wifi_set_promiscuous(false);
    esp_wifi_set_ps(saved_ps_);
    return;
  }
  if (cfg_.role == Role::NODE && hears_hotspot_()) {
    esp_wifi_set_promiscuous(false);
    if (cfg_.source == Source::AUTO || audio_rx_) esp_now_deinit();
    if (own_wifi_ || hybrid_) esp_wifi_stop();
    return;
  }
  esp_now_deinit();
  if (own_wifi_ || hybrid_) esp_wifi_stop();
}

bool LtcDevice::hotspot_find_channel_() {
  wifi_scan_config_t sc = {};
  sc.ssid = (uint8_t *) hotspot_ssid_.c_str();
  sc.show_hidden = false;
  // Passive: the node never transmits (no RF bursts next to the audio path).
  sc.scan_type = WIFI_SCAN_TYPE_PASSIVE;
  sc.scan_time.passive = 150;  // > one beacon interval (102.4 ms) per channel
  if (esp_wifi_scan_start(&sc, true) != ESP_OK) return false;
  uint16_t n = 1;
  wifi_ap_record_t rec;
  bool found = esp_wifi_scan_get_ap_records(&n, &rec) == ESP_OK && n > 0;
  esp_wifi_clear_ap_list();
  if (!found) {
    ESP_LOGW(TAG, "Hotspot '%s' not found (2.4 GHz? hotspot screen open?)", hotspot_ssid_.c_str());
    return false;
  }
  channel_ = rec.primary;
  ESP_LOGI(TAG, "Hotspot '%s' on channel %u, RSSI %d", hotspot_ssid_.c_str(), channel_, rec.rssi);
  return true;
}

// Beacon frames of the phone hotspot: the 8-byte timestamp right after the
// 24-byte MAC header is the AP's TSF, inserted by the radio hardware.
void LtcDevice::promisc_cb_(void *buf, wifi_promiscuous_pkt_type_t type) {
  int64_t now = esp_timer_get_time();
  LtcDevice *self = instance_;
  if (self == nullptr || type != WIFI_PKT_MGMT) return;
  const wifi_promiscuous_pkt_t *pkt = (const wifi_promiscuous_pkt_t *) buf;
  int len = pkt->rx_ctrl.sig_len;
  const uint8_t *p = pkt->payload;
  if (p[0] == 0xD0) {  // action frame: maybe ESP-NOW settings from an online node
    const uint8_t *body;
    int n = ltc_core::espnow_payload(p, len, &body);
    if (n == (int) sizeof(ltc_core::SettingsPacket)) self->receive_settings_(body);
    return;
  }
  if (len < 40 || p[0] != 0x80) return;  // beacon
  const uint8_t *bssid = p + 16;
  if (self->hs_bssid_known_) {
    if (memcmp(bssid, self->hs_bssid_, 6) != 0) return;
  } else {
    if (self->hotspot_ssid_.empty()) return;  // no name: never follow an unknown (or hidden) AP
    // first IE must be the SSID
    const uint8_t *ie = p + 36;
    size_t sl = self->hotspot_ssid_.size();
    if (ie[0] != 0 || ie[1] != sl || 38 + (int) sl > len || memcmp(ie + 2, self->hotspot_ssid_.data(), sl) != 0) return;
    memcpy(self->hs_bssid_, bssid, 6);
    self->hs_bssid_known_ = true;
  }
  if (self->probe_listen_) return;  // base probe: only "is the hotspot here", no samples
  uint64_t tsf = 0;
  for (int i = 7; i >= 0; i--) tsf = (tsf << 8) | p[24 + i];
  Event e = {};
  e.type = Event::TSF_SAMPLE;
  e.local_us = now;
  e.aux = (int64_t) tsf;
  xQueueSend(self->q_, &e, 0);
}

void LtcDevice::recv_cb_(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  int64_t now = esp_timer_get_time();  // first thing: this is the receive timestamp
  LtcDevice *self = instance_;
  if (self == nullptr) return;
  if (len >= (int) sizeof(audio_core::PacketHeader)) {  // audio packets: told apart by their magic
    uint32_t magic;
    memcpy(&magic, data, 4);
    if (magic == audio_core::AUDIO_MAGIC) {
      if (self->audio_rx_ && self->audio_ != nullptr) self->audio_->on_packet(data, len, now);
      return;
    }
  }
  if (len == (int) sizeof(ltc_core::SettingsPacket)) {
    self->receive_settings_(data);
    return;
  }
  if (len != (int) sizeof(ltc_core::Beacon)) return;
  if (self->cfg_.role == Role::MASTER) return;  // a base does not follow another base
  Event e = {};
  e.type = Event::BEACON;
  e.local_us = now;
  memcpy(&e.beacon, data, sizeof(e.beacon));
  xQueueSend(self->q_, &e, 0);
}

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 0)
void LtcDevice::send_cb_(const esp_now_send_info_t *info, esp_now_send_status_t status) {
#else
void LtcDevice::send_cb_(const uint8_t *mac, esp_now_send_status_t status) {
#endif
  int64_t now = esp_timer_get_time();
  LtcDevice *self = instance_;
  if (self == nullptr) return;
  portENTER_CRITICAL(&self->lock_);
  // with audio, other frames are sent too: only a beacon's callback is its send time
  if (!self->audio_tx_ || self->tx_kind_ == TX_BEACON) {
    self->tx_stamp_ = now;
    self->tx_stamp_seq_ = self->last_sent_seq_;
  }
  self->tx_busy_ = false;
  portEXIT_CRITICAL(&self->lock_);
}

void LtcDevice::beacon_timer_cb_(void *arg) { static_cast<LtcDevice *>(arg)->send_beacon_(); }

void LtcDevice::send_beacon_() {
  if (!radio_on_flag_) return;
  // audio on: wait (briefly) for the audio frame in flight; else skip this beacon
  if (audio_tx_ && !tx_acquire_(TX_BEACON, 3)) return;
  ltc_core::Beacon b = {};
  b.magic = ltc_core::BEACON_MAGIC;
  b.version = ltc_core::BEACON_VERSION;
  b.session = session_;
  portENTER_CRITICAL(&lock_);
  b.rate = (uint8_t) shared_rate_;
  b.origin_net = shared_origin_;
  b.seq = seq_++;
  int64_t prev = (b.seq > 0 && tx_stamp_seq_ == b.seq - 1) ? tx_stamp_ : 0;
  bool tsf = base_tsf_shared_;
  bool valid = nm_valid_;
  if (tsf && prev != 0) prev = (int64_t) llround(nm_net_ + nm_rate_ * (double) (prev - nm_local_));
  b.prev_tx_net = prev;
  last_sent_seq_ = b.seq;
  portEXIT_CRITICAL(&lock_);
  bool ok = !(tsf && !valid) && espnow_up_;  // hotspot timeline not measured yet: stay silent
  if (ok) ok = esp_now_send(BROADCAST, (const uint8_t *) &b, sizeof(b)) == ESP_OK;
  if (!ok && audio_tx_) tx_release_();
}

// ---------------------------------------------------------------------------
// audio reference track (ltc_audio.h): start, the Link the engine uses
// ---------------------------------------------------------------------------
void LtcDevice::audio_start_() {
  if (!audio_tx_ && !audio_rx_) return;
  audio_ = new (std::nothrow) ltc_audio::AudioEngine;
  bool ok = audio_ != nullptr &&
            (audio_tx_ ? audio_->start_sender(this) : audio_->start_receiver(this, hw_.audio_pin, hw_.audio_click_pin));
  if (!ok) {
    ESP_LOGE(TAG, "Audio could not start; LTC continues without it");
    audio_ = nullptr;  // (not freed: a half-started engine may hold driver handles)
    audio_tx_ = audio_rx_ = false;
    return;
  }
  if (audio_rx_) ESP_LOGI(TAG, "Audio: the radio stays on, sync window every %u s", (unsigned) (AUDIO_RESYNC_MS / 1000));
}

bool LtcDevice::net_time(int64_t local_us, double *net_us, double *rate) {
  portENTER_CRITICAL(&lock_);
  bool valid = nm_valid_;
  double n = nm_net_ + nm_rate_ * (double) (local_us - nm_local_);
  double r = nm_rate_;
  portEXIT_CRITICAL(&lock_);
  if (!valid) return false;
  *net_us = n;
  *rate = r;
  return true;
}

uint32_t LtcDevice::timeline_id() {
  portENTER_CRITICAL(&lock_);
  uint32_t s = session_;
  portEXIT_CRITICAL(&lock_);
  return s;
}

bool LtcDevice::send(const uint8_t *data, size_t len) { return espnow_send_(TX_AUDIO, data, len, 20); }

void LtcDevice::audio_rate_() {
  if (!audio_tx_) return;
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 4, 0)
  // 11 Mbps DSSS: ~13 % airtime for the audio stream instead of 70-80 % at 1M (A3)
  esp_now_rate_config_t rc = {};
  rc.phymode = WIFI_PHY_MODE_11B;
  rc.rate = WIFI_PHY_RATE_11M_L;
  esp_err_t err = esp_now_set_peer_rate_config(BROADCAST, &rc);
  if (err != ESP_OK) ESP_LOGW(TAG, "ESP-NOW 11M rate: %s", esp_err_to_name(err));
#else
  ESP_LOGW(TAG, "ESP-IDF < 5.4: ESP-NOW stays at 1M (audio needs ~75 %% airtime)");
#endif
}

bool LtcDevice::tx_acquire_(TxKind kind, int wait_ms) {
  for (int i = 0;; i++) {
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&lock_);
    // a lost send callback must not block the radio forever
    bool ok = !tx_busy_ || now - tx_busy_since_ > 50000;
    if (ok) {
      tx_busy_ = true;
      tx_busy_since_ = now;
      tx_kind_ = kind;
    }
    portEXIT_CRITICAL(&lock_);
    if (ok) return true;
    if (i >= wait_ms) return false;
    vTaskDelay(1);
  }
}

void LtcDevice::tx_release_() {
  portENTER_CRITICAL(&lock_);
  tx_busy_ = false;
  portEXIT_CRITICAL(&lock_);
}

bool LtcDevice::espnow_send_(TxKind kind, const uint8_t *data, size_t len, int wait_ms) {
  if (!tx_acquire_(kind, wait_ms)) return false;
  if (!espnow_up_ || esp_now_send(BROADCAST, data, len) != ESP_OK) {
    tx_release_();
    return false;
  }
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
// hotspot (TSF) or a base. Switch the timebase with it: the hotspot timeline
// uses the group's settings (start / synced origin), a base sends its own.
// A switch is a jump in timecode, once, like any change of reference.
void LtcDevice::follow_(Follow f) {
  if (f == following_) return;
  following_ = f;
  if (f == Follow::HOTSPOT) {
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
          bool base_tb = cfg_.source == Source::ESPNOW || (cfg_.source == Source::AUTO && following_ == Follow::BASE);
          if (base_tb && pairer_.have_info()) {
            int64_t o = pairer_.origin() + cfg_.output_offset_us;
            if (pairer_.rate() != engine_.rate() || o != engine_.origin()) engine_.set_timebase(pairer_.rate(), o);
          }
          break;
        }
        case Event::TSF_SAMPLE:
          if (cfg_.source == Source::AUTO && !win_tsf_) {
            // the hotspot wins: drop the base samples of this window
            engine_.clock().begin_window();
            win_tsf_ = true;
          }
          engine_.clock().add_sample(e.local_us, e.aux);
          note_window_progress_();
          break;
        case Event::WINDOW_BEGIN: {
          engine_.clock().begin_window();
          win_tsf_ = false;
          bool need = engine_.clock().needs_rate_span();
          portENTER_CRITICAL(&lock_);
          win_samples_ = 0;
          win_span_us_ = 0;
          win_needs_span_ = need;
          portEXIT_CRITICAL(&lock_);
          break;
        }
        case Event::WINDOW_END: {
          bool ok = engine_.clock().end_window();
          if (ok && cfg_.source == Source::AUTO) follow_(win_tsf_ ? Follow::HOTSPOT : Follow::BASE);
          portENTER_CRITICAL(&lock_);
          window_result_ = ok ? 1 : -1;
          portEXIT_CRITICAL(&lock_);
          break;
        }
        case Event::TEMPERATURE:
          engine_.clock().update_temperature(e.local_us, e.value);
          break;
        case Event::JAM:
          if (engine_.clock().valid()) {
            int64_t o = (int64_t) llround(engine_.clock().to_net(esp_timer_get_time())) + base_origin_;
            portENTER_CRITICAL(&lock_);
            jam_origin_ = o;
            jam_pending_ = true;
            portEXIT_CRITICAL(&lock_);
          }
          break;
        case Event::SET_LEVEL:
          if ((uint8_t) e.value != level_) pending_level_ = (int) e.value;
          break;
        case Event::BASE_FOLLOW:
          // the base leaves its own clock for the hotspot timeline: stop the
          // output, measure the hotspot like a receiver, restart (a jump, once)
          if (streaming_) {
            streaming_ = false;
            engine_.stop();
          }
          engine_.clock().set_reference(false);
          portENTER_CRITICAL(&lock_);
          session_ = esp_random();  // receivers re-pair: the timeline changes once
          base_tsf_shared_ = true;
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
          base_tsf_shared_ = false;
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
    bool have_timebase = cfg_.role == Role::MASTER || cfg_.source != Source::ESPNOW || pairer_.have_info();
    if (!streaming_ && have_timebase && engine_.clock().valid()) start_stream_();
    if (streaming_ && !engine_.restart_pending() && pending_level_ < 0) {
      while (engine_.in_flight() < engine_.depth()) queue_frame_();
    }

    // share statistics with the main loop
    const ltc_core::Stats &st = engine_.stats();
    int64_t now = esp_timer_get_time();
    int64_t max_age = resync_ms_ > 0 ? 3LL * resync_ms_ * 1000LL + 60000000LL : INT64_MAX;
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
// main loop: radio schedule, temperature, master timebase, publishing
// ---------------------------------------------------------------------------
void LtcDevice::loop() {
  if (!started_) return;
  uint32_t now = now_ms_();
  if (follow_changed_) {
    portENTER_CRITICAL(&lock_);
    Follow f = following_shared_;
    follow_changed_ = false;
    portEXIT_CRITICAL(&lock_);
    ESP_LOGI(TAG, "Time source: following the %s", f == Follow::BASE ? "base (ESP-NOW)" : "hotspot");
  }
  if (wifi_off_pending_ && now - boot_ms_ >= 100) {
    wifi_off_pending_ = false;
    if (!online_) host_->wifi_disable();
  }
  if (cfg_.role == Role::NODE || base_tsf_) node_schedule_();
  if (cfg_.role == Role::MASTER) base_manager_();
  tod_check_();
  if (hybrid_) power_manager_();
  if (settings_enabled_()) settings_loop_();
  if (cfg_.role == Role::MASTER) master_timebase_();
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
  if (cfg_.role == Role::NODE && cfg_.persist_model && now - last_save_ms_ >= 1800000) {
    last_save_ms_ = now;
    save_model_();
  }
}

void LtcDevice::node_schedule_() {
  uint32_t t = now_ms_() - boot_ms_;
  switch (win_state_) {
    case WinState::IDLE:
      if (sync_now_ || (next_win_ms_ != UINT32_MAX && t >= next_win_ms_)) {
        sync_now_ = false;
        win_radio_on_();
        Event e = {};
        e.type = Event::WINDOW_BEGIN;
        post_(e);
        win_end_ms_ = t + (ever_synced_ ? cfg_.window_ms : cfg_.initial_window_ms);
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
      bool early = ltc_core::window_can_end_early(n, span, t - win_start_ms_, need);
      if (t >= win_end_ms_ || early) {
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
      if (r == 0) break;
      ESP_LOGD(TAG, "Sync window closed after %u ms: %d samples, %s", (unsigned) (t - win_start_ms_), wn,
               r > 0 ? "ok" : "failed");
      if (r > 0) {
        if (!audio_rx_) win_radio_off_();  // audio: the radio stays on for the stream
        if (!ever_synced_) {
          ever_synced_ = true;
          sched_.restart();
          ESP_LOGI(TAG, "Initial sync done, free-running");
        }
        next_win_ms_ = sched_.after_success(t, resync_ms_, wifi_phase_() || cfg_.role == Role::MASTER);
        // audio: keep the clock fresh from the beacons (the radio is on anyway)
        if (audio_rx_ && (next_win_ms_ == ltc_core::NodeSchedule::NEVER || next_win_ms_ - t > AUDIO_RESYNC_MS))
          next_win_ms_ = t + AUDIO_RESYNC_MS;
      } else if (cfg_.source == Source::HOTSPOT && !hs_channel_known_) {
        // hotspot not found: rescan on the next window
        win_radio_off_();
        forget_bssid_();
        next_win_ms_ = t + (ever_synced_ ? 60000 : 5000);
        win_state_ = WinState::IDLE;
        break;
      } else if (!ever_synced_ && cfg_.role == Role::MASTER) {
        // base: the hotspot timeline could not be measured; after 3 tries go
        // back to the own clock so output and broadcast continue
        if (++base_fail_ >= 3) {
          win_radio_off_();
          win_state_ = WinState::IDLE;
          base_own_clock_();
          break;
        }
        Event e = {};
        e.type = Event::WINDOW_BEGIN;
        post_(e);
        win_end_ms_ = t + cfg_.initial_window_ms;
        win_start_ms_ = t;
        win_state_ = WinState::OPEN;
        ESP_LOGW(TAG, "Base: no hotspot beacons yet (try %u of 3)", (unsigned) base_fail_);
        break;
      } else if (!ever_synced_) {
        // nothing heard yet: keep listening (re-arm, e.g. wifi just connected)
        if (cfg_.source == Source::AUTO && !hotspot_ssid_.empty() && !wifi_phase_() && ++rearm_ % 3 == 0) {
          radio_off_();  // AUTO: the hotspot may have come up since: scan again
          hs_channel_known_ = false;
        }
        if (!win_radio_active_()) win_radio_on_();
        Event e = {};
        e.type = Event::WINDOW_BEGIN;
        post_(e);
        win_end_ms_ = t + cfg_.initial_window_ms;
        win_start_ms_ = t;
        win_state_ = WinState::OPEN;
        if (cfg_.source == Source::HOTSPOT) {
          hs_channel_known_ = false;
          ESP_LOGW(TAG, "No beacons from hotspot '%s' yet", hotspot_ssid_.c_str());
        } else if (cfg_.source == Source::AUTO) {
          hs_channel_known_ = false;
          ESP_LOGW(TAG, "No beacons from hotspot '%s' or a base yet (channel %u)", hotspot_ssid_.c_str(), channel_);
        } else {
          ESP_LOGW(TAG, "No master beacons received yet (channel %u)", channel_);
        }
        break;
      } else if (audio_rx_ && !hears_hotspot_()) {
        // audio from a base: stay on its channel, it may come back any moment
        next_win_ms_ = t + AUDIO_RESYNC_MS;
        ESP_LOGW(TAG, "Sync window failed, retrying in %u s (audio: radio stays on)", (unsigned) (AUDIO_RESYNC_MS / 1000));
      } else {
        win_radio_off_();
        hs_channel_known_ = false;  // the hotspot may have moved channel
        forget_bssid_();            // ... and a restarted phone hotspot has a new BSSID
        uint32_t retry = audio_rx_ ? AUDIO_RESYNC_MS : 60000;  // retry in a minute (audio: sooner)
        next_win_ms_ = t + retry;
        ESP_LOGW(TAG, "Sync window failed, retrying in %u s", (unsigned) (retry / 1000));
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
  if (online_) {
    if (hold) {
      if ((int32_t) (online_until_ms_ - (now + 60000)) < 0) online_until_ms_ = now + 60000;
      return;
    }
    bool can_sleep = ever_synced_ || source_ready_();
    if (host_->wifi_connected()) last_connected_ms_ = now;
    if (host_->client_connected()) client_seen_ = true;
    // nobody (Home Assistant) came to use the online time: save it
    if (cfg_.online_idle_ms > 0 && !client_seen_ && now - online_since_ms_ >= cfg_.online_idle_ms &&
        (int32_t) (now - online_until_ms_) < 0 && win_state_ == WinState::IDLE && can_sleep) {
      ESP_LOGI(TAG, "No client connected for %u s", (unsigned) (cfg_.online_idle_ms / 1000));
      go_low_power_();
      return;
    }
    // Online without a network (hotspot off / out of range) only costs power:
    // after OFFLINE_GRACE_MS without a connection, sync in low power instead.
    uint32_t since = (int32_t) (last_connected_ms_ - online_since_ms_) > 0 ? last_connected_ms_ : online_since_ms_;
    bool no_network = now - since >= OFFLINE_GRACE_MS;
    if (((int32_t) (now - online_until_ms_) >= 0 || no_network) && win_state_ == WinState::IDLE && can_sleep) {
      if (no_network && (int32_t) (now - online_until_ms_) < 0) ESP_LOGI(TAG, "No Wi-Fi connection for %u s", (unsigned) (OFFLINE_GRACE_MS / 1000));
      go_low_power_();
    }
  } else if ((hold || want_online_) && win_state_ == WinState::IDLE) {
    want_online_ = false;
    go_online_(now + 60000);
  }
}

void LtcDevice::go_low_power_() {
  if (!hybrid_) return;
  if (hears_hotspot_() && !ssid_configured_ && !learned_ssid_.empty() && learned_ssid_ != hotspot_ssid_) {
    hotspot_ssid_ = learned_ssid_;
    ltc_params::SsidRecord sp{};
    strncpy(sp.ssid, hotspot_ssid_.c_str(), sizeof(sp.ssid) - 1);
    if (store_->save(ltc_params::keys::HOTSPOT_SSID, sp)) store_->flush();
  }
  keep_bssid_ = hs_bssid_known_;  // same hotspot session as while online
  ESP_LOGI(TAG, "Entering low-power mode (hotspot '%s', channel %u)", hotspot_ssid_.c_str(), channel_);
  if (audio_rx_) radio_off_();  // the online radio (kept on for audio) is handed back first
  espnow_online_stop_();
  online_ = false;
  host_->wifi_disable();
  // resync on the normal low-power schedule from now on
  next_win_ms_ = sched_.on_low_power(now_ms_() - boot_ms_, resync_ms_, next_win_ms_, ever_synced_);
  if (audio_rx_) next_win_ms_ = now_ms_() - boot_ms_ + 1000;  // own radio back on for the stream
}

// A phone hotspot that was switched off and on comes back with a new random
// BSSID (and often another channel). The BSSID learned while online is only
// trusted until the first failed window; then match by SSID again.
void LtcDevice::forget_bssid_() {
  keep_bssid_ = false;
  hs_bssid_known_ = false;
}

void LtcDevice::go_online_(uint32_t until_ms) {
  if (!hybrid_) return;
  ESP_LOGI(TAG, "Going online (Wi-Fi, API, OTA)");
  radio_off_();
  online_ = true;
  keep_bssid_ = false;
  online_until_ms_ = until_ms;
  online_since_ms_ = now_ms_();
  client_seen_ = false;
  host_->wifi_enable();
  next_win_ms_ = (now_ms_() - boot_ms_) + 15000;  // resync once connected
}

void LtcDevice::enter_low_power() {
  if (!hybrid_) return;
  if (always_online_()) set_power_mode("hybrid");  // the button means "now", so it also ends always-online
  if (online_) online_until_ms_ = now_ms_();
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
  if (!ltc_params::parse_source(source, &x)) return false;
  if (x == Source::WIFI && own_wifi_) return false;  // needs the host's Wi-Fi
  uint8_t b = (uint8_t) x;
  if (!store_->save(ltc_params::keys::SOURCE, b)) return false;
  store_->flush();
  ESP_LOGI(TAG, "Time source: %s (applied after restart)", ltc_params::source_name(x));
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
  if (!hybrid_) return false;  // only nodes that can go online (hotspot source with the host's Wi-Fi)
  if (m == power_mode_) return true;
  power_mode_ = m;
  uint8_t b = (uint8_t) m;
  if (store_->save(ltc_params::keys::POWER_MODE, b)) store_->flush();
  ESP_LOGI(TAG, "Power mode: %s", ltc_params::power_mode_name(m));
  uint32_t now = now_ms_();
  if (m == ltc_params::PowerMode::ALWAYS_ONLINE) {
    if (!online_) want_online_ = true;
  } else if (m == ltc_params::PowerMode::HYBRID) {
    if (online_) online_until_ms_ = now + cfg_.after_change_ms;  // low power after the usual grace time
    else want_online_ = true;                                    // online for the regular online time
  } else if (online_) {
    online_until_ms_ = now + cfg_.after_change_ms;  // low power: leave after the grace time
  }
  return true;
}

void LtcDevice::go_online() {
  if (!hybrid_) return;
  if (online_)
    online_until_ms_ = now_ms_() + online_timeout_ms_;
  else
    want_online_ = true;
}

void LtcDevice::master_timebase_() {
  if (time_anchored_ || !host_->time_valid()) return;
  if (base_tsf_) return;  // on the hotspot timeline: tod_check_()
  struct timeval tv;
  gettimeofday(&tv, nullptr);
  int64_t net = esp_timer_get_time();
  time_t secs = tv.tv_sec;
  struct tm lt;
  localtime_r(&secs, &lt);
  int64_t tod = ((int64_t) (lt.tm_hour * 60 + lt.tm_min) * 60 + lt.tm_sec) * 1000000LL + tv.tv_usec;
  portENTER_CRITICAL(&lock_);
  shared_origin_ = net - tod;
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
  if (cfg_.source == Source::AUTO && cfg_.role == Role::NODE && following_shared_ == Follow::BASE) {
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
  if (cfg_.role != Role::MASTER) {
    sync_now();
    return;
  }
  time_anchored_ = false;
  if (host_->time_valid()) return;  // loop() re-anchors to time of day
  int64_t net = esp_timer_get_time();
  if (base_tsf_ && !net_now_(&net)) return;  // hotspot timeline not measured yet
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
  if (settings_enabled_()) {
    if ((uint8_t) r != settings_.rate) {
      ltc_core::SettingsPacket s = settings_;
      s.rate = (uint8_t) r;
      local_change_(s);
    }
    settings_changed_();
    return true;
  }
  rate_ = r;
  if (cfg_.role == Role::MASTER) {
    portENTER_CRITICAL(&lock_);
    // the origin is a point in time, independent of the rate, so every node
    // that switches to the same fps ends up with the same labels
    shared_rate_ = r;
    int64_t o = shared_origin_;
    portEXIT_CRITICAL(&lock_);
    Event e = {};
    e.type = Event::TIMEBASE;
    e.local_us = o + cfg_.output_offset_us;
    e.value = (double) (int) r;
    post_(e);
  }
  settings_changed_();
  return true;
}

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
  settings_ = s;
  if (save && store_->save(ltc_params::keys::SETTINGS, settings_)) store_->flush();  // a power switch has no shutdown hook
  if (tb_changed && q_ != nullptr) {
    Event e = {};
    e.type = Event::TIMEBASE;
    e.local_us = origin + cfg_.output_offset_us;
    e.value = (double) (int) rate_;
    post_(e);
  }
}

void LtcDevice::local_change_(ltc_core::SettingsPacket s) {
  s.magic = ltc_core::SETTINGS_MAGIC;
  s.version = ltc_core::SETTINGS_VERSION;
  s.group = group_hash_;
  s.rev = settings_.rev + 1;  // settings_ is always the newest we have seen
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
    espnow_online_stop_();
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

void LtcDevice::set_resync_minutes(float m) {
  if (!settings_enabled_()) {
    resync_ms_ = ltc_params::minutes_to_ms(m);
    return;
  }
  ltc_core::SettingsPacket s = settings_;
  s.resync_ms = ltc_params::minutes_to_ms(m);
  if (s.resync_ms != settings_.resync_ms) local_change_(s);
  settings_changed_();
}

void LtcDevice::set_online_minutes(float m) {
  if (!settings_enabled_()) {
    online_timeout_ms_ = ltc_params::minutes_to_ms(m);
    return;
  }
  ltc_core::SettingsPacket s = settings_;
  s.online_ms = ltc_params::minutes_to_ms(m);
  if (s.online_ms != settings_.online_ms) local_change_(s);
  settings_changed_();
}

void LtcDevice::reset_settings() {
  if (!settings_enabled_()) return;
  ltc_core::SettingsPacket s = settings_;
  s.rev = 0;
  if (store_->save(ltc_params::keys::SETTINGS, s)) store_->flush();
  ESP_LOGI(TAG, "Synced settings cleared; YAML defaults apply after restart");
}

void LtcDevice::settings_changed_() {
  client_seen_ = true;  // someone is using it
  if (hybrid_ && online_) online_until_ms_ = now_ms_() + cfg_.after_change_ms;
}

void LtcDevice::read_temperature_() {
#if SOC_TEMP_SENSOR_SUPPORTED
  if (tsens_ == nullptr) return;
  float t;
  if (temperature_sensor_get_celsius(tsens_, &t) != ESP_OK) return;
  last_temp_ = t;
  // Skip while the radio heats the die during a sync window.
  if ((cfg_.role == Role::NODE || base_tsf_) && cfg_.temperature_compensation && !radio_on_flag_ && !capture_on_) {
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
  portEXIT_CRITICAL(&lock_);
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
  else if (radio_on_flag_)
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
  int n = engine_.clock().window_samples();
  int64_t span = engine_.clock().window_span_us();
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
// base: follow the hotspot timeline when there is one, otherwise be the clock
// ---------------------------------------------------------------------------
void LtcDevice::win_radio_on_() {
  if (cfg_.role != Role::MASTER) {
    radio_on_();
    return;
  }
  if (capture_on_) return;
  if (!base_own_radio_ && !own_wifi_) {
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
      memcpy(hs_bssid_, ap.bssid, 6);
      hs_bssid_known_ = true;
    }
    esp_wifi_get_ps(&saved_ps_);
    esp_wifi_set_ps(WIFI_PS_NONE);
  } else {
    hs_bssid_known_ = false;  // own radio: match the hotspot by name
  }
  start_beacon_capture_();
  capture_on_ = true;
}

void LtcDevice::win_radio_off_() {
  if (cfg_.role != Role::MASTER) {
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
  espnow_up_ = true;
  if (beacon_timer_ != nullptr && !esp_timer_is_active(beacon_timer_)) esp_timer_start_periodic(beacon_timer_, 100000);
}

void LtcDevice::base_espnow_down_() {
  if (!espnow_up_) return;
  if (beacon_timer_ != nullptr) esp_timer_stop(beacon_timer_);  // no send while deinit runs
  bool held = audio_tx_ && tx_acquire_(TX_OTHER, 50);           // ... nor an audio frame
  espnow_up_ = false;
  esp_now_deinit();
  if (held) tx_release_();
}

void LtcDevice::base_reconnect_() {
  base_espnow_down_();
  esp_wifi_stop();
  base_own_radio_ = false;
  base_lost_ms_ = now_ms_();
  host_->wifi_enable();
  ESP_LOGI(TAG, "Base: hotspot found, reconnecting");
}

void LtcDevice::base_own_clock_() {
  base_tsf_ = false;
  base_fail_ = 0;
  hs_channel_known_ = false;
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
  ESP_LOGW(TAG, "Base: could not follow the hotspot, back to the own clock");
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
  if (cfg_.channel != 0 && !hs_channel_known_) channel_ = cfg_.channel;
  esp_wifi_set_channel(channel_, WIFI_SECOND_CHAN_NONE);
  base_espnow_up_();
}

void LtcDevice::base_start_tsf_() {
  base_tsf_ = true;
  base_fail_ = 0;
  portENTER_CRITICAL(&lock_);
  own_origin_ = shared_origin_;
  // the group's origin on the hotspot timeline (synced settings, else start_timecode)
  shared_origin_ = settings_.rev > 0 ? settings_.origin : base_origin_;
  shared_rate_ = rate_;
  Rate r = shared_rate_;
  int64_t o = shared_origin_;
  portEXIT_CRITICAL(&lock_);
  time_anchored_ = false;
  ever_synced_ = false;
  next_win_ms_ = 0;
  Event e = {};
  e.type = Event::BASE_FOLLOW;
  post_(e);
  e = {};
  e.type = Event::TIMEBASE;
  e.local_us = o + cfg_.output_offset_us;
  e.value = (double) (int) r;
  post_(e);
  ESP_LOGI(TAG, "Base: following the hotspot timeline (receivers jump once)");
}

void LtcDevice::base_manager_() {
  uint32_t now = now_ms_();
  bool hosted = !own_wifi_ && !base_own_radio_;
  if (hosted && host_->wifi_connected()) {
    base_lost_ms_ = now;
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
      channel_ = ap.primary;
      hs_channel_known_ = true;
      std::string ssid((const char *) ap.ssid);
      if (!ssid_configured_ && !ssid.empty() && ssid != hotspot_ssid_) {
        hotspot_ssid_ = ssid;
        ltc_params::SsidRecord sp{};
        strncpy(sp.ssid, ssid.c_str(), sizeof(sp.ssid) - 1);
        if (store_->save(ltc_params::keys::HOTSPOT_SSID, sp)) store_->flush();
      }
    }
    base_espnow_up_();  // after the host's Wi-Fi came back
    // follow the hotspot; after a failed attempt wait a minute before the next
    if (!base_tsf_ && (last_probe_ms_ == 0 || now - last_probe_ms_ >= BASE_PROBE_MS)) base_start_tsf_();
    return;
  }
  if (hosted) {
    // no network: a scanning Wi-Fi stack hops channels, so run the radio
    // ourselves -- only with a hotspot name to look for later (without one,
    // keep retrying the connection like a plain base always did)
    if (!hotspot_ssid_.empty() && now - base_lost_ms_ >= BASE_NO_WIFI_MS && win_state_ == WinState::IDLE) {
      win_radio_off_();
      base_espnow_down_();
      host_->wifi_disable();
      base_own_radio_ = true;
      base_radio_up_();
      last_probe_ms_ = now;
      ESP_LOGI(TAG, "Base: no Wi-Fi for %u s, broadcasting on channel %u", (unsigned) (BASE_NO_WIFI_MS / 1000), channel_);
    }
    return;
  }
  // own radio: look for the hotspot now and then (by name)
  if (probe_listen_) {
    if ((int32_t) (now - probe_until_ms_) < 0) return;
    bool heard = hs_bssid_known_;
    win_radio_off_();
    probe_listen_ = false;
    if (heard) {
      hs_channel_known_ = true;
      ESP_LOGI(TAG, "Base: hotspot '%s' heard on channel %u", hotspot_ssid_.c_str(), channel_);
      if (!own_wifi_) {
        base_reconnect_();  // back to the network (Home Assistant, OTA); follows once connected
      } else if (!base_tsf_) {
        base_start_tsf_();
      }
    }
    return;
  }
  if (hotspot_ssid_.empty() || win_state_ != WinState::IDLE) return;
  if (own_wifi_ && base_tsf_ && hs_channel_known_) return;  // following it: the windows keep track
  if (last_probe_ms_ != 0 && now - last_probe_ms_ < BASE_PROBE_MS) return;
  last_probe_ms_ = now;
  if (!own_wifi_ && base_tsf_ && hs_channel_known_) {
    base_reconnect_();  // the hotspot is there (windows hear it): back to Home Assistant
    return;
  }
  if (audio_tx_ && !base_tsf_) {
    // Broadcasting audio: a channel scan leaves this channel for ~2 s and cuts
    // the stream every probe. Listen for the hotspot here instead; a hotspot
    // that came back on another channel is found once audio is off.
    probe_listen_ = true;  // before the capture starts: no samples from the probe
    win_radio_on_();
    probe_until_ms_ = now + PROBE_LISTEN_MS;
    return;
  }
  uint8_t ch = channel_;
  if (hotspot_find_channel_()) {
    hs_channel_known_ = true;
    if (!own_wifi_) {
      base_reconnect_();  // back to the network (Home Assistant, OTA); follows once connected
    } else {
      esp_wifi_set_channel(channel_, WIFI_SECOND_CHAN_NONE);
      if (!base_tsf_) base_start_tsf_();
    }
  } else {
    channel_ = ch;
    esp_wifi_set_channel(channel_, WIFI_SECOND_CHAN_NONE);  // back to the broadcast channel
  }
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

// Timecode = time of day. A node with a valid clock (SNTP / Home Assistant)
// on the hotspot timeline compares the group's origin with the time of day
// every minute and, if it is off by more than 2 frames (start, hotspot TSF
// reset, crystal drift), sets it as a synced setting: the whole group moves
// together, so the nodes stay aligned to each other. The revision is the
// time in minutes, so it wins over the group's counter even if it was missed.
void LtcDevice::tod_check_() {
  bool base = cfg_.role == Role::MASTER && base_tsf_;
  bool recv = cfg_.role == Role::NODE && cfg_.time_of_day && settings_enabled_() &&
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
  struct tm lt;
  time_t secs = tv.tv_sec;
  localtime_r(&secs, &lt);
  int64_t tod = ((int64_t) (lt.tm_hour * 60 + lt.tm_min) * 60 + lt.tm_sec) * 1000000LL + tv.tv_usec;
  const int64_t DAY = 86400000000LL;
  portENTER_CRITICAL(&lock_);
  int64_t cur = shared_origin_;
  Rate r = shared_rate_;
  portEXIT_CRITICAL(&lock_);
  int64_t diff = ((net - tod - cur) % DAY + DAY) % DAY;  // timecode wraps daily
  if (diff > DAY / 2) diff -= DAY;
  double frame = ltc_core::frame_period_us(r);
  if (std::fabs((double) diff) <= 2 * frame) return;
  int64_t origin = cur + diff;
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
    local_change_(sp);
    uint32_t minutes = (uint32_t) (tv.tv_sec / 60);
    if (settings_.rev < minutes) {
      settings_.rev = minutes;
      if (store_->save(ltc_params::keys::SETTINGS, settings_)) store_->flush();
    }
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
