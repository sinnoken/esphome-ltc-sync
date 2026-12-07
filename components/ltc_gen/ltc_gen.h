#pragma once

#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/preferences.h"

#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif
#ifdef USE_TEXT_SENSOR
#include "esphome/components/text_sensor/text_sensor.h"
#endif
#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif
#ifdef LTC_GEN_USE_TIME
#include "esphome/components/time/real_time_clock.h"
#endif

#include <string>

#include <driver/rmt_tx.h>
#include <esp_now.h>
#include <esp_random.h>
#include <esp_wifi.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <soc/soc_caps.h>

#if SOC_TEMP_SENSOR_SUPPORTED
#include <driver/temperature_sensor.h>
#endif

#include "ltc_core.h"
#include "ltc_params.h"

namespace esphome {
namespace ltc_gen {

// Parameters, defaults, validation and storage keys live in ltc_params.h
// (shared with a native ESP-IDF build); this file is the ESPHome adapter.
using Role = ltc_params::Role;
// Where a node gets its time from.
// WIFI: the node stays associated through ESPHome's wifi component and reads
// the AP's TSF directly (normal ESPHome device: API, OTA, entities).
using Source = ltc_params::Source;

// Everything the real-time task receives goes through one queue so it can
// block on a single object.
struct Event {
  enum Type : uint8_t { FRAME_DONE, BEACON, TSF_SAMPLE, WINDOW_BEGIN, WINDOW_END, TEMPERATURE, TIMEBASE, JAM, SET_LEVEL };
  Type type;
  int64_t local_us;
  int64_t aux;  // TSF_SAMPLE: the hotspot's TSF
  double value;
  ltc_core::Beacon beacon;
};

// ltc_params::Store on ESPHome preferences (NVS on ESP32). Same ids as
// before (fnv1_hash of the key), so data saved by earlier versions stays valid.
class PrefStore : public ltc_params::Store {
 public:
  using ltc_params::Store::load;
  using ltc_params::Store::save;
  bool load(const char *key, void *data, size_t len) override;
  bool save(const char *key, const void *data, size_t len) override;
  void flush() override;

 protected:
  // ESPHome allocates a backend per make_preference() and never frees it:
  // keep one object per key instead of making one per load / save.
  ESPPreferenceObject *get_(const char *key, size_t len);
  struct Slot {
    uint32_t id;
    size_t len;
    ESPPreferenceObject pref;
  };
  static const int SLOTS = 8;
  Slot slots_[SLOTS];
  int used_{0};
};

class LtcGen : public Component {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

  // --- configuration (code generation) ---
  void set_pin(InternalGPIOPin *pin) { pin_ = pin; }
  void set_pps_pin(InternalGPIOPin *pin) { pps_pin_ = pin; }
  void set_line_pin(InternalGPIOPin *pin) {
    line_pin_ = pin;
    cfg_.has_line_pin = pin != nullptr;
  }
  void set_initial_level(uint8_t l) { cfg_.output_level = l; }
  void set_invert(bool v) { cfg_.invert = v; }
  void set_role(Role r) { cfg_.role = r; }
  void set_source(Source s) { cfg_.source = s; }
  void set_hotspot_ssid(const std::string &s) { cfg_.hotspot_ssid = s; }
  void set_rate(uint8_t r) { cfg_.rate = (ltc_core::Rate) r; }
  void set_channel(uint8_t c) { cfg_.channel = c; }
  void set_initial_window(uint32_t ms) { cfg_.initial_window_ms = ms; }
  void set_window(uint32_t ms) { cfg_.window_ms = ms; }
  void set_log_stats(uint32_t ms) { cfg_.log_stats_ms = ms; }
  void set_resync_interval(uint32_t ms) { cfg_.resync_ms = ms; }
  void set_temperature_compensation(bool v) { cfg_.temperature_compensation = v; }
  void set_persist_model(bool v) { cfg_.persist_model = v; }
  void set_output_offset(int32_t us) { cfg_.output_offset_us = us; }
  void set_start_timecode_frames(int64_t f) { cfg_.start_frames = f; }
#ifdef LTC_GEN_USE_TIME
  void set_time(time::RealTimeClock *t) { time_ = t; }
#endif
#ifdef USE_SENSOR
  void set_ppm_sensor(sensor::Sensor *s) { ppm_sensor_ = s; }
  void set_sync_error_sensor(sensor::Sensor *s) { sync_error_sensor_ = s; }
  void set_phase_error_sensor(sensor::Sensor *s) { phase_error_sensor_ = s; }
  void set_temperature_sensor(sensor::Sensor *s) { temperature_sensor_ = s; }
#endif
#ifdef USE_TEXT_SENSOR
  void set_timecode_sensor(text_sensor::TextSensor *s) { timecode_sensor_ = s; }
  void set_state_sensor(text_sensor::TextSensor *s) { source_sensor_ = s; }
#endif
#ifdef USE_BINARY_SENSOR
  void set_locked_sensor(binary_sensor::BinarySensor *s) { locked_sensor_ = s; }
#endif

  // --- runtime API (lambdas) ---
  // "24", "25", "29.97df", "30"
  bool set_fps(const std::string &fps);
  std::string get_fps() const;
  // Master: re-take the time of day (or restart at start_timecode).
  void jam();
  // Node: start a sync window now.
  void sync_now() { sync_now_ = true; }
  // Hybrid node (hotspot source + wifi component):
  void enter_low_power();                     // leave Wi-Fi now
  void go_online();                           // come back online (HA / OTA)
  void set_charging(bool c) { charging_ = c; }  // e.g. from a VBUS sense pin: stay online while true
  void set_ota_active(bool a) { ota_active_ = a; }
  bool is_online() const { return !hybrid_ || online_; }
  // Synced settings (hotspot / wifi nodes): change on one node, all follow.
  void set_sync_group(const std::string &g) { cfg_.sync_group = g; }
  void set_settings_sync(bool v) { cfg_.settings_sync = v; }
  float get_resync_minutes() const { return resync_ms_ / 60000.0f; }
  void set_resync_minutes(float m);
  float get_online_minutes() const { return online_timeout_ms_ / 60000.0f; }
  void set_online_minutes(float m);
  uint32_t settings_rev() const { return settings_.rev; }
  void reset_settings();
  void set_online_timeout(uint32_t ms) { cfg_.online_timeout_ms = ms; }
  void set_after_change(uint32_t ms) { cfg_.after_change_ms = ms; }
  void set_usb_keeps_online(bool v) { cfg_.usb_keeps_online = v; }
  // Hybrid: stay online all the time (keeps an iPhone hotspot from hiding, as
  // the phone sees a connected device). Per node, saved in flash, not synced.
  void set_always_online_default(bool v) { cfg_.always_online = v; }
  void set_always_online(bool v);
  bool get_always_online() const { return always_online_; }
  // Output level (per node, saved in flash): "mic" or "line" (needs line_pin).
  // Switching rebuilds the RMT channel: a short LTC gap, do it while setting up.
  bool set_output_level(const std::string &level);
  std::string get_output_level() const;
  std::string timecode() const;
  bool is_locked() const;

 protected:
  // radio
  void radio_init_();
  void radio_on_();
  void radio_off_();
  static void recv_cb_(const esp_now_recv_info_t *info, const uint8_t *data, int len);
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 0)
  static void send_cb_(const esp_now_send_info_t *info, esp_now_send_status_t status);
#else
  static void send_cb_(const uint8_t *mac, esp_now_send_status_t status);
#endif
  static void promisc_cb_(void *buf, wifi_promiscuous_pkt_type_t type);
  bool hotspot_find_channel_();
  static void beacon_timer_cb_(void *arg);
  void send_beacon_();

  // real-time task
  static void task_entry_(void *arg);
  void task_();
  void start_stream_();
  void queue_frame_();
  static bool rmt_done_cb_(rmt_channel_handle_t ch, const rmt_tx_done_event_data_t *ed, void *ctx);
  void post_(const Event &e);

  // loop helpers
  void node_schedule_();
  void master_timebase_();
  void read_temperature_();
  void publish_();
  std::string state_text_(const ltc_core::Stats &st, bool synced, int64_t anchor);
  void log_stats_(const ltc_core::Stats &st, bool synced, int64_t anchor);
  void note_window_progress_();
  void forget_bssid_();
  void save_model_();

  // config (from YAML; validated in setup)
  ltc_params::Config cfg_;
  PrefStore store_;
  void apply_config_();
  InternalGPIOPin *pin_{nullptr};
  InternalGPIOPin *pps_pin_{nullptr};
  int pps_gpio_{-1};
  InternalGPIOPin *line_pin_{nullptr};
  uint8_t level_{0};
  volatile int pending_level_{-1};
  bool build_channel_(uint8_t level);
  std::string hotspot_ssid_;
  ltc_core::Rate rate_{ltc_core::Rate::FPS_30};
  uint8_t channel_{1};
  uint32_t last_stats_ms_{0};
  // window progress, written by the real-time task
  int win_samples_{0};
  int64_t win_span_us_{0};
  bool win_needs_span_{true};
  uint32_t win_start_ms_{0};
  uint32_t resync_ms_{600000};
#ifdef LTC_GEN_USE_TIME
  time::RealTimeClock *time_{nullptr};
#endif

  // real-time state (owned by the task)
  ltc_core::Engine engine_{10e6};
  ltc_core::BeaconPairer pairer_;
  bool streaming_{false};
  static const int RING = ltc_core::Engine::RING;
  rmt_symbol_word_t buf_[RING][ltc_core::MAX_SEGMENTS / 2];
  uint32_t queued_tx_{0};
  volatile uint8_t pps_flag_[RING] = {0};
  volatile uint32_t isr_done_{0};

  // handles
  rmt_channel_handle_t chan_{nullptr};
  rmt_encoder_handle_t enc_{nullptr};
  QueueHandle_t q_{nullptr};
  TaskHandle_t task_handle_{nullptr};
  esp_timer_handle_t beacon_timer_{nullptr};
  bool radio_ready_{false};
  bool radio_on_flag_{false};
  bool own_wifi_{true};  // false when ESPHome's wifi component owns the radio
  uint8_t hs_bssid_[6] = {0};
  volatile bool hs_bssid_known_{false};
  bool hs_channel_known_{false};
#if SOC_TEMP_SENSOR_SUPPORTED
  temperature_sensor_handle_t tsens_{nullptr};
#endif
  float last_temp_{NAN};

  // shared between task / callbacks / loop (guarded by lock_)
  portMUX_TYPE lock_ = portMUX_INITIALIZER_UNLOCKED;
  ltc_core::Stats stats_;
  bool synced_{false};
  int64_t last_anchor_local_{0};
  double model_c_[3] = {0, 0, 0};
  double model_range_[2] = {0, 0};
  int model_points_{0};
  double model_spread_{0};
  bool model_learned_{false};
  int window_result_{0};  // 0 pending, 1 ok, -1 failed
  ltc_core::Rate shared_rate_{ltc_core::Rate::FPS_30};
  int64_t shared_origin_{0};
  int64_t base_origin_{0};  // origin from start_timecode, kept in µs across fps changes
  uint32_t session_{0};
  uint32_t seq_{0};
  uint32_t last_sent_seq_{0};
  uint32_t tx_stamp_seq_{UINT32_MAX};
  int64_t tx_stamp_{0};

  // loop state
  enum class WinState : uint8_t { IDLE, OPEN, CLOSING } win_state_{WinState::IDLE};
  uint32_t boot_ms_{0};
  uint32_t win_end_ms_{0};
  uint32_t next_win_ms_{0};
  ltc_core::NodeSchedule sched_;
  bool ever_synced_{false};
  bool sync_now_{false};
  bool time_anchored_{false};
  uint32_t last_publish_ms_{0};
  uint32_t last_temp_ms_{0};
  uint32_t last_save_ms_{0};
  // hybrid mode (hotspot source + ESPHome wifi component)
  void power_manager_();
  void go_low_power_();
  void go_online_(uint32_t until_ms);
  bool usb_host_connected_();
  void settings_changed_();
  void start_beacon_capture_();
  bool wifi_phase_() const { return cfg_.source == Source::WIFI || (hybrid_ && online_); }
  bool hybrid_{false};
  bool online_{false};
  bool want_online_{false};
  bool keep_bssid_{false};
  bool charging_{false};
  bool ota_active_{false};
  uint32_t online_until_ms_{0};
  uint32_t online_timeout_ms_{1800000};
  bool always_online_{false};
  std::string learned_ssid_;
  bool ssid_configured_{false};  // hotspot_ssid set in YAML (wins over the learned one)
  wifi_ps_type_t saved_ps_{WIFI_PS_NONE};
  // settings sync
  bool settings_enabled_() const { return cfg_.settings_sync && cfg_.role == Role::NODE && cfg_.source != Source::ESPNOW; }
  void load_settings_();
  void apply_settings_(const ltc_core::SettingsPacket &s, bool save);
  void local_change_(ltc_core::SettingsPacket s);
  void receive_settings_(const uint8_t *body);
  void settings_loop_();
  void espnow_online_start_();
  void espnow_online_stop_();
  uint32_t group_hash_{0};
  uint32_t my_id_{0};
  ltc_core::SettingsPacket settings_{};
  ltc_core::SettingsPacket inbox_{};
  bool inbox_flag_{false};
  bool jam_pending_{false};
  int64_t jam_origin_{0};
  bool espnow_online_{false};
  uint32_t last_settings_tx_ms_{0};

  static LtcGen *instance_;

#ifdef USE_SENSOR
  sensor::Sensor *ppm_sensor_{nullptr};
  sensor::Sensor *sync_error_sensor_{nullptr};
  sensor::Sensor *phase_error_sensor_{nullptr};
  sensor::Sensor *temperature_sensor_{nullptr};
#endif
#ifdef USE_TEXT_SENSOR
  text_sensor::TextSensor *timecode_sensor_{nullptr};
  text_sensor::TextSensor *source_sensor_{nullptr};
#endif
#ifdef USE_BINARY_SENSOR
  binary_sensor::BinarySensor *locked_sensor_{nullptr};
#endif
};

}  // namespace ltc_gen
}  // namespace esphome
