#pragma once
// Rules that only the native firmware has (no Wi-Fi connection, so no learning of the
// hotspot name while online). Run after ltc_params::finalize(). Independent of ESP-IDF,
// host-testable (firmware/idf/host_test).
#include "ltc_settings.h"

// nullptr = ok, otherwise the reason.
inline const char *native_check(const ltc_params::Settings &s) {
  using namespace ltc_params;
  const Config &c = s.cfg;
  if (c.source == Source::WIFI) return "source wifi is not supported by the native firmware (use hotspot or espnow)";
  if (c.role == Role::NODE && c.source == Source::HOTSPOT && c.hotspot_ssid.empty())
    return "source hotspot needs hotspot_ssid (the native firmware cannot learn it while online)";
  if ((c.role == Role::MASTER || c.source == Source::ESPNOW) && (c.channel < 1 || c.channel > 13))
    return "espnow / master needs channel 1..13";
  return nullptr;
}
