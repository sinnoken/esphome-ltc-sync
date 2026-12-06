#pragma once
#include "esphome/core/component.h"
#include <esp_now.h>
#include <esp_wifi.h>

namespace esphome {
namespace espnow_proto {

struct __attribute__((packed)) ProtoPkt {
  uint32_t magic;
  uint16_t round;
  uint8_t case_id;
  uint8_t copy;       // 0 = first transmission, 1 = blind repeat
  uint32_t seq;       // packet number = newest audio packet index in it
  uint8_t nframes;    // audio packets carried: 1 + number of redundant ones
  uint8_t off[2];     // redundant packets: seq - off[i] (0 = unused)
  uint8_t pad;
  int64_t prev_req;   // TX esp_timer before sending copy 0 of seq-1
  int64_t prev_cb;    // TX esp_timer at the send callback of copy 0 of seq-1 (two-step)
};

class EspnowProto : public Component {
 public:
  void set_tx(bool tx) { tx_ = tx; }
  void set_channel(uint8_t c) { channel_ = c; }
  void set_suite(int s) { suite_ = s; }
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
  int suite_{3};
};

}  // namespace espnow_proto
}  // namespace esphome
