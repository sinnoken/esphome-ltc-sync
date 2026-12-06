#pragma once
#include "esphome/core/component.h"

namespace esphome {
namespace codec_bench {

class CodecBench : public Component {
 public:
  void set_seconds(int s) { seconds_ = s; }
  void set_ltc_left(bool v) { ltc_left_ = v; }
  void setup() override;
  float get_setup_priority() const override { return setup_priority::LATE; }

 protected:
  static void task_entry_(void *arg);
  void run_();
  int seconds_{3};
  bool ltc_left_{false};
};

}  // namespace codec_bench
}  // namespace esphome
