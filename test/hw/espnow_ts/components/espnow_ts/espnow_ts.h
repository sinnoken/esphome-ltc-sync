#pragma once
#include "esphome/core/component.h"
#include <esp_now.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

namespace esphome {
namespace espnow_ts {

struct __attribute__((packed)) TsPkt {
  uint32_t magic;
  uint16_t round;
  uint8_t phase;
  uint8_t pad;
  uint32_t seq;
  int64_t prev_req;  // TX esp_timer just before esp_now_send() of seq-1
  int64_t prev_cb;   // TX esp_timer at the send callback of seq-1 (two-step)
};

class EspnowTs : public Component {
 public:
  void set_tx(bool tx) { tx_ = tx; }
  void set_channel(uint8_t c) { channel_ = c; }
  void setup() override;
  void loop() override;
  float get_setup_priority() const override { return setup_priority::LATE; }

 protected:
  static void task_entry_(void *arg);
  void tx_task_();
  static void send_cb_(const esp_now_send_info_t *info, esp_now_send_status_t status);
  static void recv_cb_(const esp_now_recv_info_t *info, const uint8_t *data, int len);

  bool tx_{true};
  uint8_t channel_{1};
};

}  // namespace espnow_ts
}  // namespace esphome
