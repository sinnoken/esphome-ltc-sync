// Entry point of the native ESP-IDF LTC node.
// Layers, lowest first: built-in defaults (Kconfig) < settings file (JSON in NVS)
// < values the device keeps itself (SYNCED from the group, NODE: output level, always online).
// The USB-serial console edits the settings file; see README.md.
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "config.h"
#include "console.h"
#include "esp_log.h"
#include "ltc_device.h"
#include "ltc_settings.h"
#include "native_check.h"
#include "nvs_store.h"
#include "settings_file.h"

static const char *TAG = "ltc_main";

[[noreturn]] static void halt() {
  for (;;) vTaskDelay(pdMS_TO_TICKS(1000));
}

extern "C" void app_main(void) {
  using namespace ltc_params;

  static NvsStore store;
  if (!store.begin()) {
    ESP_LOGE(TAG, "NVS init failed, stopping");
    halt();
  }

  // 1. built-in defaults
  static Settings base;
  const char *e = settings_from_kconfig(&base);
  if (e != nullptr) {
    ESP_LOGE(TAG, "Kconfig value invalid: %s (fix it in menuconfig), stopping", e);
    halt();
  }

  // 2. settings file on top of the defaults; any problem ignores the whole file
  static Settings settings;
  settings = base;
  std::string file_status = "none (Kconfig defaults)";
  std::string json;
  esp_err_t ferr = settings_file_read(&json);
  if (ferr == ESP_OK) {
    Settings t = base;
    std::string warn, bad;
    e = from_json(t, json, &warn, &bad);
    if (e == nullptr) {
      if (!warn.empty()) ESP_LOGW(TAG, "settings file: unknown keys ignored: %s", warn.c_str());
      e = finalize(t);
      if (e == nullptr) e = native_check(t);
      if (e != nullptr) bad = "";
    }
    if (e == nullptr) {
      settings = t;
      file_status = "loaded from NVS";
    } else {
      ESP_LOGE(TAG, "settings file ignored: %s%s%s%s", e, bad.empty() ? "" : " (key \"", bad.c_str(),
               bad.empty() ? "" : "\")");
      ESP_LOGE(TAG, "booting with the Kconfig defaults; fix it with the console (set / save) or reset");
      file_status = std::string("ignored at boot: ") + e;
    }
  } else if (ferr != ESP_ERR_NVS_NOT_FOUND) {
    ESP_LOGW(TAG, "settings file not readable (%s), using the Kconfig defaults", esp_err_to_name(ferr));
    file_status = std::string("unreadable: ") + esp_err_to_name(ferr);
  }
  bool from_file = file_status == "loaded from NVS";
  if (!from_file) {
    settings = base;
    e = finalize(settings);
    if (e == nullptr) e = native_check(settings);
    if (e != nullptr) {
      ESP_LOGE(TAG, "Kconfig defaults invalid: %s (fix them in menuconfig), stopping", e);
      halt();
    }
  }

  const Config &cfg = settings.cfg;
  const Board &hw = settings.board;
  ESP_LOGI(TAG, "settings: %s; role=%s source=%s ssid=\"%s\" channel=%u fps=%s start=%s group=\"%s\"",
           from_file ? "file" : "Kconfig defaults", ltc_params::role_name(cfg.role),
           cfg.source == Source::ESPNOW ? "espnow" : "hotspot", cfg.hotspot_ssid.c_str(), (unsigned) cfg.channel,
           fps_name(cfg.rate), settings.start_timecode.c_str(), cfg.sync_group.c_str());
  ESP_LOGI(TAG, "gpio ltc=%d line=%d pps=%d led=%d battery=%d audio=%d click=%d level=%s audio=%s", hw.pin,
           hw.line_pin, hw.pps_pin, hw.led_pin, hw.battery_pin, hw.audio_pin, hw.audio_click_pin,
           level_name(cfg.output_level), audio_name(cfg.audio));

  // 3. the device layer (shared with the ESPHome build); the radio is the device's own
  static ltc_device::LtcDevice dev;
  if (!dev.start(settings.cfg, settings.board, store, nullptr)) {
    ESP_LOGE(TAG, "device start failed, stopping");
    halt();
  }

  // 4. console (failure is not fatal)
  if (!console_start(&dev, settings, settings, file_status)) ESP_LOGW(TAG, "console not available");

  for (;;) {
    dev.loop();
    console_poll(10);  // console requests run here, in the task that calls dev.loop()
  }
}
