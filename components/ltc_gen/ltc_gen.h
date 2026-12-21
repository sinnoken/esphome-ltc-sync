#pragma once
// ESPHome adapter. Parameters, defaults, validation and storage keys live in
// ltc_params.h, the device itself (RMT, radio, sync, power) in ltc_device.h;
// both are shared with the native ESP-IDF firmware (firmware/idf). This file
// only maps YAML, entities, the wifi / time components and preferences.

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

#include "ltc_device.h"
#include "ltc_params.h"

namespace esphome {
namespace ltc_gen {

using Role = ltc_params::Role;
// Where a receiver gets its time from: ap or auto (ltc_params.h).
using Source = ltc_params::Source;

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
  static const int SLOTS = 12;  // ltc_params::keys has 9 records (+ the v1 settings record read once, #2)
  Slot slots_[SLOTS];
  int used_{0};
};

// What ESPHome provides to the device: its wifi component and time source.
class EspHomeHost : public ltc_device::Host {
 public:
  bool owns_wifi() const override;
  void wifi_enable() override;
  void wifi_disable() override;
  bool wifi_connected() const override;
  bool time_valid() const override;
  bool client_connected() const override;
  void before_deep_sleep() override;
#ifdef LTC_GEN_USE_TIME
  time::RealTimeClock *time{nullptr};
#endif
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
  void set_led_pin(InternalGPIOPin *pin) { led_pin_ = pin; }
  void set_battery_pin(InternalGPIOPin *pin) { battery_pin_ = pin; }
  void set_battery_divider(float d) { battery_divider_ = d; }
  void set_audio_pin(InternalGPIOPin *pin) { audio_pin_ = pin; }
  void set_audio_click_pin(InternalGPIOPin *pin) { audio_click_pin_ = pin; }
  void set_audio_default(uint8_t a) { cfg_.audio = (ltc_params::Audio) a; }
  void set_initial_level(uint8_t l) { cfg_.output_level = l; }
  void set_invert(bool v) { cfg_.invert = v; }
  void set_role(Role r) { cfg_.role = r; }
  void set_source(Source s) { cfg_.source = s; }
  void set_ap_ssid(const std::string &s) { cfg_.ap_ssid = s; }
  void set_rate(uint8_t r) { cfg_.rate = (ltc_core::Rate) r; }
  void set_channel(uint8_t c) { cfg_.channel = c; }
  void set_initial_window(uint32_t ms) { cfg_.initial_window_ms = ms; }
  void set_window(uint32_t ms) { cfg_.window_ms = ms; }
  void set_log_stats(uint32_t ms) { cfg_.log_stats_ms = ms; }
  void set_resync_interval(uint32_t ms) { cfg_.resync_ms = ms; }
  void set_output_offset(int32_t us) { cfg_.output_offset_us = us; }
  void set_start_timecode_frames(int64_t f) { cfg_.start_frames = f; }
  void set_sync_group(const std::string &g) { cfg_.sync_group = g; }
  void set_online_timeout(uint32_t ms) { cfg_.online_timeout_ms = ms; }
  void set_after_change(uint32_t ms) { cfg_.after_change_ms = ms; }
  void set_usb_keeps_online(bool v) { cfg_.usb_keeps_online = v; }
  void set_low_battery(float warn, float cut) {
    cfg_.low_battery_warning_v = warn;
    cfg_.low_battery_cutoff_v = cut;
  }
  void set_led_mode(uint8_t m) { cfg_.led_mode = (ltc_params::LedMode) m; }
  void set_online_idle(uint32_t ms) { cfg_.online_idle_ms = ms; }
  // first-boot defaults of the group settings (synced, changed at run time below)
  void set_time_of_day_default(bool v) { cfg_.time_of_day = v; }
  void set_utc_offset_default(int minutes) { cfg_.utc_offset_min = (int16_t) minutes; }
  void set_power_mode_default(uint8_t m) { cfg_.power_mode = (ltc_params::PowerMode) m; }
  // the "Time Source" select (time_source_select:): hidden from Home
  // Assistant on a base, which has no time source
  void set_source_select(EntityBase *e) { source_select_ = e; }
#ifdef LTC_GEN_USE_TIME
  void set_time(time::RealTimeClock *t) { host_.time = t; }
#endif
#ifdef USE_SENSOR
  void set_ppm_sensor(sensor::Sensor *s) { ppm_sensor_ = s; }
  void set_sync_error_sensor(sensor::Sensor *s) { sync_error_sensor_ = s; }
  void set_phase_error_sensor(sensor::Sensor *s) { phase_error_sensor_ = s; }
  void set_temperature_sensor(sensor::Sensor *s) { temperature_sensor_ = s; }
  void set_battery_sensor(sensor::Sensor *s) { battery_sensor_ = s; }
#endif
#ifdef USE_TEXT_SENSOR
  void set_timecode_sensor(text_sensor::TextSensor *s) { timecode_sensor_ = s; }
  void set_state_sensor(text_sensor::TextSensor *s) { source_sensor_ = s; }
  void set_reference_ap_sensor(text_sensor::TextSensor *s) { reference_ap_sensor_ = s; }
#endif
#ifdef USE_BINARY_SENSOR
  void set_locked_sensor(binary_sensor::BinarySensor *s) { locked_sensor_ = s; }
  void set_low_battery_sensor(binary_sensor::BinarySensor *s) { low_battery_sensor_ = s; }
#endif

  // --- runtime API (lambdas) ---
  // "24", "25", "29.97df", "30"
  bool set_fps(const std::string &fps) { return dev_.set_fps(fps); }
  std::string get_fps() const { return dev_.get_fps(); }
  // Base: re-take the time of day (or restart at start_timecode).
  void jam() { dev_.jam(); }
  // Node: start a sync window now.
  void sync_now() { dev_.sync_now(); }
  // Hybrid node (AP source + wifi component):
  void enter_low_power() { dev_.enter_low_power(); }   // leave Wi-Fi now
  void go_online() { dev_.go_online(); }               // come back online (HA / OTA)
  void set_charging(bool c) { dev_.set_charging(c); }  // e.g. from a VBUS sense pin: stay online while true
  void set_ota_active(bool a) { dev_.set_ota_active(a); }
  bool is_online() const { return dev_.is_online(); }
  // Synced settings: change on one node, the whole group follows.
  float get_resync_minutes() const { return dev_.get_resync_minutes(); }
  void set_resync_minutes(float m) { dev_.set_resync_minutes(m); }
  float get_online_minutes() const { return dev_.get_online_minutes(); }
  void set_online_minutes(float m) { dev_.set_online_minutes(m); }
  // online_after_change ("Online Time After Change") and start_timecode
  // ("Start Timecode", "HH:MM:SS:FF", applies at the next Jam): group settings (#2)
  float get_after_change_minutes() const { return dev_.get_after_change_minutes(); }
  void set_after_change_minutes(float m) { dev_.set_after_change_minutes(m); }
  std::string get_start_timecode() const { return dev_.get_start_timecode(); }
  bool set_start_timecode(const std::string &tc) { return dev_.set_start_timecode(tc); }
  // timecode = time of day on / off ("Time of Day" switch; off keeps the last
  // origin) and the group's UTC offset "+08:00" ("UTC Offset" select).
  void set_time_of_day(bool on) { dev_.set_time_of_day(on); }
  bool get_time_of_day() const { return dev_.get_time_of_day(); }
  bool set_utc_offset(const std::string &offset) { return dev_.set_utc_offset(offset); }
  std::string get_utc_offset() const { return dev_.get_utc_offset(); }
  uint32_t settings_rev() const { return dev_.settings_rev(); }
  void reset_settings() { dev_.reset_settings(); }
  // Hybrid power mode, per node, saved in flash, not synced: "hybrid",
  // "low_power" (no online phase) or "always_online" (keeps an iPhone hotspot
  // from hiding, as the phone sees a connected device; ~2x power).
  bool set_power_mode(const std::string &m) { return dev_.set_power_mode(m); }
  // Role "receiver" / "base" and time source "ap" / "auto" (old values
  // "espnow" = auto, "wifi" = ap + always_online; per node, saved): the node
  // restarts 1 s later to apply them.
  bool set_role(const std::string &role);
  std::string get_role() const { return dev_.get_role(); }
  bool set_source(const std::string &source);
  std::string get_source() const { return dev_.get_source(); }
  std::string get_power_mode() const { return dev_.get_power_mode(); }
  // Audio reference track "off" / "on" (base: sends, receiver: plays), per
  // node, saved: the node restarts 1 s later to apply it ("Audio" select).
  bool set_audio(const std::string &audio);
  std::string get_audio() const { return dev_.get_audio(); }
  void set_always_online(bool v) { dev_.set_always_online(v); }
  bool get_always_online() const { return dev_.get_always_online(); }
  // Output level (per node, saved in flash): "mic" or "line" (needs line_pin).
  // Switching rebuilds the RMT channel: a short LTC gap, do it while setting up.
  bool set_output_level(const std::string &level) { return dev_.set_output_level(level); }
  std::string get_output_level() const { return dev_.get_output_level(); }
  std::string timecode() const { return dev_.timecode(); }
  bool is_locked() const { return dev_.is_locked(); }

 protected:
  void publish_();

  ltc_params::Config cfg_;
  PrefStore store_;
  EspHomeHost host_;
  ltc_device::LtcDevice dev_;
  InternalGPIOPin *pin_{nullptr};
  InternalGPIOPin *pps_pin_{nullptr};
  InternalGPIOPin *line_pin_{nullptr};
  InternalGPIOPin *led_pin_{nullptr};
  InternalGPIOPin *battery_pin_{nullptr};
  InternalGPIOPin *audio_pin_{nullptr};
  InternalGPIOPin *audio_click_pin_{nullptr};
  float battery_divider_{2.0f};
  uint32_t last_publish_ms_{0};
  uint32_t battery_published_{0};
  EntityBase *source_select_{nullptr};

#ifdef USE_SENSOR
  sensor::Sensor *ppm_sensor_{nullptr};
  sensor::Sensor *sync_error_sensor_{nullptr};
  sensor::Sensor *phase_error_sensor_{nullptr};
  sensor::Sensor *temperature_sensor_{nullptr};
  sensor::Sensor *battery_sensor_{nullptr};
#endif
#ifdef USE_TEXT_SENSOR
  text_sensor::TextSensor *timecode_sensor_{nullptr};
  text_sensor::TextSensor *source_sensor_{nullptr};
  text_sensor::TextSensor *reference_ap_sensor_{nullptr};
#endif
#ifdef USE_BINARY_SENSOR
  binary_sensor::BinarySensor *locked_sensor_{nullptr};
  binary_sensor::BinarySensor *low_battery_sensor_{nullptr};
#endif
};

}  // namespace ltc_gen
}  // namespace esphome
