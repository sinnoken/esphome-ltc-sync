#include "config.h"

#include "sdkconfig.h"

const char *settings_from_kconfig(ltc_params::Settings *out) {
  using namespace ltc_params;
  Settings s;
  Config &c = s.cfg;

#if defined(CONFIG_LTC_ROLE_MASTER)
  c.role = Role::MASTER;
#else
  c.role = Role::NODE;
#endif
#if defined(CONFIG_LTC_SOURCE_ESPNOW)
  c.source = Source::ESPNOW;
#else
  c.source = Source::HOTSPOT;
#endif
  c.hotspot_ssid = CONFIG_LTC_HOTSPOT_SSID;
  c.channel = (uint8_t) CONFIG_LTC_CHANNEL;
  c.initial_window_ms = (uint32_t) CONFIG_LTC_INITIAL_WINDOW_MS;
  c.window_ms = (uint32_t) CONFIG_LTC_WINDOW_MS;
  c.resync_ms = (uint32_t) CONFIG_LTC_RESYNC_INTERVAL_MS;
#ifdef CONFIG_LTC_TEMPERATURE_COMPENSATION
  c.temperature_compensation = true;
#else
  c.temperature_compensation = false;
#endif
#ifdef CONFIG_LTC_PERSIST_MODEL
  c.persist_model = true;
#else
  c.persist_model = false;
#endif
#if defined(CONFIG_LTC_FPS_24)
  c.rate = ltc_core::Rate::FPS_24;
#elif defined(CONFIG_LTC_FPS_25)
  c.rate = ltc_core::Rate::FPS_25;
#elif defined(CONFIG_LTC_FPS_2997DF)
  c.rate = ltc_core::Rate::FPS_2997_DF;
#else
  c.rate = ltc_core::Rate::FPS_30;
#endif
  s.start_timecode = CONFIG_LTC_START_TIMECODE;  // finalize() turns it into start_frames
  c.output_offset_us = CONFIG_LTC_OUTPUT_OFFSET_US;
#ifdef CONFIG_LTC_OUTPUT_LINE
  c.output_level = 1;
#else
  c.output_level = 0;
#endif
#ifdef CONFIG_LTC_INVERT
  c.invert = true;
#else
  c.invert = false;
#endif
#ifdef CONFIG_LTC_SETTINGS_SYNC
  c.settings_sync = true;
#else
  c.settings_sync = false;
#endif
  c.sync_group = CONFIG_LTC_SYNC_GROUP;
  c.log_stats_ms = (uint32_t) CONFIG_LTC_LOG_STATS_MS;
#ifdef CONFIG_LTC_TIME_OF_DAY
  c.time_of_day = true;
#else
  c.time_of_day = false;
#endif
#ifdef CONFIG_LTC_AUDIO
  c.audio = Audio::ON;
#else
  c.audio = Audio::OFF;
#endif

  s.board.pin = CONFIG_LTC_GPIO;
  s.board.line_pin = CONFIG_LTC_LINE_GPIO;
  s.board.pps_pin = CONFIG_LTC_PPS_GPIO;
  s.board.led_pin = CONFIG_LTC_LED_GPIO;
  s.board.battery_pin = CONFIG_LTC_BATTERY_GPIO;
  s.board.audio_pin = CONFIG_LTC_AUDIO_GPIO;
  s.board.audio_click_pin = CONFIG_LTC_AUDIO_CLICK_GPIO;
  const char *e = set_param(s, "battery_divider", CONFIG_LTC_BATTERY_DIVIDER);
  if (e == nullptr) e = set_param(s, "utc_offset", CONFIG_LTC_UTC_OFFSET);
  if (e != nullptr) return e;

  *out = s;
  return nullptr;
}

const char *net_from_kconfig(NetSettings *out) {
  NetSettings n;
  const char *e = find_net_param("wifi_ssid")->set(n, CONFIG_LTC_WIFI_SSID);
  if (e == nullptr) e = find_net_param("wifi_password")->set(n, CONFIG_LTC_WIFI_PASSWORD);
  if (e == nullptr) e = find_net_param("timezone")->set(n, CONFIG_LTC_TIMEZONE);
  if (e != nullptr) return e;
  *out = n;
  return nullptr;
}
