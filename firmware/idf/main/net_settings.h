#pragma once
// Network settings of the native firmware: what the ESPHome build gets from its
// `wifi:` and `time:` components (ltc-node.yaml). They are not part of the shared
// parameter table (ltc_settings.h keys equal the ESPHome ltc_gen options), are not
// exported with the settings file, and the password is never printed or logged.
// Independent of ESP-IDF, host-testable (firmware/idf/host_test).
#include <cctype>
#include <string>

struct NetSettings {
  std::string wifi_ssid;      // network to join (usually the phone hotspot); empty = no Wi-Fi station
  std::string wifi_password;  // empty = open network
  std::string timezone;       // POSIX TZ string; empty = UTC (ltc-node.yaml: timezone "")
  bool wifi() const { return !wifi_ssid.empty(); }
};

struct NetParamDef {
  const char *key;
  bool secret;  // shown masked
  const char *help;
  std::string (*get)(const NetSettings &);
  const char *(*set)(NetSettings &, const std::string &);  // nullptr = ok, else the reason
};

// An IANA name ("Europe/Berlin") has a '/' before any digit; a POSIX rule
// ("CET-1CEST,M3.5.0,M10.5.0/3") has its offset digits first.
inline bool net_is_iana_name(const std::string &tz) {
  for (char c : tz) {
    if (isdigit((unsigned char) c)) return false;
    if (c == '/') return true;
  }
  return false;
}

inline const NetParamDef NET_PARAMS[] = {
    {"wifi_ssid", false, "Wi-Fi network to join (the phone hotspot); empty = no Wi-Fi (beacon capture only)",
     [](const NetSettings &n) { return n.wifi_ssid; },
     [](NetSettings &n, const std::string &v) -> const char * {
       if (v.size() > 32) return "wifi_ssid is longer than 32 bytes";
       n.wifi_ssid = v;
       return nullptr;
     }},
    {"wifi_password", true, "Wi-Fi password (8..63 characters); empty = open network",
     [](const NetSettings &n) { return n.wifi_password; },
     [](NetSettings &n, const std::string &v) -> const char * {
       if (!v.empty() && (v.size() < 8 || v.size() > 63)) return "wifi_password must be 8..63 characters (or empty)";
       n.wifi_password = v;
       return nullptr;
     }},
    {"timezone", false, "POSIX TZ string of the system clock (time_of_day uses utc_offset), e.g. CET-1CEST,M3.5.0,M10.5.0/3; empty = UTC",
     [](const NetSettings &n) { return n.timezone; },
     [](NetSettings &n, const std::string &v) -> const char * {
       if (v.size() > 63) return "timezone is longer than 63 characters";
       if (net_is_iana_name(v))
         return "timezone: use a POSIX TZ string (e.g. CET-1CEST,M3.5.0,M10.5.0/3); IANA names are not available natively";
       n.timezone = v;
       return nullptr;
     }},
};

inline const NetParamDef *find_net_param(const std::string &key) {
  for (const auto &p : NET_PARAMS)
    if (key == p.key) return &p;
  return nullptr;
}

// What `show` / `get` print for a value.
inline std::string net_display(const NetParamDef &p, const NetSettings &n) {
  std::string v = p.get(n);
  if (p.secret) return v.empty() ? "(empty)" : "********";
  return v;
}
