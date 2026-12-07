// 原生 ESP-IDF 版 LTC node 的入口。
// 設定來自 Kconfig（idf.py menuconfig → "LTC node"），共用核心在 components/ltc_gen。
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "config.h"
#include "esp_log.h"
#include "ltc_device.h"
#include "ltc_params.h"
#include "nvs_store.h"

static const char *TAG = "ltc_main";

[[noreturn]] static void halt() {
  for (;;) vTaskDelay(pdMS_TO_TICKS(1000));
}

extern "C" void app_main(void) {
  static NvsStore store;
  if (!store.begin()) {
    ESP_LOGE(TAG, "NVS init failed, stopping");
    halt();
  }

  static ltc_params::Config cfg;
  if (!load_config_from_kconfig(&cfg)) {
    ESP_LOGE(TAG, "configuration error, stopping (fix it in menuconfig)");
    halt();
  }
  static Hardware hw = load_hardware_from_kconfig();

  ESP_LOGI(TAG, "role=%s source=%s ssid=\"%s\" channel=%u fps=%s start_frames=%lld",
           cfg.role == ltc_params::Role::MASTER ? "master" : "node",
           cfg.source == ltc_params::Source::ESPNOW ? "espnow" : "hotspot", cfg.hotspot_ssid.c_str(),
           (unsigned) cfg.channel, ltc_params::fps_name(cfg.rate), (long long) cfg.start_frames);
  ESP_LOGI(TAG, "windows initial=%u ms regular=%u ms resync=%u ms temp_comp=%d persist=%d offset=%d us",
           (unsigned) cfg.initial_window_ms, (unsigned) cfg.window_ms, (unsigned) cfg.resync_ms,
           (int) cfg.temperature_compensation, (int) cfg.persist_model, (int) cfg.output_offset_us);
  ESP_LOGI(TAG, "settings_sync=%d group=\"%s\" (id %08x) log_stats=%u ms",
           (int) cfg.settings_sync, cfg.sync_group.c_str(),
           (unsigned) ltc_params::fnv1_hash(cfg.sync_group), (unsigned) cfg.log_stats_ms);
  ESP_LOGI(TAG, "gpio ltc=%d line=%d pps=%d invert=%d level=%s", hw.ltc_gpio, hw.line_gpio, hw.pps_gpio,
           (int) cfg.invert, ltc_params::level_name(cfg.output_level));

  // 裝置層（與 ESPHome 版共用 components/ltc_gen/ltc_device.cpp）。
  // Host 用預設值：無線電由裝置自己管（沒有 Home Assistant / 上線模式）。
  static ltc_device::LtcDevice dev;
  if (!dev.start(cfg, hw, store, nullptr)) {
    ESP_LOGE(TAG, "device start failed, stopping");
    halt();
  }
  for (;;) {
    dev.loop();
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}
