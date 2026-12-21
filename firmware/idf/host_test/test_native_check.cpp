// Host test of the native-only rules and the settings-file round trip the firmware relies on.
// Build and run:  g++ -std=c++17 -I../../../components/ltc_gen -I../main test_native_check.cpp -o t && ./t
#include <cstdio>
#include <cstring>

#include "native_check.h"
#include "net_settings.h"

static int fails = 0;
#define CHECK(c)                                                  \
  do {                                                            \
    if (!(c)) {                                                   \
      printf("FAIL line %d: %s\n", __LINE__, #c);                 \
      fails++;                                                    \
    }                                                             \
  } while (0)

using namespace ltc_params;

static Settings defaults() {
  Settings s;
  s.board.pin = 5;
  s.board.line_pin = 6;
  s.board.led_pin = 20;
  s.board.battery_pin = 3;
  s.cfg.ap_ssid = "Phone";
  return s;
}

int main() {
  Settings s = defaults();
  CHECK(finalize(s) == nullptr);
  CHECK(native_check(s, false) == nullptr);

  s.cfg.source = Source::AP;  // the default is auto (#10)
  s.cfg.ap_ssid.clear();      // an ap receiver needs an SSID
  CHECK(native_check(s, false) != nullptr);
  s.cfg.role = Role::BASE;   // base does not
  s.cfg.channel = 6;
  CHECK(native_check(s, false) == nullptr);
  s.cfg.channel = 0;           // but needs a channel
  CHECK(native_check(s, false) != nullptr);

  s = defaults();
  s.cfg.source = Source::AUTO;  // auto node: AP name or not, no channel needed
  CHECK(native_check(s, false) == nullptr);
  s.cfg.ap_ssid.clear();
  CHECK(native_check(s, false) == nullptr);

  // retired source values (#56): espnow = auto, wifi = ap + always_online
  s = defaults();
  CHECK(set_param(s, "source", "espnow") == nullptr && s.cfg.source == Source::AUTO);
  CHECK(set_param(s, "source", "wifi") == nullptr && s.cfg.source == Source::AP &&
        s.cfg.power_mode == PowerMode::ALWAYS_ONLINE);
  CHECK(native_check(s, false) == nullptr);  // an AP name is set

  // with Wi-Fi: AP name learned while online, base / espnow follow the AP's channel
  s = defaults();
  s.cfg.ap_ssid.clear();
  CHECK(native_check(s, true) == nullptr);
  s.cfg.role = Role::BASE;
  CHECK(native_check(s, true) == nullptr);

  // network settings
  NetSettings n;
  CHECK(!n.wifi());
  CHECK(find_net_param("wifi_ssid")->set(n, "Phone") == nullptr && n.wifi());
  CHECK(find_net_param("wifi_password")->set(n, "short") != nullptr);
  CHECK(find_net_param("wifi_password")->set(n, "") == nullptr);
  CHECK(net_display(*find_net_param("wifi_password"), n) == "(empty)");
  CHECK(find_net_param("wifi_password")->set(n, "secret123") == nullptr);
  CHECK(net_display(*find_net_param("wifi_password"), n) == "********");
  CHECK(find_net_param("timezone")->set(n, "Europe/Berlin") != nullptr);
  CHECK(find_net_param("timezone")->set(n, "CET-1CEST,M3.5.0,M10.5.0/3") == nullptr);
  CHECK(find_net_param("timezone")->set(n, "CST-8") == nullptr);
  CHECK(find_net_param("timezone")->set(n, "") == nullptr);
  CHECK(find_net_param("wifi_ssid")->set(n, std::string(33, 'x')) != nullptr);
  CHECK(find_param("wifi_ssid") == nullptr);  // not in the shared table (not exported)

  // file round trip: export -> import onto the defaults gives the same settings
  s = defaults();
  CHECK(set_param(s, "ap_ssid", "My \"Phone\" \\ 5G") == nullptr);
  CHECK(set_param(s, "fps", "29.97df") == nullptr);
  CHECK(set_param(s, "start_timecode", "10:00:00:02") == nullptr);
  CHECK(finalize(s) == nullptr);
  Settings t = defaults();
  std::string warn, bad;
  CHECK(from_json(t, to_json(s), &warn, &bad) == nullptr);
  CHECK(finalize(t) == nullptr);
  CHECK(to_json(t) == to_json(s));
  CHECK(from_json(t, to_json(s, true), &warn, &bad) == nullptr);

  // bad value names its key; unknown key is only a warning
  t = defaults();
  CHECK(from_json(t, "{\"channel\": 99}", &warn, &bad) != nullptr && bad == "channel");
  warn.clear();
  CHECK(from_json(t, "{\"nope\": 1, \"channel\": 3}", &warn, &bad) == nullptr && warn == "nope" && t.cfg.channel == 3);

  printf(fails ? "FAILED\n" : "ok\n");
  return fails != 0;
}
