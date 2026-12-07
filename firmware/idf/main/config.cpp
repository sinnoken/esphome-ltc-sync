#include "config.h"

#include "esp_log.h"
#include "sdkconfig.h"
#include "tc_parse.h"

static const char *TAG = "ltc_config";

bool load_config_from_kconfig(ltc_params::Config *cfg) {
  using namespace ltc_params;
  Config c;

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
  c.temperature_compensation =
#ifdef CONFIG_LTC_TEMPERATURE_COMPENSATION
      true;
#else
      false;
#endif
  c.persist_model =
#ifdef CONFIG_LTC_PERSIST_MODEL
      true;
#else
      false;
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

  const char *reason = tc_parse::parse(CONFIG_LTC_START_TIMECODE, c.rate, &c.start_frames);
  if (reason != nullptr) {
    ESP_LOGE(TAG, "start timecode \"%s\": %s", CONFIG_LTC_START_TIMECODE, reason);
    return false;
  }

  c.output_offset_us = CONFIG_LTC_OUTPUT_OFFSET_US;
#ifdef CONFIG_LTC_OUTPUT_LINE
  c.output_level = 1;
#else
  c.output_level = 0;
#endif
  c.has_line_pin = CONFIG_LTC_LINE_GPIO >= 0;
  c.invert =
#ifdef CONFIG_LTC_INVERT
      true;
#else
      false;
#endif
  c.settings_sync =
#ifdef CONFIG_LTC_SETTINGS_SYNC
      true;
#else
      false;
#endif
  c.sync_group = CONFIG_LTC_SYNC_GROUP;
  c.log_stats_ms = (uint32_t) CONFIG_LTC_LOG_STATS_MS;

  // 原生專屬規則：沒有 Wi-Fi 上線，hotspot 來源不能「上線時學名稱」，必須設 SSID。
  if (c.role == Role::NODE && c.source == Source::HOTSPOT && c.hotspot_ssid.empty()) {
    ESP_LOGE(TAG, "source hotspot needs LTC_HOTSPOT_SSID (the native build cannot learn it while online)");
    return false;
  }
  // ESP-NOW 必須指定頻道（master 也是）。
  if ((c.role == Role::MASTER || c.source == Source::ESPNOW) && c.channel == 0) {
    ESP_LOGE(TAG, "espnow / master needs LTC_CHANNEL 1..13");
    return false;
  }

  reason = validate(c);
  if (reason != nullptr) {
    ESP_LOGE(TAG, "invalid configuration: %s", reason);
    return false;
  }
  *cfg = c;
  return true;
}

Hardware load_hardware_from_kconfig() {
  Hardware hw;
  hw.ltc_gpio = CONFIG_LTC_GPIO;
  hw.line_gpio = CONFIG_LTC_LINE_GPIO;
  hw.pps_gpio = CONFIG_LTC_PPS_GPIO;
  return hw;
}
