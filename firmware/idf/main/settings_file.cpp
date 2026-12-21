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

// ---------------------------------------------------------------------------
// network settings
// ---------------------------------------------------------------------------
static const char *const NET_KEYS[] = {"wifi_ssid", "wifi_pass", "timezone"};

static std::string *net_field(NetSettings *n, int i) {
  return i == 0 ? &n->wifi_ssid : i == 1 ? &n->wifi_password : &n->timezone;
}

esp_err_t net_settings_read(NetSettings *net) {
  nvs_handle_t h;
  esp_err_t err = nvs_open(NS, NVS_READONLY, &h);
  if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;  // namespace never written: defaults
  if (err != ESP_OK) return err;
  NetSettings t = *net;
  for (int i = 0; i < 3 && err == ESP_OK; i++) {
    size_t len = 0;
    err = nvs_get_str(h, NET_KEYS[i], nullptr, &len);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
      err = ESP_OK;
      continue;
    }
    if (err != ESP_OK) break;
    std::string buf(len, '\0');
    err = nvs_get_str(h, NET_KEYS[i], &buf[0], &len);
    if (err == ESP_OK) {
      buf.resize(len > 0 ? len - 1 : 0);
      *net_field(&t, i) = buf;
    }
  }
  nvs_close(h);
  if (err == ESP_OK) *net = t;
  return err;
}

esp_err_t net_settings_write(const NetSettings &net) {
  nvs_handle_t h;
  esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
  if (err != ESP_OK) return err;
  NetSettings n = net;
  for (int i = 0; i < 3 && err == ESP_OK; i++) err = nvs_set_str(h, NET_KEYS[i], net_field(&n, i)->c_str());
  if (err == ESP_OK) err = nvs_commit(h);
  nvs_close(h);
  return err;
}

esp_err_t net_settings_erase() {
  nvs_handle_t h;
  esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
  if (err != ESP_OK) return err;
  for (int i = 0; i < 3 && err == ESP_OK; i++) {
    err = nvs_erase_key(h, NET_KEYS[i]);
    if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
  }
  if (err == ESP_OK) err = nvs_commit(h);
  nvs_close(h);
  return err;
}
