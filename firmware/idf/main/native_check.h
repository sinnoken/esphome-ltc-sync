#pragma once
// Rules that only the native firmware has. With a Wi-Fi network configured (wifi_ssid,
// see net_settings.h) the native build behaves like the ESPHome build (hotspot name
// learned while online, base follows the AP's channel, wifi source); without one the
// device only runs its own radio, so the hotspot name / channel must be given.
// Run after ltc_params::finalize(). Independent of ESP-IDF, host-testable (firmware/idf/host_test).
#include "ltc_settings.h"

// wifi: a Wi-Fi network is configured (NetSettings::wifi()). nullptr = ok, otherwise the reason.
inline const char *native_check(const ltc_params::Settings &s, bool wifi) {
  using namespace ltc_params;
  const Config &c = s.cfg;
  if (wifi) return nullptr;
  if (c.source == Source::WIFI) return "source wifi needs a Wi-Fi network (set wifi_ssid)";
  if (c.role == Role::NODE && c.source == Source::HOTSPOT && c.hotspot_ssid.empty())
    return "source hotspot needs hotspot_ssid (or set wifi_ssid so it is learned while online)";
  if ((c.role == Role::MASTER || c.source == Source::ESPNOW) && (c.channel < 1 || c.channel > 13))
    return "espnow / master without Wi-Fi needs channel 1..13";
  return nullptr;
}
