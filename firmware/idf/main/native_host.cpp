#include "native_host.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "esp_sntp.h"
#include "esp_wifi.h"

static const char *TAG = "ltc_wifi";

static const uint32_t RETRY_US = 2000000;          // reconnect 2 s after a failed / lost connection
static const uint32_t SNTP_INTERVAL_MS = 900000;   // ESPHome time: update_interval default 15 min

bool NativeHost::begin(const NetSettings &net) {
  net_ = net;
  // ESPHome sets TZ only when a timezone is given; without one the clock is UTC
  if (!net_.timezone.empty()) setenv("TZ", net_.timezone.c_str(), 1);
  else unsetenv("TZ");
  tzset();
  if (!net_.wifi()) {
    ESP_LOGI(TAG, "no Wi-Fi network configured: own radio only (no online phase, no SNTP)");
    return true;
  }

  esp_err_t err = esp_netif_init();
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "esp_netif_init: %s", esp_err_to_name(err));
    return false;
  }
  err = esp_event_loop_create_default();
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
    ESP_LOGE(TAG, "event loop: %s", esp_err_to_name(err));
    return false;
  }
  sta_ = esp_netif_create_default_wifi_sta();
  if (sta_ == nullptr) {
    ESP_LOGE(TAG, "station netif not created");
    return false;
  }
  // The driver is created once, here; the device layer (own_wifi_ false) only starts / stops it.
  wifi_init_config_t wcfg = WIFI_INIT_CONFIG_DEFAULT();
  wcfg.nvs_enable = 0;  // credentials live in the settings, not in the driver's NVS copy
  err = esp_wifi_init(&wcfg);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "esp_wifi_init: %s", esp_err_to_name(err));
    return false;
  }
  esp_wifi_set_storage(WIFI_STORAGE_RAM);
  esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &NativeHost::on_event_, this, nullptr);
  esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &NativeHost::on_event_, this, nullptr);
  esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_LOST_IP, &NativeHost::on_event_, this, nullptr);
  esp_timer_create_args_t ta = {};
  ta.callback = &NativeHost::on_retry_;
  ta.arg = this;
  ta.name = "wifi_retry";
  if (esp_timer_create(&ta, &retry_timer_) != ESP_OK) retry_timer_ = nullptr;

  // SNTP like ESPHome's sntp component: three pool servers, polled every 15 min. lwIP keeps
  // retrying while there is no network (low power), so time arrives once online again.
  esp_sntp_set_sync_interval(SNTP_INTERVAL_MS);
  esp_sntp_config_t sc =
      ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(3, ESP_SNTP_SERVER_LIST("0.pool.ntp.org", "1.pool.ntp.org", "2.pool.ntp.org"));
  sc.sync_cb = [](struct timeval *) { ESP_LOGI(TAG, "SNTP: time synchronized"); };
  err = esp_netif_sntp_init(&sc);
  if (err != ESP_OK) ESP_LOGW(TAG, "SNTP init: %s (no time of day)", esp_err_to_name(err));

  owns_ = true;
  ESP_LOGI(TAG, "Wi-Fi station configured (%s network); timezone %s", net_.wifi_password.empty() ? "open" : "protected",
           net_.timezone.empty() ? "UTC" : net_.timezone.c_str());
  // ESPHome's wifi component connects at boot; the device switches it off again if it
  // starts in low power (wifi_off_pending_)
  wifi_enable();
  return true;
}

void NativeHost::apply_sta_config_() {
  wifi_config_t wc = {};
  memcpy(wc.sta.ssid, net_.wifi_ssid.data(), std::min(net_.wifi_ssid.size(), sizeof(wc.sta.ssid)));
  memcpy(wc.sta.password, net_.wifi_password.data(), std::min(net_.wifi_password.size(), sizeof(wc.sta.password)));
  // same as ESPHome: open without a password, otherwise at least WPA2; all-channel scan
  wc.sta.threshold.authmode = net_.wifi_password.empty() ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;
  wc.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
  wc.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
  wc.sta.pmf_cfg.capable = true;
  wc.sta.pmf_cfg.required = false;
  esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &wc);
  if (err != ESP_OK) ESP_LOGW(TAG, "esp_wifi_set_config: %s", esp_err_to_name(err));
}

// ESPHome: WiFiComponent::enable() (only from the disabled state) -> station mode, start, connect.
void NativeHost::wifi_enable() {
  if (!owns_ || enabled_.load()) return;
  enabled_ = true;
  ESP_LOGD(TAG, "enabling");
  esp_wifi_set_mode(WIFI_MODE_STA);  // the device may have left the radio in any mode
  apply_sta_config_();
  esp_err_t err = esp_wifi_start();
  if (err != ESP_OK) ESP_LOGW(TAG, "esp_wifi_start: %s", esp_err_to_name(err));
  esp_wifi_set_ps(WIFI_PS_MIN_MODEM);  // ltc-node.yaml: power_save_mode light
  connect_();
}

// ESPHome: WiFiComponent::disable() -> disconnect, radio stopped. The driver stays initialised.
void NativeHost::wifi_disable() {
  if (!owns_ || !enabled_.load()) return;
  ESP_LOGD(TAG, "disabling");
  enabled_ = false;
  if (retry_timer_ != nullptr) esp_timer_stop(retry_timer_);
  esp_wifi_disconnect();
  esp_wifi_stop();
  connected_ = false;
}

bool NativeHost::time_valid() const {
  if (!owns_) return false;  // no SNTP without a network (ESPHome: no time component)
  time_t now = time(nullptr);
  struct tm lt;
  localtime_r(&now, &lt);
  return lt.tm_year + 1900 >= 2019;  // ESPTime::is_valid(); the clock starts at 1970 after power-on
}

void NativeHost::before_deep_sleep() {
  if (!owns_) return;
  enabled_ = false;
  if (retry_timer_ != nullptr) esp_timer_stop(retry_timer_);
  esp_wifi_disconnect();
  connected_ = false;
}

void NativeHost::connect_() {
  if (!enabled_.load()) return;
  esp_err_t err = esp_wifi_connect();
  if (err == ESP_OK || err == ESP_ERR_WIFI_CONN) return;  // connecting (a failure arrives as DISCONNECTED)
  ESP_LOGW(TAG, "esp_wifi_connect: %s", esp_err_to_name(err));
  if (retry_timer_ != nullptr && !esp_timer_is_active(retry_timer_)) esp_timer_start_once(retry_timer_, RETRY_US);
}

void NativeHost::on_retry_(void *arg) { static_cast<NativeHost *>(arg)->connect_(); }

void NativeHost::on_event_(void *arg, esp_event_base_t base, int32_t id, void *data) {
  auto *self = static_cast<NativeHost *>(arg);
  if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
    auto *ev = static_cast<ip_event_got_ip_t *>(data);
    if (self->enabled_.load()) {
      self->connected_ = true;
      ESP_LOGI(TAG, "connected, IP " IPSTR, IP2STR(&ev->ip_info.ip));
    }
    return;
  }
  if (base == IP_EVENT && id == IP_EVENT_STA_LOST_IP) {
    self->connected_ = false;
    return;
  }
  if (base != WIFI_EVENT) return;
  if (id == WIFI_EVENT_STA_DISCONNECTED || id == WIFI_EVENT_STA_STOP) {
    bool was = self->connected_.exchange(false);
    if (id == WIFI_EVENT_STA_DISCONNECTED && self->enabled_.load()) {
      if (was) ESP_LOGW(TAG, "disconnected (reason %d), reconnecting", static_cast<wifi_event_sta_disconnected_t *>(data)->reason);
      if (self->retry_timer_ != nullptr && !esp_timer_is_active(self->retry_timer_))
        esp_timer_start_once(self->retry_timer_, RETRY_US);
    }
  }
}
