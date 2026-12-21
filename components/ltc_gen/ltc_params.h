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
#include <cstring>
#include <string>

#include "ltc_core.h"

namespace ltc_params {

// RECEIVER = receiver (follows the AP / a base), BASE = base (the
// group's clock over ESP-NOW). "receiver" / "base" in settings and UIs;
// "node" / "master" are accepted as older names.
enum class Role : uint8_t { RECEIVER = 0, BASE = 1 };
// Receiver's time source (a base has none: it is the clock, or follows the AP).
//   AP    beacon TSF of the AP
//   AUTO  listens to the AP and to a base in the same window; the AP wins,
//         the base is used when no AP is heard
// The values are stored in flash. Retired values (#56): 1 = "espnow" (now
// AUTO) and 2 = "wifi" (now AP with power_mode always_online); see
// migrate_source().
enum class Source : uint8_t { AP = 0, AUTO = 3 };
constexpr uint8_t SOURCE_RETIRED_ESPNOW = 1;
constexpr uint8_t SOURCE_RETIRED_WIFI = 2;
// Hybrid node (AP source with Wi-Fi): when it is online (HA, OTA, web).
//   HYBRID        online after boot for online_timeout, then low power
//   LOW_POWER     no online phase (only to learn an unknown AP name, or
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
  Role role = Role::RECEIVER;
  Source source = Source::AUTO;  // NODE, first-boot default (#10: auto; ap stays selectable)
  // radio / sync
  std::string ap_ssid;           // "" = learn the one connected to while online
  uint8_t channel = 0;                // 0 = scan for the AP; ESP-NOW: 1..13
  uint32_t initial_window_ms = 12000;
  uint32_t window_ms = 3000;
  uint32_t resync_ms = 600000;        // SYNCED; 0 = calibrate after the first sync, then free-run
  // Temperature compensation is automatic (on when the chip has a temperature
  // sensor) and the learned model is always saved (#56).
  // timecode
  ltc_core::Rate rate = ltc_core::Rate::FPS_30;  // SYNCED
  int64_t start_frames = 0;           // SYNCED (#2): Jam target; timecode at net time 0 (rev 0) / at boot (base)
  int32_t output_offset_us = 0;
  // output
  uint8_t output_level = 0;           // NODE: 0 mic, 1 line
  bool has_line_pin = false;
  bool invert = false;
  // power (hybrid: AP source with Wi-Fi)
  uint32_t online_timeout_ms = 1800000;  // SYNCED
  uint32_t after_change_ms = 120000;    // SYNCED (#2)
  bool usb_keeps_online = true;
  PowerMode power_mode = PowerMode::HYBRID;  // NODE (first-boot default)
  // settings sync (always on; only devices of the same group take part)
  std::string sync_group = "ltc";
  // hybrid: online after boot, but low power after this long if no client
  // (Home Assistant API) connected; 0 = stay online for online_timeout.
  // ESPHome only: the native build has no client and sets it to 0.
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
  if (s == "receiver" || s == "node") *r = Role::RECEIVER;
  else if (s == "base" || s == "master") *r = Role::BASE;
  else return false;
  return true;
}
inline const char *role_name(Role r) { return r == Role::BASE ? "base" : "receiver"; }
// "ap" / "auto". Retired values stay accepted (#56): "espnow" = auto,
// "wifi" = ap with power_mode always_online (*always_online set, if given).
inline bool parse_source(const std::string &s, Source *src, bool *always_online = nullptr) {
  if (always_online != nullptr) *always_online = false;
  if (s == "ap" || s == "hotspot") *src = Source::AP;  // compat-alias: "hotspot" is the old name
  else if (s == "auto" || s == "espnow") *src = Source::AUTO;  // compat-alias: espnow
  else if (s == "wifi") {  // compat-alias: wifi = ap + always_online
    *src = Source::AP;
    if (always_online != nullptr) *always_online = true;
  } else return false;
  return true;
}
inline const char *source_name(Source s) { return s == Source::AUTO ? "auto" : "ap"; }
// A source value read from flash (keys::SOURCE): retired values become their
// replacement. false: not a source value. *always_online: was "wifi".
inline bool migrate_source(uint8_t raw, Source *src, bool *always_online) {
  *always_online = false;
  if (raw == (uint8_t) Source::AP || raw == SOURCE_RETIRED_WIFI) {
    *src = Source::AP;
    *always_online = raw == SOURCE_RETIRED_WIFI;
  } else if (raw == (uint8_t) Source::AUTO || raw == SOURCE_RETIRED_ESPNOW) {
    *src = Source::AUTO;
  } else {
    return false;
  }
  return true;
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

// "HH:MM:SS:FF" (also ';' or '.' before the frames) -> frames at the given
// rate; same rules as __init__.py. nullptr = ok, otherwise the reason.
inline const char *parse_timecode(const char *s, ltc_core::Rate rate, int64_t *frames) {
  static const char *const FORMAT = "timecode must look like HH:MM:SS:FF";
  if (s == nullptr) return FORMAT;
  auto dig = [](char c) { return c >= '0' && c <= '9'; };
  size_t n = strlen(s), i = 0;
  int v[4];
  if (n < 1 || !dig(s[0])) return FORMAT;
  v[0] = s[0] - '0';
  i = 1;
  if (i < n && dig(s[i])) v[0] = v[0] * 10 + (s[i++] - '0');
  for (int k = 1; k < 4; k++) {
    if (i >= n) return FORMAT;
    char sep = s[i];
    bool ok = (k < 3) ? (sep == ':') : (sep == ':' || sep == ';' || sep == '.');
    if (!ok || i + 2 >= n + 0 || !dig(s[i + 1]) || !dig(s[i + 2])) return FORMAT;
    v[k] = (s[i + 1] - '0') * 10 + (s[i + 2] - '0');
    i += 3;
  }
  if (i != n) return FORMAT;
  int h = v[0], m = v[1], sec = v[2], f = v[3];
  if (h > 23 || m > 59 || sec > 59 || f > 29) return "timecode out of range";
  ltc_core::RateInfo ri = ltc_core::rate_info(rate);
  if (f >= (int) ri.nominal) return "start_timecode frame does not exist at this fps";
  if (ri.drop && sec == 0 && f < 2 && m % 10 != 0)
    return "start_timecode uses a label skipped by drop-frame (frames 00/01 of most minutes)";
  int64_t fr = (((int64_t) h * 60 + m) * 60 + sec) * ri.nominal + f;
  if (ri.drop) {
    int64_t total_min = (int64_t) h * 60 + m;
    fr -= 2 * (total_min - total_min / 10);
  }
  *frames = fr;
  return nullptr;
}

// Minutes from a number entity / UI -> ms, clamped to 0..24 h (NaN and negatives -> 0).
constexpr float MAX_MINUTES = 1440.0f;
inline uint32_t minutes_to_ms(float m) {
  if (!(m > 0)) return 0;
  if (m > MAX_MINUTES) m = MAX_MINUTES;
  return (uint32_t) (m * 60000.0f + 0.5f);
}

// Ranges of the numeric settings (#59). The same limits are in the
// parameter table (ltc_settings.h), the YAML schema (__init__.py LIMITS) and,
// for the SYNCED values, ltc_core::settings_valid() for received packets
// (test/check_parity.py checks them against each other).
namespace limits {
constexpr uint32_t INITIAL_WINDOW_MIN_MS = 9000, INITIAL_WINDOW_MAX_MS = 120000;
constexpr uint32_t WINDOW_MIN_MS = 1000, WINDOW_MAX_MS = 60000;
// resync_interval: 0 (never again after the calibration) or MIN..MAX
constexpr uint32_t RESYNC_MIN_MS = ltc_core::MIN_RESYNC_MS, DURATION_MAX_MS = ltc_core::MAX_DURATION_MS;
constexpr int32_t OUTPUT_OFFSET_MAX_US = 100000;
constexpr size_t SSID_MAX = 32, SYNC_GROUP_MAX = 32;
}  // namespace limits

inline bool resync_valid(uint32_t ms) {
  return ms == 0 || (ms >= limits::RESYNC_MIN_MS && ms <= limits::DURATION_MAX_MS);
}

// Rules of the ESPHome schema that do not depend on the rest of the YAML.
// nullptr = valid, otherwise the reason. (Rules about other components, such as
// "source: ap without wifi needs ap_ssid", stay in each build's own configuration layer.)
inline const char *validate(const Config &c) {
  if ((uint8_t) c.role > 1) return "role must be receiver or base";
  if (c.source != Source::AP && c.source != Source::AUTO) return "source must be auto or ap";
  using namespace limits;
  if (c.initial_window_ms < INITIAL_WINDOW_MIN_MS || c.initial_window_ms > INITIAL_WINDOW_MAX_MS)
    return "initial_window must be 9 s .. 2 min";
  if (c.window_ms < WINDOW_MIN_MS || c.window_ms > WINDOW_MAX_MS) return "window must be 1 s .. 1 min";
  if (!resync_valid(c.resync_ms)) return "resync_interval must be 0 or 1 min .. 24 h";
  if (c.online_timeout_ms > DURATION_MAX_MS) return "online_timeout must be at most 24 h";
  if (c.after_change_ms > DURATION_MAX_MS) return "online_after_change must be at most 24 h";
  if (c.online_idle_ms > DURATION_MAX_MS) return "online_idle_timeout must be at most 24 h";
  if (c.log_stats_ms > DURATION_MAX_MS) return "log_stats must be at most 24 h";
  if (c.channel > 13) return "channel must be 1..13 (0 = not set)";
  if (c.ap_ssid.size() > SSID_MAX) return "ap_ssid is longer than 32 bytes";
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
  if (c.output_offset_us < -OUTPUT_OFFSET_MAX_US || c.output_offset_us > OUTPUT_OFFSET_MAX_US)
    return "output_offset_us must be within +-100000";
  if (c.sync_group.empty() || c.sync_group.size() > SYNC_GROUP_MAX) return "sync_group must be 1..32 characters";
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
constexpr const char *AP_SSID = "ltc_gen_ssid";            // char[33] (learned)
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
