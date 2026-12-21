#include "ltc_gen.h"

#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences.h"

#include <cinttypes>
#include <cmath>

#ifdef USE_WIFI
#include "esphome/components/wifi/wifi_component.h"
#endif
#ifdef USE_API
#include "esphome/components/api/api_server.h"
#endif

namespace esphome {
namespace ltc_gen {

static const char *const TAG = "ltc_gen";

// ---------------------------------------------------------------------------
// storage (ltc_params::Store on ESPHome preferences)
// ---------------------------------------------------------------------------
ESPPreferenceObject *PrefStore::get_(const char *key, size_t len) {
  uint32_t id = ltc_params::fnv1_hash(key);
  for (int i = 0; i < used_; i++)
    if (slots_[i].id == id && slots_[i].len == len) return &slots_[i].pref;
  if (used_ >= SLOTS) {
    ESP_LOGE(TAG, "Too many stored records (%s not stored)", key);
    return nullptr;
  }
  slots_[used_] = {id, len, global_preferences->make_preference(len, id)};
  return &slots_[used_++].pref;
}
bool PrefStore::load(const char *key, void *data, size_t len) {
  auto *p = get_(key, len);
  return p != nullptr && p->load(static_cast<uint8_t *>(data), len);
}
bool PrefStore::save(const char *key, const void *data, size_t len) {
  auto *p = get_(key, len);
  return p != nullptr && p->save(static_cast<const uint8_t *>(data), len);
}
void PrefStore::flush() { global_preferences->sync(); }

// ---------------------------------------------------------------------------
// host: ESPHome's wifi and time components
// ---------------------------------------------------------------------------
#ifdef USE_WIFI
bool EspHomeHost::owns_wifi() const { return true; }
void EspHomeHost::wifi_enable() { wifi::global_wifi_component->enable(); }
void EspHomeHost::wifi_disable() { wifi::global_wifi_component->disable(); }
bool EspHomeHost::wifi_connected() const { return wifi::global_wifi_component->is_connected(); }
#else
bool EspHomeHost::owns_wifi() const { return false; }
void EspHomeHost::wifi_enable() {}
void EspHomeHost::wifi_disable() {}
bool EspHomeHost::wifi_connected() const { return false; }
#endif
bool EspHomeHost::client_connected() const {
#ifdef USE_API
  return api::global_api_server != nullptr && api::global_api_server->is_connected();
#else
  return false;
#endif
}
void EspHomeHost::before_deep_sleep() { App.run_safe_shutdown_hooks(); }

bool EspHomeHost::time_valid() const {
#ifdef LTC_GEN_USE_TIME
  return time != nullptr && time->now().is_valid();
#else
  return false;
#endif
}

// ---------------------------------------------------------------------------
// component
// ---------------------------------------------------------------------------
void LtcGen::setup() {
  ltc_device::Hardware hw;
  hw.pin = pin_->get_pin();
  hw.line_pin = line_pin_ != nullptr ? line_pin_->get_pin() : -1;
  hw.pps_pin = pps_pin_ != nullptr ? pps_pin_->get_pin() : -1;
  hw.led_pin = led_pin_ != nullptr ? led_pin_->get_pin() : -1;
  hw.battery_pin = battery_pin_ != nullptr ? battery_pin_->get_pin() : -1;
  hw.battery_divider = battery_divider_;
  hw.audio_pin = audio_pin_ != nullptr ? audio_pin_->get_pin() : -1;
  hw.audio_click_pin = audio_click_pin_ != nullptr ? audio_click_pin_->get_pin() : -1;
  if (!dev_.start(cfg_, hw, store_, &host_)) this->mark_failed();
  // a base has no time source: no "Time Source" select in Home Assistant
  // (decided once per boot, before the API lists the entities; a role
  // change restarts the node)
  if (source_select_ != nullptr && dev_.config().role == Role::BASE) source_select_->set_internal(true);
}

void LtcGen::loop() {
  dev_.loop();
  uint32_t now = millis();
  if (now - last_publish_ms_ >= 1000) {
    last_publish_ms_ = now;
    publish_();
  }
}

bool LtcGen::set_role(const std::string &role) {
  if (role == dev_.get_role()) return true;
  if (!dev_.set_role(role)) return false;
  this->set_timeout("ltc_restart", 1000, []() { App.safe_reboot(); });
  return true;
}

bool LtcGen::set_source(const std::string &source) {
  if (source == dev_.get_source()) return true;
  if (!dev_.set_source(source)) return false;
  this->set_timeout("ltc_restart", 1000, []() { App.safe_reboot(); });
  return true;
}

bool LtcGen::set_audio(const std::string &audio) {
  if (audio == dev_.get_audio()) return true;
  if (!dev_.set_audio(audio)) return false;
  this->set_timeout("ltc_restart", 1000, []() { App.safe_reboot(); });
  return true;
}

void LtcGen::publish_() {
  ltc_device::Snapshot s = dev_.snapshot();
  const ltc_core::Stats &st = s.stats;
#ifdef USE_SENSOR
  if (ppm_sensor_ != nullptr && st.clock_valid) ppm_sensor_->publish_state(st.ppm);
  if (sync_error_sensor_ != nullptr && st.clock_valid) sync_error_sensor_->publish_state(st.sync_residual_us);
  if (phase_error_sensor_ != nullptr && st.clock_valid) phase_error_sensor_->publish_state(st.rms_err_us);
  if (temperature_sensor_ != nullptr && !std::isnan(s.temperature)) temperature_sensor_->publish_state(s.temperature);
  if (battery_sensor_ != nullptr && s.battery_readings != battery_published_) {  // new reading every 60 s
    battery_published_ = s.battery_readings;
    battery_sensor_->publish_state(s.battery_v);
  }
#endif
#ifdef USE_TEXT_SENSOR
  if (timecode_sensor_ != nullptr) {
    char b[16];
    ltc_core::format_timecode(st.tc, b, sizeof b);
    timecode_sensor_->publish_state(b);
  }
  if (source_sensor_ != nullptr && source_sensor_->get_state() != s.state) source_sensor_->publish_state(s.state);
  if (reference_ap_sensor_ != nullptr && !s.reference_ap.empty() && reference_ap_sensor_->get_state() != s.reference_ap)
    reference_ap_sensor_->publish_state(s.reference_ap);
#endif
#ifdef USE_BINARY_SENSOR
  if (locked_sensor_ != nullptr) locked_sensor_->publish_state(s.locked);
  if (low_battery_sensor_ != nullptr && s.battery_readings > 0) low_battery_sensor_->publish_state(s.low_battery);
#endif
  (void) st;
}

void LtcGen::dump_config() {
  const ltc_params::Config &c = dev_.config();
  ESP_LOGCONFIG(TAG, "LTC generator:");
  LOG_PIN("  Output pin (mic): ", pin_);
  if (line_pin_ != nullptr) LOG_PIN("  Output pin (line): ", line_pin_);
  ESP_LOGCONFIG(TAG, "  Output level: %s", dev_.get_output_level().c_str());
  if (pps_pin_ != nullptr) LOG_PIN("  PPS pin: ", pps_pin_);
  if (led_pin_ != nullptr) LOG_PIN("  LED pin: ", led_pin_);
  if (battery_pin_ != nullptr) {
    LOG_PIN("  Battery pin: ", battery_pin_);
    ESP_LOGCONFIG(TAG, "  Battery divider: %.2f", battery_divider_);
  }
  ESP_LOGCONFIG(TAG, "  Role: %s", dev_.get_role().c_str());
  if (c.role == Role::RECEIVER)
    ESP_LOGCONFIG(TAG, "  Source: %s, AP '%s'", c.source == Source::AUTO ? "auto (AP, else a base)" : "ap",
                  dev_.ap_ssid().c_str());
  ESP_LOGCONFIG(TAG, "  Frame rate: %s, start timecode %s", dev_.get_fps().c_str(), dev_.get_start_timecode().c_str());
  ESP_LOGCONFIG(TAG, "  Time of day: %s (UTC offset %s)", ONOFF(dev_.get_time_of_day()), dev_.get_utc_offset().c_str());
  ESP_LOGCONFIG(TAG, "  Audio reference track: %s%s", dev_.get_audio().c_str(),
                c.audio == ltc_params::Audio::OFF ? "" : c.role == Role::BASE ? " (sending test signal)" : " (receiving)");
  if (audio_pin_ != nullptr) LOG_PIN("  Audio pin (PDM): ", audio_pin_);
  if (audio_click_pin_ != nullptr) LOG_PIN("  Audio click pin: ", audio_click_pin_);
  ESP_LOGCONFIG(TAG, "  ESP-NOW channel: %u%s", dev_.channel(), dev_.own_wifi() ? "" : " (follows the wifi component)");
  if (c.role == Role::RECEIVER) {
    ESP_LOGCONFIG(TAG, "  Initial window: %" PRIu32 " ms, window: %" PRIu32 " ms, resync: %" PRIu32 " ms",
                  c.initial_window_ms, c.window_ms, dev_.resync_ms());
    if (c.log_stats_ms > 0) ESP_LOGCONFIG(TAG, "  Stats log: every %u s", (unsigned) (c.log_stats_ms / 1000));
  }
  ESP_LOGCONFIG(TAG, "  Output offset: %" PRId32 " us", c.output_offset_us);
  if (dev_.hybrid()) {
    ESP_LOGCONFIG(TAG, "  Hybrid: online %" PRIu32 " s after boot, %" PRIu32 " s after a change; USB host keeps online: %s",
                  dev_.online_timeout_ms() / 1000, dev_.after_change_ms() / 1000, YESNO(c.usb_keeps_online));
    ESP_LOGCONFIG(TAG, "  Power mode: %s", dev_.get_power_mode().c_str());
  }
}

}  // namespace ltc_gen
}  // namespace esphome
