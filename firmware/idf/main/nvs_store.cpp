#include "nvs_store.h"

#include <cstdio>

#include "esp_log.h"
#include "nvs_flash.h"

static const char *TAG = "ltc_nvs";

// NVS keys are at most 15 characters, ltc_params::keys are longer;
// use the 8-digit hex of fnv1_hash(key) as the key (same hash as the ESPHome preference id).
static void nvs_key(const char *key, char out[9]) {
  snprintf(out, 9, "%08x", (unsigned) ltc_params::fnv1_hash(key));
}

bool NvsStore::begin() {
  esp_err_t err = nvs_flash_init();
  if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    ESP_LOGW(TAG, "NVS needs erase (%s)", esp_err_to_name(err));
    ESP_ERROR_CHECK(nvs_flash_erase());
    err = nvs_flash_init();
  }
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "nvs_flash_init: %s", esp_err_to_name(err));
    return false;
  }
  err = nvs_open("ltc", NVS_READWRITE, &handle_);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "nvs_open: %s", esp_err_to_name(err));
    return false;
  }
  open_ = true;
  return true;
}

bool NvsStore::load(const char *key, void *data, size_t len) {
  if (!open_) return false;
  char k[9];
  nvs_key(key, k);
  size_t size = 0;
  if (nvs_get_blob(handle_, k, nullptr, &size) != ESP_OK || size != len) return false;
  return nvs_get_blob(handle_, k, data, &size) == ESP_OK && size == len;
}

bool NvsStore::save(const char *key, const void *data, size_t len) {
  if (!open_) return false;
  char k[9];
  nvs_key(key, k);
  esp_err_t err = nvs_set_blob(handle_, k, data, len);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "nvs_set_blob %s: %s", key, esp_err_to_name(err));
    return false;
  }
  return true;
}

void NvsStore::flush() {
  if (!open_) return;
  esp_err_t err = nvs_commit(handle_);
  if (err != ESP_OK) ESP_LOGW(TAG, "nvs_commit: %s", esp_err_to_name(err));
}
