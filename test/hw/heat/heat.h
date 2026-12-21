// R4 test helper (docs/dev/test-results/2026-12-06.md R4): gently warm the chip with the radio for R4.
// From start_s to stop_s after boot: transmit 10 ms out of every 100 ms, but
// only while the chip is below min(base + rise_c, cap_c); base = temperature at
// start. The chip temperature comes from the ltc_gen temperature sensor.
#pragma once
#include <cmath>
#include <cstring>
#include <esp_log.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include "esphome/core/log.h"

struct HeatArgs {
  uint32_t start_s, stop_s;
  float rise_c, cap_c;
  float (*temp)();
};

static void heat_task(void *arg) {
  HeatArgs *a = (HeatArgs *) arg;
  static uint8_t frame[24 + 1000];
  memset(frame, 0, sizeof(frame));
  frame[0] = 0x08;  // data frame, no QoS
  memset(frame + 4, 0xff, 6);
  const uint8_t src[6] = {0x02, 0x48, 0x45, 0x41, 0x54, 0x01};
  memcpy(frame + 10, src, 6);
  memset(frame + 16, 0xff, 6);
  while (esp_timer_get_time() < (int64_t) a->start_s * 1000000) vTaskDelay(pdMS_TO_TICKS(500));
  float base = a->temp();
  if (std::isnan(base)) base = 40;
  float limit = std::fmin(base + a->rise_c, a->cap_c);
  ESP_LOGI("heat", "HEAT on: base %.1f C, limit %.1f C, 10 ms of every 100 ms", base, limit);
  esp_log_level_set("wifi", ESP_LOG_NONE);
  uint32_t bursts = 0, held = 0;
  bool hot = false;
  while (esp_timer_get_time() < (int64_t) a->stop_s * 1000000) {
    float t = a->temp();
    if (!std::isnan(t)) {
      if (t >= limit) hot = true;
      else if (t <= limit - 2) hot = false;
    }
    if (t >= a->cap_c) hot = true;  // hard cap
    if (!hot) {
      // ltc_gen stops Wi-Fi between its sync windows; start it for the burst
      esp_wifi_start();
      int64_t end = esp_timer_get_time() + 10000;
      while (esp_timer_get_time() < end) {
        if (esp_wifi_80211_tx(WIFI_IF_STA, frame, sizeof(frame), true) != ESP_OK) vTaskDelay(1);
      }
      bursts++;
    } else {
      held++;
    }
    vTaskDelay(pdMS_TO_TICKS(90));
  }
  esp_wifi_stop();
  esp_log_level_set("wifi", ESP_LOG_WARN);
  ESP_LOGI("heat", "HEAT off (bursts %u, held at limit %u)", (unsigned) bursts, (unsigned) held);
  vTaskDelete(nullptr);
}

static void heat_start(uint32_t start_s, uint32_t stop_s, float rise_c, float cap_c, float (*temp)()) {
  static HeatArgs a;
  a = {start_s, stop_s, rise_c, cap_c, temp};
  xTaskCreate(heat_task, "heat", 3072, &a, 1, nullptr);
}
