#pragma once
// The settings file: one JSON string (ltc_params::to_json) in NVS, namespace "ltc", key "settings".
// nvs_flash_init() must have run (NvsStore::begin()).
#include <string>

#include "esp_err.h"

// ESP_OK, ESP_ERR_NVS_NOT_FOUND (no file) or another NVS error.
esp_err_t settings_file_read(std::string *json);
esp_err_t settings_file_write(const std::string &json);  // writes and commits
esp_err_t settings_file_erase();                          // ESP_OK also when there was none
