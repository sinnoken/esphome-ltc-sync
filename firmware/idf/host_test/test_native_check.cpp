// Host test of the native-only rules and the settings-file round trip the firmware relies on.
// Build and run:  g++ -std=c++17 -I../../../components/ltc_gen -I../main test_native_check.cpp -o t && ./t
#include <cstdio>
#include <cstring>

#include "native_check.h"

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
  s.cfg.hotspot_ssid = "Phone";
  return s;
}

int main() {
  Settings s = defaults();
  CHECK(finalize(s) == nullptr);
  CHECK(native_check(s) == nullptr);

  s.cfg.hotspot_ssid.clear();  // hotspot node needs an SSID
  CHECK(native_check(s) != nullptr);
  s.cfg.role = Role::MASTER;   // master does not
  s.cfg.channel = 6;
  CHECK(native_check(s) == nullptr);
  s.cfg.channel = 0;           // but needs a channel
  CHECK(native_check(s) != nullptr);

  s = defaults();
  s.cfg.source = Source::ESPNOW;  // espnow node needs a channel
  CHECK(native_check(s) != nullptr);
  s.cfg.channel = 13;
  CHECK(native_check(s) == nullptr);

  s = defaults();
  s.cfg.source = Source::WIFI;
  CHECK(native_check(s) != nullptr);

  // file round trip: export -> import onto the defaults gives the same settings
  s = defaults();
  CHECK(set_param(s, "hotspot_ssid", "My \"Phone\" \\ 5G") == nullptr);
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
