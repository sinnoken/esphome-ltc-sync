#pragma once
// NVS implementation of ltc_params::Store (namespace "ltc").
#include "nvs.h"
#include "ltc_params.h"

class NvsStore : public ltc_params::Store {
 public:
  // Initialize nvs_flash (erase and retry on NO_FREE_PAGES / NEW_VERSION_FOUND) and open the namespace.
  bool begin();
  bool load(const char *key, void *data, size_t len) override;
  bool save(const char *key, const void *data, size_t len) override;
  void flush() override;

 private:
  nvs_handle_t handle_ = 0;
  bool open_ = false;
};
