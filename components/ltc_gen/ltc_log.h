#pragma once
// Logging for the shared device layer: inside an ESPHome build the ESPHome
// macros (logger component, level filter, API log stream); otherwise ESP-IDF's.
// Include before any ESP-IDF header that pulls in esp_log.h.
#if __has_include("esphome/core/log.h")
#include "esphome/core/log.h"
#else
#include <esp_log.h>
#endif
