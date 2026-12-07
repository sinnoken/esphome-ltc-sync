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
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>

#include "ltc_core.h"

namespace ltc_params {

enum class Role : uint8_t { NODE = 0, MASTER = 1 };
enum class Source : uint8_t { HOTSPOT = 0, ESPNOW = 1, WIFI = 2 };
enum class Scope : uint8_t { BUILD, SYNCED, NODE };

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
  bool always_online = false;         // NODE (first-boot default)
  // settings sync
  bool settings_sync = true;
  std::string sync_group = "ltc";
  // diagnostics
  uint32_t log_stats_ms = 0;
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
  if ((uint8_t) c.source > 2) return "source must be hotspot, espnow or wifi";
  if (c.initial_window_ms < 9000) return "initial_window must be at least 9 s";
  if (c.window_ms < 1000) return "window must be at least 1 s";
  if (c.channel > 13) return "channel must be 1..13 (0 = not set)";
  if (c.hotspot_ssid.size() > 32) return "hotspot_ssid is longer than 32 bytes";
  if (c.output_level > 1) return "output_level must be mic or line";
  if (c.output_level == 1 && !c.has_line_pin) return "output_level: line needs line_pin";
  if ((uint8_t) c.rate > 3) return "fps must be 24, 25, 29.97df or 30";
  if (c.start_frames < 0 || (uint64_t) c.start_frames >= ltc_core::frames_per_day(c.rate))
    return "start_timecode out of range";
  if (c.output_offset_us < -100000 || c.output_offset_us > 100000) return "output_offset_us must be within +-100000";
  if (c.sync_group.empty()) return "sync_group must not be empty";
  return nullptr;
}

// Parameter list for a UI or a settings dump (key = YAML option name).
struct ParamInfo {
  const char *key;
  Scope scope;
  const char *help;
};
static const ParamInfo PARAMS[] = {
    {"role", Scope::BUILD, "node or master"},
    {"source", Scope::BUILD, "hotspot, espnow or wifi"},
    {"hotspot_ssid", Scope::BUILD, "phone hotspot name; empty = learned while online"},
    {"channel", Scope::BUILD, "Wi-Fi channel; 0 = scan for the hotspot"},
    {"initial_window", Scope::BUILD, "longest first sync window (>= 9 s)"},
    {"window", Scope::BUILD, "longest regular sync window (>= 1 s)"},
    {"resync_interval", Scope::SYNCED, "time between sync windows in low power; 0 = only at boot"},
    {"temperature_compensation", Scope::BUILD, "use the chip temperature sensor"},
    {"persist_temperature_model", Scope::BUILD, "save the learned temperature curve"},
    {"fps", Scope::SYNCED, "24, 25, 29.97df or 30"},
    {"start_timecode", Scope::BUILD, "timecode at network time 0 (node) or at boot (master)"},
    {"output_offset_us", Scope::BUILD, "constant output delay correction"},
    {"output_level", Scope::NODE, "mic or line"},
    {"invert", Scope::BUILD, "invert the output polarity"},
    {"online_timeout", Scope::SYNCED, "hybrid: online this long after boot"},
    {"online_after_change", Scope::BUILD, "hybrid: low power this long after a change"},
    {"usb_keeps_online", Scope::BUILD, "hybrid: stay online while a USB host is connected"},
    {"always_online", Scope::NODE, "hybrid: never go to low power"},
    {"settings_sync", Scope::BUILD, "take part in settings sync"},
    {"sync_group", Scope::BUILD, "only devices of the same group sync settings"},
    {"log_stats", Scope::BUILD, "status line on the log every N; 0 = off"},
};

// Storage keys (ESPHome hashes them into preference ids; NVS can use them as is).
namespace keys {
constexpr const char *SETTINGS = "ltc_gen_settings";            // ltc_core::SettingsPacket (SYNCED)
constexpr const char *OUTPUT_LEVEL = "ltc_gen_level";           // uint8_t (NODE)
constexpr const char *ALWAYS_ONLINE = "ltc_gen_always_online";  // uint8_t (NODE)
constexpr const char *HOTSPOT_SSID = "ltc_gen_ssid";            // char[33] (learned)
constexpr const char *TEMP_MODEL = "ltc_gen_temp_model";        // temperature model (learned)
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
