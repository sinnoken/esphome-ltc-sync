#pragma once
// USB-Serial-JTAG console (esp_console REPL) for the settings file and the running device.
//
// The REPL runs in its own low-priority task. Everything that touches LtcDevice (set_fps,
// snapshot, ...) is posted to a queue and executed by the main loop (console_poll), so the
// device API is only ever called from the task that also calls LtcDevice::loop().
#include <string>

#include "ltc_device.h"
#include "ltc_settings.h"
#include "native_host.h"
#include "net_settings.h"

// running: the settings the device was started with; saved: the effective settings file
// (Kconfig defaults + file); net: the network settings in use (Kconfig defaults + NVS);
// file_status: one line about how the file was handled at boot.
// false: the console could not be started (the device keeps running).
bool console_start(ltc_device::LtcDevice *dev, const NativeHost *host, const ltc_params::Settings &running,
                   const ltc_params::Settings &saved, const NetSettings &net, const std::string &file_status);

// Call from the main loop in place of a delay: waits up to wait_ms for a console request,
// runs every queued request, returns.
void console_poll(uint32_t wait_ms);
