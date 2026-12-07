#include "settings_file.h"

#include "nvs.h"

static const char *NS = "ltc";
static const char *KEY = "settings";  // NvsStore keys are 8 hex characters, no clash

esp_err_t settings_file_read(std::string *json) {
  nvs_handle_t h;
  esp_err_t err = nvs_open(NS, NVS_READONLY, &h);
  if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_ERR_NVS_NOT_FOUND;  // namespace never written
  if (err != ESP_OK) return err;
  size_t len = 0;
  err = nvs_get_str(h, KEY, nullptr, &len);
  if (err == ESP_OK) {
    std::string buf(len, '\0');
    err = nvs_get_str(h, KEY, &buf[0], &len);
    if (err == ESP_OK) {
      buf.resize(len > 0 ? len - 1 : 0);  // drop the terminator
      *json = buf;
    }
  }
  nvs_close(h);
  return err;
}

esp_err_t settings_file_write(const std::string &json) {
  nvs_handle_t h;
  esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
  if (err != ESP_OK) return err;
  err = nvs_set_str(h, KEY, json.c_str());
  if (err == ESP_OK) err = nvs_commit(h);
  nvs_close(h);
  return err;
}

esp_err_t settings_file_erase() {
  nvs_handle_t h;
  esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
  if (err != ESP_OK) return err;
  err = nvs_erase_key(h, KEY);
  if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
  if (err == ESP_OK) err = nvs_commit(h);
  nvs_close(h);
  return err;
}
