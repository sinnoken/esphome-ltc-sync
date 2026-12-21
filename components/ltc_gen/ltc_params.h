#pragma once
// Parameters of an LTC device, independent of ESPHome and ESP-IDF:
// what can be configured, defaults, scope, validation and where it is stored.
//
// The ESPHome component fills a Config from YAML (__init__.py) and stores
// through ESPHome preferences; a native ESP-IDF build can fill the same Config
// from Kconfig / its own UI and implement Store on NVS. Host-testable.
//
// Scopes:
//   BUILD  - fixed in the build (YAML / Kconfig); first-boot default at most
//   SYNCED - changed on one device, the whole sync group follows (SettingsPacket)
//   NODE   - per device, saved in flash, never synced
//   BOARD  - wiring (GPIO numbers)
// The full parameter table (types, text / JSON form) is in ltc_settings.h.
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

#include "ltc_core.h"

namespace ltc_params {

// NODE = receiver (follows the hotspot / a base), MASTER = base (the
// group's clock over ESP-NOW). "receiver" / "base" in settings and UIs;
// "node" / "master" are accepted as older names.
enum class Role : uint8_t { NODE = 0, MASTER = 1 };
// AUTO (receiver): listens to the hotspot and to a base in the same window;
// the hotspot wins, the base is used when no hotspot is heard.
enum class Source : uint8_t { HOTSPOT = 0, ESPNOW = 1, WIFI = 2, AUTO = 3 };
// Hybrid node (hotspot source with Wi-Fi): when it is online (HA, OTA, web).
//   HYBRID        online after boot for online_timeout, then low power
//   LOW_POWER     no online phase (only to learn an unknown hotspot name, or
//                 while USB / charging / OTA hold it online)
//   ALWAYS_ONLINE never low power (keeps a phone hotspot awake; ~2x power)
enum class PowerMode : uint8_t { HYBRID = 0, LOW_POWER = 1, ALWAYS_ONLINE = 2 };
// Locked LED: always on while locked (~4 mA), or a short blink every 2 s.
enum class LedMode : uint8_t { STEADY = 0, BLINK = 1 };
// Audio reference track (docs/dev/audio-reference.md), per node, applied at boot.
// One option for both roles: on a base ON = send (test signal for now), on a
// receiver ON = receive and play on audio_pin. Independent of the LTC output.
enum class Audio : uint8_t { OFF = 0, ON = 1 };
// BOARD: wiring (GPIO numbers); a build / settings-file value like BUILD.
enum class Scope : uint8_t { BUILD, SYNCED, NODE, BOARD };

struct Config {
  // what this device is
  Role role = Role::NODE;
  Source source = Source::HOTSPOT;
  // radio / sync
  std::string hotspot_ssid;           // "" = learn the one connected to while online
  uint8_t channel = 0;                // 0 = scan for the hotspot; ESP-NOW: 1..13
  uint32_t initial_window_ms = 12000;
  uint32_t window_ms = 3000;
  uint32_t resync_ms = 600000;        // SYNCED; 0 = calibrate after the first sync, then free-run
  bool temperature_compensation = true;
  bool persist_model = true;
  // timecode
  ltc_core::Rate rate = ltc_core::Rate::FPS_30;  // SYNCED
  int64_t start_frames = 0;           // timecode at network time 0 (node) / at boot (master)
  int32_t output_offset_us = 0;
  // output
  uint8_t output_level = 0;           // NODE: 0 mic, 1 line
  bool has_line_pin = false;
  bool invert = false;
  // power (hybrid: hotspot source with Wi-Fi)
  uint32_t online_timeout_ms = 1800000;  // SYNCED
  uint32_t after_change_ms = 120000;
  bool usb_keeps_online = true;
  PowerMode power_mode = PowerMode::HYBRID;  // NODE (first-boot default)
  // settings sync
  bool settings_sync = true;
  std::string sync_group = "ltc";
  // hybrid: online after boot, but low power after this long if no client
  // (Home Assistant API) connected; 0 = stay online for online_timeout
  uint32_t online_idle_ms = 300000;
  // timecode = time of day: an online receiver (or a base) with a valid clock
  // (SNTP / HA) sets the group's origin to it (re-anchored when off by > 2
  // frames). SYNCED (first-boot default), like the UTC offset below.
  bool time_of_day = false;
  int16_t utc_offset_min = 480;  // SYNCED: time of day = UTC + this (+08:00); no DST
  // board features
  LedMode led_mode = LedMode::BLINK;
  float low_battery_warning_v = 3.5f;  // 0 = off
  float low_battery_cutoff_v = 3.3f;   // below this: stop LTC, deep sleep; 0 = off
  // audio reference track: base sends, receiver plays (NODE, applied at boot)
  Audio audio = Audio::OFF;
  // diagnostics
  uint32_t log_stats_ms = 0;
};

// Wiring. -1 = not connected.
struct Board {
  int pin = -1;        // LTC output, mic-level resistor tap (required)
  int line_pin = -1;   // line-level resistor tap
  int pps_pin = -1;    // pulse at every second boundary
  int led_pin = -1;    // "locked" LED (on = locked)
  int battery_pin = -1;  // ADC input for the battery voltage
  float battery_divider = 2.0f;  // battery voltage = ADC voltage x divider
  int audio_pin = -1;        // audio reference track: I2S PDM output (receiver)
  int audio_click_pin = -1;  // test: 1 ms pulse when the click sample is played (receiver)
};

// FNV-1 32-bit, identical to ESPHome's fnv1_hash(): sync group ids and
// preference keys must match between an ESPHome and a native build.
inline uint32_t fnv1_hash(const char *s) {
  uint32_t h = 2166136261UL;
  while (s != nullptr && *s) {
    h *= 16777619UL;
    h ^= (uint8_t) *s++;
  }
  return h;
}
inline uint32_t fnv1_hash(const std::string &s) { return fnv1_hash(s.c_str()); }

// Default resync interval when none is configured: wifi keeps the radio on anyway.
inline uint32_t default_resync_ms(Source s) { return s == Source::WIFI ? 60000 : 600000; }

// --- names used by YAML, lambdas and a future UI ---
inline bool parse_fps(const std::string &s, ltc_core::Rate *out) {
  using ltc_core::Rate;
  if (s == "24") *out = Rate::FPS_24;
  else if (s == "25") *out = Rate::FPS_25;
  else if (s == "29.97df" || s == "29.97") *out = Rate::FPS_2997_DF;
  else if (s == "30") *out = Rate::FPS_30;
  else return false;
  return true;
}
inline const char *fps_name(ltc_core::Rate r) {
  switch (r) {
    case ltc_core::Rate::FPS_24: return "24";
    case ltc_core::Rate::FPS_25: return "25";
    case ltc_core::Rate::FPS_2997_DF: return "29.97df";
    default: return "30";
  }
}
// 0 mic, 1 line; -1 unknown
inline int parse_level(const std::string &s) { return s == "mic" ? 0 : s == "line" ? 1 : -1; }
inline const char *level_name(uint8_t l) { return l == 1 ? "line" : "mic"; }
inline bool parse_role(const std::string &s, Role *r) {
  if (s == "receiver" || s == "node") *r = Role::NODE;
  else if (s == "base" || s == "master") *r = Role::MASTER;
  else return false;
  return true;
}
inline const char *role_name(Role r) { return r == Role::MASTER ? "base" : "receiver"; }
inline bool parse_source(const std::string &s, Source *src) {
  if (s == "hotspot") *src = Source::HOTSPOT;
  else if (s == "espnow") *src = Source::ESPNOW;
  else if (s == "wifi") *src = Source::WIFI;
  else if (s == "auto") *src = Source::AUTO;
  else return false;
  return true;
}
inline const char *source_name(Source s) {
  return s == Source::ESPNOW ? "espnow" : s == Source::WIFI ? "wifi" : s == Source::AUTO ? "auto" : "hotspot";
}
inline bool parse_power_mode(const std::string &s, PowerMode *m) {
  if (s == "hybrid") *m = PowerMode::HYBRID;
  else if (s == "low_power") *m = PowerMode::LOW_POWER;
  else if (s == "always_online") *m = PowerMode::ALWAYS_ONLINE;
  else return false;
  return true;
}
inline const char *power_mode_name(PowerMode m) {
  return m == PowerMode::LOW_POWER ? "low_power" : m == PowerMode::ALWAYS_ONLINE ? "always_online" : "hybrid";
}

// "off" / "on"; "receive" and "send" are accepted for "on" (what it does
// depends on the role)
inline bool parse_audio(const std::string &s, Audio *a) {
  if (s == "off" || s == "false") *a = Audio::OFF;
  else if (s == "on" || s == "true" || s == "receive" || s == "send") *a = Audio::ON;
  else return false;
  return true;
}
inline const char *audio_name(Audio a) { return a == Audio::ON ? "on" : "off"; }

// UTC offset "+08:00" / "-03:30" / "+05:45" (also "+8", "-3:30", "08:00"):
// a whole number of 15 minutes within -12:00 .. +14:00.
inline bool parse_utc_offset(const std::string &s, int *minutes) {
  size_t i = 0, n = s.size();
  int sign = 1;
  if (i < n && (s[i] == '+' || s[i] == '-')) sign = s[i++] == '-' ? -1 : 1;
  int h = 0, m = 0, d = 0;
  while (i < n && s[i] >= '0' && s[i] <= '9' && d < 2) h = h * 10 + (s[i++] - '0'), d++;
  if (d == 0) return false;
  if (i < n) {
    if (s[i] != ':' || i + 3 != n || s[i + 1] < '0' || s[i + 1] > '9' || s[i + 2] < '0' || s[i + 2] > '9')
      return false;
    m = (s[i + 1] - '0') * 10 + (s[i + 2] - '0');
    if (m > 59) return false;
  }
  int v = sign * (h * 60 + m);
  if (v % 15 != 0 || !ltc_core::utc_offset_valid(v)) return false;
  *minutes = v;
  return true;
}
inline std::string utc_offset_name(int minutes) {
  char b[8];
  int a = minutes < 0 ? -minutes : minutes;
  snprintf(b, sizeof b, "%c%02d:%02d", minutes < 0 ? '-' : '+', (a / 60) % 100, a % 60);
  return b;
}

// Minutes from a number entity / UI -> ms, clamped to 0..24 h (NaN and negatives -> 0).
constexpr float MAX_MINUTES = 1440.0f;
inline uint32_t minutes_to_ms(float m) {
  if (!(m > 0)) return 0;
  if (m > MAX_MINUTES) m = MAX_MINUTES;
  return (uint32_t) (m * 60000.0f + 0.5f);
}

// Rules of the ESPHome schema that do not depend on the rest of the YAML.
// nullptr = valid, otherwise the reason. (Rules about other components, such as
// "source: wifi needs wifi:", stay in each build's own configuration layer.)
inline const char *validate(const Config &c) {
  if ((uint8_t) c.role > 1) return "role must be node or master";
  if ((uint8_t) c.source > 3) return "source must be auto, hotspot, espnow or wifi";
  if (c.initial_window_ms < 9000) return "initial_window must be at least 9 s";
  if (c.window_ms < 1000) return "window must be at least 1 s";
  if (c.channel > 13) return "channel must be 1..13 (0 = not set)";
  if (c.hotspot_ssid.size() > 32) return "hotspot_ssid is longer than 32 bytes";
  if (c.output_level > 1) return "output_level must be mic or line";
  if ((uint8_t) c.power_mode > 2) return "power_mode must be hybrid, low_power or always_online";
  if ((uint8_t) c.led_mode > 1) return "led_mode must be steady or blink";
  if ((uint8_t) c.audio > 1) return "audio must be off or on";
  auto volt_ok = [](float v) { return v == 0.0f || (v >= 2.5f && v <= 4.5f); };
  if (!volt_ok(c.low_battery_warning_v) || !volt_ok(c.low_battery_cutoff_v))
    return "low battery voltages must be 0 (off) or 2.5..4.5 V";
  if (c.low_battery_cutoff_v > 0 && c.low_battery_warning_v > 0 && c.low_battery_warning_v < c.low_battery_cutoff_v)
    return "low_battery_warning must be at least low_battery_cutoff";
  if (c.output_level == 1 && !c.has_line_pin) return "output_level: line needs line_pin";
  if ((uint8_t) c.rate > 3) return "fps must be 24, 25, 29.97df or 30";
  if (c.start_frames < 0 || (uint64_t) c.start_frames >= ltc_core::frames_per_day(c.rate))
    return "start_timecode out of range";
  if (c.output_offset_us < -100000 || c.output_offset_us > 100000) return "output_offset_us must be within +-100000";
  if (c.sync_group.empty()) return "sync_group must not be empty";
  if (!ltc_core::utc_offset_valid(c.utc_offset_min) || c.utc_offset_min % 15 != 0)
    return "utc_offset must be -12:00 .. +14:00 in steps of 15 minutes";
  return nullptr;
}

// Storage keys (ESPHome hashes them into preference ids; NVS can use them as is).
namespace keys {
constexpr const char *SETTINGS = "ltc_gen_settings";            // ltc_core::SettingsPacket (SYNCED)
constexpr const char *OUTPUT_LEVEL = "ltc_gen_level";           // uint8_t (NODE)
constexpr const char *POWER_MODE = "ltc_gen_power_mode";        // uint8_t PowerMode (NODE)
constexpr const char *ROLE = "ltc_gen_role";                    // uint8_t Role (NODE, applied at boot)
constexpr const char *SOURCE = "ltc_gen_source";                // uint8_t Source (NODE, applied at boot)
constexpr const char *ALWAYS_ONLINE = "ltc_gen_always_online";  // uint8_t, before power_mode: read once to migrate
constexpr const char *HOTSPOT_SSID = "ltc_gen_ssid";            // char[33] (learned)
constexpr const char *TEMP_MODEL = "ltc_gen_temp_model";        // temperature model (learned)
constexpr const char *AUDIO = "ltc_gen_audio";                  // uint8_t Audio (NODE, applied at boot)
}  // namespace keys

// Stored records. Layout is part of the flash format: change the magic when it changes.
constexpr uint32_t TEMP_MODEL_MAGIC = 0x4C54434E;  // "LTCN": v2 with the learned range
struct TempModelRecord {
  uint32_t magic;
  double c0, c1, c2;
  double lo, hi;  // temperature range the slope terms were learned over
};
struct SsidRecord {
  char ssid[33];
};

// Where NODE / SYNCED / learned values live.
class Store {
 public:
  virtual ~Store() = default;
  virtual bool load(const char *key, void *data, size_t len) = 0;
  virtual bool save(const char *key, const void *data, size_t len) = 0;
  virtual void flush() = 0;  // write now (a power switch has no shutdown hook)
  template<typename T> bool load(const char *key, T *v) { return load(key, v, sizeof(T)); }
  template<typename T> bool save(const char *key, const T &v) { return save(key, &v, sizeof(T)); }
};

}  // namespace ltc_params
