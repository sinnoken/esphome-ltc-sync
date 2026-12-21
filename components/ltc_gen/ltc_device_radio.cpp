#include "ltc_device_priv.h"

namespace ltc_device {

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
    portENTER_CRITICAL(&lock_);
    memcpy(hs_bssid_, ap.bssid, 6);
    hs_bssid_known_ = true;
    portEXIT_CRITICAL(&lock_);
    channel_ = ap.primary;
    hs_channel_known_ = true;
    learned_ssid_ = std::string((const char *) ap.ssid);
    esp_wifi_get_ps(&saved_ps_);
    esp_wifi_set_ps(WIFI_PS_NONE);  // receive every beacon during the window
    start_beacon_capture_();
    // audio packets / base beacons (auto) on the AP's channel
    if (audio_rx_ || cfg_.source == Source::AUTO) espnow_online_start_();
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
    portENTER_CRITICAL(&lock_);
    espnow_up_ = true;
    portEXIT_CRITICAL(&lock_);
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

// hotspot_ssid_ changed (loop): the copy promisc_cb_ matches against
void LtcDevice::publish_ssid_() {
  size_t n = std::min(hotspot_ssid_.size(), sizeof(hs_ssid_));
  portENTER_CRITICAL(&lock_);
  memcpy(hs_ssid_, hotspot_ssid_.data(), n);
  hs_ssid_len_ = (uint8_t) n;
  portEXIT_CRITICAL(&lock_);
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
  // loop() changes the hotspot and BSSID: work on copies taken under the lock
  uint8_t want[6];
  char ssid[sizeof(self->hs_ssid_)];
  portENTER_CRITICAL(&self->lock_);
  bool known = self->hs_bssid_known_;
  memcpy(want, self->hs_bssid_, 6);
  uint8_t sl = self->hs_ssid_len_;
  memcpy(ssid, self->hs_ssid_, sl);
  portEXIT_CRITICAL(&self->lock_);
  if (known) {
    if (memcmp(bssid, want, 6) != 0) return;
  } else {
    if (sl == 0) return;  // no name: never follow an unknown (or hidden) AP
    // first IE must be the SSID
    const uint8_t *ie = p + 36;
    if (ie[0] != 0 || ie[1] != sl || 38 + (int) sl > len || memcmp(ie + 2, ssid, sl) != 0) return;
    portENTER_CRITICAL(&self->lock_);
    memcpy(self->hs_bssid_, bssid, 6);
    self->hs_bssid_known_ = true;
    portEXIT_CRITICAL(&self->lock_);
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
  // audio on: wait (briefly) for the audio frame in flight; else skip this beacon
  if (audio_tx_ && !tx_acquire_(TX_BEACON, 3)) return;
  ltc_core::Beacon b = {};
  b.magic = ltc_core::BEACON_MAGIC;
  b.version = ltc_core::BEACON_VERSION;
  portENTER_CRITICAL(&lock_);
  b.session = session_;  // with the origin: one timeline
  b.rate = (uint8_t) shared_rate_;
  b.origin_net = shared_origin_;
  b.seq = seq_++;
  int64_t prev = (b.seq > 0 && tx_stamp_seq_ == b.seq - 1) ? tx_stamp_ : 0;
  bool tsf = base_tsf_shared_;
  bool valid = nm_valid_;
  if (tsf && prev != 0) prev = (int64_t) llround(nm_net_ + nm_rate_ * (double) (prev - nm_local_));
  b.prev_tx_net = prev;
  last_sent_seq_ = b.seq;
  // hotspot timeline not measured yet: stay silent; ESP-NOW down: nothing to send on
  bool send = !(tsf && !valid) && espnow_up_;
  if (send) espnow_sending_++;  // base_espnow_down_() waits for it
  portEXIT_CRITICAL(&lock_);
  bool ok = send && esp_now_send(BROADCAST, (const uint8_t *) &b, sizeof(b)) == ESP_OK;
  if (send) {
    portENTER_CRITICAL(&lock_);
    espnow_sending_--;
    portEXIT_CRITICAL(&lock_);
  }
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
  portENTER_CRITICAL(&lock_);
  bool up = espnow_up_;
  if (up) espnow_sending_++;  // base_espnow_down_() waits for it
  portEXIT_CRITICAL(&lock_);
  bool ok = up && esp_now_send(BROADCAST, data, len) == ESP_OK;
  if (up) {
    portENTER_CRITICAL(&lock_);
    espnow_sending_--;
    portEXIT_CRITICAL(&lock_);
  }
  if (!ok) tx_release_();
  return ok;
}

}  // namespace ltc_device
