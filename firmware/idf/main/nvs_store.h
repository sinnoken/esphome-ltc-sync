#pragma once
// ltc_params::Store 的 NVS 實作（namespace "ltc"）。
#include "nvs.h"
#include "ltc_params.h"

class NvsStore : public ltc_params::Store {
 public:
  // 初始化 nvs_flash（NO_FREE_PAGES / NEW_VERSION_FOUND 時清除重試）並開啟 namespace。
  bool begin();
  bool load(const char *key, void *data, size_t len) override;
  bool save(const char *key, const void *data, size_t len) override;
  void flush() override;

 private:
  nvs_handle_t handle_ = 0;
  bool open_ = false;
};
