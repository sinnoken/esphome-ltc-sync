#pragma once
// ltc_device::Host of the native firmware: the counterpart of EspHomeHost
// (components/ltc_gen/ltc_gen.cpp) built on esp_netif + esp_wifi + esp_netif_sntp,
// standing in for ESPHome's wifi and sntp components.
//
// Without a Wi-Fi network (NetSettings::wifi() false) it is the default Host: the
// device drives the radio itself (beacon capture / ESP-NOW only), as before.
// With one:
//   owns_wifi()      true: the device runs in the same modes as under ESPHome (hybrid
//                    receiver, hosted base, wifi source). begin() creates the Wi-Fi
//                    driver (the device then does not) and starts connecting, like
//                    ESPHome's wifi component at boot.
//   wifi_enable()    station mode, start, connect; reconnects every 2 s while enabled.
//   wifi_disable()   disconnect and stop the radio (ESPHome: WiFiComponent::disable()).
//                    The driver stays initialised: the device starts / stops it itself
//                    for beacon capture and ESP-NOW in low power.
//   wifi_connected() associated and has an IP address (ESPHome: is_connected()).
//   time_valid()     system clock year >= 2019 (ESPHome: ESPTime::is_valid()); set by
//                    SNTP (0/1/2.pool.ntp.org, every 15 min, like ESPHome's sntp).
//   client_connected() always false: there is no Home Assistant API natively.
//   before_deep_sleep() stop reconnecting and disconnect.
// The timezone (POSIX TZ, empty = UTC) is applied in begin() in every case.
#include <atomic>

#include "esp_event.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "ltc_device.h"
#include "net_settings.h"

class NativeHost : public ltc_device::Host {
 public:
  // Call before LtcDevice::start(). false: Wi-Fi could not be set up (logged); the
  // host then behaves as without a network.
  bool begin(const NetSettings &net);

  bool owns_wifi() const override { return owns_; }
  void wifi_enable() override;
  void wifi_disable() override;
  bool wifi_connected() const override { return connected_.load(); }
  bool time_valid() const override;
  bool client_connected() const override { return false; }
  void before_deep_sleep() override;

  bool enabled() const { return enabled_.load(); }  // for the console

 private:
  static void on_event_(void *arg, esp_event_base_t base, int32_t id, void *data);
  static void on_retry_(void *arg);
  void connect_();
  void apply_sta_config_();

  NetSettings net_;
  bool owns_ = false;
  std::atomic<bool> enabled_{false};
  std::atomic<bool> connected_{false};
  esp_netif_t *sta_ = nullptr;
  esp_timer_handle_t retry_timer_ = nullptr;
};
