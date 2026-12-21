#pragma once
// The settings file: one JSON string (ltc_params::to_json) in NVS, namespace "ltc", key "settings".
// nvs_flash_init() must have run (NvsStore::begin()).
#include <string>

#include "esp_err.h"
#include "net_settings.h"

// ESP_OK, ESP_ERR_NVS_NOT_FOUND (no file) or another NVS error.
esp_err_t settings_file_read(std::string *json);
esp_err_t settings_file_write(const std::string &json);  // writes and commits
esp_err_t settings_file_erase();                          // ESP_OK also when there was none

// Network settings (net_settings.h): NVS keys "wifi_ssid", "wifi_pass", "timezone" in the same
// namespace, one string each. read: only the keys found replace the values in *net (Kconfig defaults).
esp_err_t net_settings_read(NetSettings *net);
esp_err_t net_settings_write(const NetSettings &net);  // writes and commits
esp_err_t net_settings_erase();                         // ESP_OK also when there were none
