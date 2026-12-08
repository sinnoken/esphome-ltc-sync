#pragma once
#include "esphome/core/component.h"
#include <esp_now.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

namespace esphome {
namespace espnow_bench {

struct __attribute__((packed)) Pkt {
  uint32_t magic;
  uint16_t round;
  uint8_t case_id;
  uint8_t rate_idx;
  uint16_t size;
  uint16_t pps;  // 0 = flood
  uint32_t seq;
  int8_t txp;    // TX power limit in dBm for this case, 0 = default
};

class EspnowBench : public Component {
 public:
  void set_tx(bool tx) { tx_ = tx; }
  void set_channel(uint8_t c) { channel_ = c; }
  void set_suite(uint8_t s) { suite_ = s; }
  void setup() override;
  void loop() override;
  float get_setup_priority() const override { return setup_priority::LATE; }

 protected:
  static void task_entry_(void *arg);
  void tx_task_();
  static void send_cb_(const esp_now_send_info_t *info, esp_now_send_status_t status);
  static void recv_cb_(const esp_now_recv_info_t *info, const uint8_t *data, int len);
  void flush_rx_();

  bool tx_{true};
  uint8_t channel_{1};
  uint8_t suite_{0};  // 0 base (R2), 1 phy (R2b rate sweep), 2 sat (R2b TX power sweep)
};

}  // namespace espnow_bench
}  // namespace esphome
