#pragma once

#include "ltc_log.h"  // first: ESPHome's log macros when built inside ESPHome
#include "ltc_device.h"

#include <cinttypes>
#include <cstring>
#include <new>
#include <sys/time.h>
#include <time.h>

#include <driver/gpio.h>
#include <esp_sleep.h>
#include <esp_adc/adc_cali_scheme.h>
#include <esp_event.h>
#include <esp_mac.h>
#include <esp_netif.h>
#include <esp_wifi.h>

#if SOC_USB_SERIAL_JTAG_SUPPORTED
#include <driver/usb_serial_jtag.h>
#endif

namespace ltc_device {

static const char *const TAG = "ltc_gen";
static const uint8_t BROADCAST[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
static const uint32_t AUDIO_RESYNC_MS = 10000;    // receiver with audio: radio stays on, a window every 10 s

using ltc_core::Rate;

}  // namespace ltc_device
