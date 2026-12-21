#pragma once
// The settings file: every parameter of an LTC device with its type, range,
// scope and text form, plus a flat JSON format to store / export / import it.
// One table drives validation, the native firmware's settings file and
// console, and later a web page. Key names are the YAML option names of the
// ESPHome component (test/check_params.py keeps the two lists equal).
// Independent of ESPHome and ESP-IDF; host-testable.
//
// Layers on a native device (lowest first):
//   built-in defaults (Kconfig) < settings file < SYNCED values from the group
//   (SettingsPacket) / NODE values the device saved itself (output level,
//   always online). The settings file is what a YAML file is for ESPHome.
#include <cctype>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "ltc_core.h"
#include "ltc_params.h"

namespace ltc_params {

constexpr int SETTINGS_FILE_VERSION = 1;

struct Settings {
  Config cfg;
  Board board;
  std::string start_timecode = "00:00:00:00";  // turned into cfg.start_frames by finalize()
  // the source was given as the retired "wifi" (= ap + always_online); from_json
  // applies always_online after all keys, so a later power_mode does not undo it
  bool source_was_wifi = false;
};

// ---------------------------------------------------------------------------
// text forms
// ---------------------------------------------------------------------------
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

// Durations like ESPHome: "500ms", "3s", "10min", "1h"; a bare "0" is 0.
inline bool parse_duration_ms(const std::string &s, uint32_t *ms) {
  size_t i = 0;
  while (i < s.size() && isdigit((unsigned char) s[i])) i++;
  if (i == 0 || i > 9) return false;
  uint64_t v = strtoull(s.substr(0, i).c_str(), nullptr, 10);
  std::string u = s.substr(i);
  while (!u.empty() && u[0] == ' ') u.erase(0, 1);
  uint64_t mul;
  if (u == "ms") mul = 1;
  else if (u == "s") mul = 1000;
  else if (u == "min") mul = 60000;
  else if (u == "h") mul = 3600000;
  else if (u.empty() && v == 0) mul = 1;
  else return false;
  uint64_t r = v * mul;
  if (r > 0xFFFFFFFFull) return false;
  *ms = (uint32_t) r;
  return true;
}
inline std::string format_duration_ms(uint32_t ms) {
  char b[16];
  if (ms == 0) return "0s";
  if (ms % 3600000 == 0) snprintf(b, sizeof b, "%" PRIu32 "h", ms / 3600000);
  else if (ms % 60000 == 0) snprintf(b, sizeof b, "%" PRIu32 "min", ms / 60000);
  else if (ms % 1000 == 0) snprintf(b, sizeof b, "%" PRIu32 "s", ms / 1000);
  else snprintf(b, sizeof b, "%" PRIu32 "ms", ms);
  return b;
}
inline bool parse_bool(const std::string &s, bool *v) {
  if (s == "true" || s == "on" || s == "yes" || s == "1") *v = true;
  else if (s == "false" || s == "off" || s == "no" || s == "0") *v = false;
  else return false;
  return true;
}
inline bool parse_int(const std::string &s, int64_t lo, int64_t hi, int64_t *v) {
  if (s.empty()) return false;
  char *end = nullptr;
  long long x = strtoll(s.c_str(), &end, 10);
  if (end == s.c_str() || *end != 0 || x < lo || x > hi) return false;
  *v = x;
  return true;
}
inline std::string num(int64_t v) { return std::to_string((long long) v); }

// ---------------------------------------------------------------------------
// parameter table
// ---------------------------------------------------------------------------
enum class Kind : uint8_t { BOOL, INT, FLOAT, TEXT, CHOICE, DURATION, TIMECODE };

struct ParamDef {
  const char *key;
  Scope scope;
  Kind kind;
  const char *choices;  // CHOICE: "a|b|c"
  int64_t min, max;     // INT (value), DURATION (ms)
  bool live;            // a running device can apply it without a restart
  const char *help;
  std::string (*get)(const Settings &);
  const char *(*set)(Settings &, const std::string &);  // nullptr = ok, else the reason
};

#define LTC_P_GET(expr) [](const Settings &s) -> std::string { return expr; }
#define LTC_P_SET(body) [](Settings &s, const std::string &v) -> const char * { body }

inline const ParamDef PARAMS[] = {
    {"role", Scope::NODE, Kind::CHOICE, "receiver|base", 0, 0, false,
     "receiver: follows the time source; base: the group's clock over ESP-NOW (node / master accepted)",
     LTC_P_GET(role_name(s.cfg.role)),
     LTC_P_SET(Role r; if (!parse_role(v, &r)) return "role must be receiver or base"; s.cfg.role = r; return nullptr;)},
    {"source", Scope::NODE, Kind::CHOICE, "auto|ap", 0, 0, false,
     "receiver's time source: ap (AP beacons) or auto (AP, else a base); ignored on a base. "
     "Old values: espnow = auto, wifi = ap + power_mode always_online",
     LTC_P_GET(source_name(s.cfg.source)),
     LTC_P_SET(Source x; bool ao; if (!parse_source(v, &x, &ao)) return "source must be auto or ap"; s.cfg.source = x;
               s.source_was_wifi = ao; if (ao) s.cfg.power_mode = PowerMode::ALWAYS_ONLINE; return nullptr;)},
    {"ap_ssid", Scope::BUILD, Kind::TEXT, nullptr, 0, 32, false, "AP name (e.g. the phone hotspot's); empty = learned while online",
     LTC_P_GET(s.cfg.ap_ssid),
     LTC_P_SET(if (v.size() > 32) return "ap_ssid is longer than 32 bytes"; s.cfg.ap_ssid = v; return nullptr;)},
    {"channel", Scope::BUILD, Kind::INT, nullptr, 0, 13, false, "Wi-Fi channel; 0 = scan for the AP",
     LTC_P_GET(num(s.cfg.channel)),
     LTC_P_SET(int64_t x; if (!parse_int(v, 0, 13, &x)) return "channel must be 0..13"; s.cfg.channel = (uint8_t) x;
               return nullptr;)},
    {"initial_window", Scope::BUILD, Kind::DURATION, nullptr, 9000, 120000, false, "longest first sync window (>= 9 s)",
     LTC_P_GET(format_duration_ms(s.cfg.initial_window_ms)),
     LTC_P_SET(uint32_t x; if (!parse_duration_ms(v, &x)) return "initial_window: a duration like 12s";
               s.cfg.initial_window_ms = x; return nullptr;)},
    {"window", Scope::BUILD, Kind::DURATION, nullptr, 1000, 60000, false, "longest regular sync window (>= 1 s)",
     LTC_P_GET(format_duration_ms(s.cfg.window_ms)),
     LTC_P_SET(uint32_t x; if (!parse_duration_ms(v, &x)) return "window: a duration like 3s"; s.cfg.window_ms = x;
               return nullptr;)},
    {"resync_interval", Scope::SYNCED, Kind::DURATION, nullptr, 0, 86400000, true,
     "time between sync windows in low power; 0 = only after the first sync",
     LTC_P_GET(format_duration_ms(s.cfg.resync_ms)),
     LTC_P_SET(uint32_t x; if (!parse_duration_ms(v, &x) || x > 86400000) return "resync_interval: a duration up to 24h";
               s.cfg.resync_ms = x; return nullptr;)},
    {"fps", Scope::SYNCED, Kind::CHOICE, "24|25|29.97df|30", 0, 0, true, "24, 25, 29.97df or 30",
     LTC_P_GET(fps_name(s.cfg.rate)),
     LTC_P_SET(ltc_core::Rate r; if (!parse_fps(v, &r)) return "fps must be 24, 25, 29.97df or 30"; s.cfg.rate = r;
               return nullptr;)},
    {"start_timecode", Scope::BUILD, Kind::TIMECODE, nullptr, 0, 0, false,
     "timecode at network time 0 (node) or at boot (base)", LTC_P_GET(s.start_timecode),
     LTC_P_SET(int64_t f; const char *e = parse_timecode(v.c_str(), ltc_core::Rate::FPS_30, &f);
               // checked against the final fps in finalize(); here only the format
               if (e != nullptr && strstr(e, "look like") != nullptr) return e; s.start_timecode = v; return nullptr;)},
    {"output_offset_us", Scope::BUILD, Kind::INT, nullptr, -100000, 100000, false, "constant output delay correction",
     LTC_P_GET(num(s.cfg.output_offset_us)),
     LTC_P_SET(int64_t x; if (!parse_int(v, -100000, 100000, &x)) return "output_offset_us must be within +-100000";
               s.cfg.output_offset_us = (int32_t) x; return nullptr;)},
    {"output_level", Scope::NODE, Kind::CHOICE, "mic|line", 0, 0, true, "mic or line (line needs line_pin)",
     LTC_P_GET(level_name(s.cfg.output_level)),
     LTC_P_SET(int l = parse_level(v); if (l < 0) return "output_level must be mic or line";
               s.cfg.output_level = (uint8_t) l; return nullptr;)},
    {"invert", Scope::BUILD, Kind::BOOL, nullptr, 0, 0, false, "invert the output polarity",
     LTC_P_GET(s.cfg.invert ? "true" : "false"),
     LTC_P_SET(bool b; if (!parse_bool(v, &b)) return "true or false"; s.cfg.invert = b; return nullptr;)},
    {"online_timeout", Scope::SYNCED, Kind::DURATION, nullptr, 0, 86400000, true, "hybrid: online this long after boot",
     LTC_P_GET(format_duration_ms(s.cfg.online_timeout_ms)),
     LTC_P_SET(uint32_t x; if (!parse_duration_ms(v, &x) || x > 86400000) return "online_timeout: a duration up to 24h";
               s.cfg.online_timeout_ms = x; return nullptr;)},
    {"online_after_change", Scope::BUILD, Kind::DURATION, nullptr, 0, 86400000, false,
     "hybrid: low power this long after a change", LTC_P_GET(format_duration_ms(s.cfg.after_change_ms)),
     LTC_P_SET(uint32_t x; if (!parse_duration_ms(v, &x)) return "online_after_change: a duration like 2min";
               s.cfg.after_change_ms = x; return nullptr;)},
    {"usb_keeps_online", Scope::BUILD, Kind::BOOL, nullptr, 0, 0, false, "hybrid: stay online while a USB host is connected",
     LTC_P_GET(s.cfg.usb_keeps_online ? "true" : "false"),
     LTC_P_SET(bool b; if (!parse_bool(v, &b)) return "true or false"; s.cfg.usb_keeps_online = b; return nullptr;)},
    {"power_mode", Scope::NODE, Kind::CHOICE, "hybrid|low_power|always_online", 0, 0, true,
     "hybrid: online after boot, then low power; low_power: no online phase; always_online: never low power",
     LTC_P_GET(power_mode_name(s.cfg.power_mode)),
     LTC_P_SET(PowerMode m; if (!parse_power_mode(v, &m)) return "power_mode must be hybrid, low_power or always_online";
               s.cfg.power_mode = m; return nullptr;)},
    {"sync_group", Scope::BUILD, Kind::TEXT, nullptr, 1, 32, false, "only devices of the same group sync settings",
     LTC_P_GET(s.cfg.sync_group),
     LTC_P_SET(if (v.empty() || v.size() > 32) return "sync_group: 1..32 characters"; s.cfg.sync_group = v;
               return nullptr;)},
    {"log_stats", Scope::BUILD, Kind::DURATION, nullptr, 0, 86400000, false, "status line on the log every N; 0 = off",
     LTC_P_GET(format_duration_ms(s.cfg.log_stats_ms)),
     LTC_P_SET(uint32_t x; if (!parse_duration_ms(v, &x)) return "log_stats: a duration like 30s, or 0";
               s.cfg.log_stats_ms = x; return nullptr;)},
    {"time_of_day", Scope::SYNCED, Kind::BOOL, nullptr, 0, 0, true,
     "timecode = time of day (an online node or base with a valid clock sets the group's origin); off keeps the last origin",
     LTC_P_GET(s.cfg.time_of_day ? "true" : "false"),
     LTC_P_SET(bool b; if (!parse_bool(v, &b)) return "true or false"; s.cfg.time_of_day = b; return nullptr;)},
    {"utc_offset", Scope::SYNCED, Kind::TEXT, nullptr, 0, 0, true,
     "time_of_day: UTC offset of the whole group, like +08:00 (15-minute steps, no daylight saving time)",
     LTC_P_GET(utc_offset_name(s.cfg.utc_offset_min)),
     LTC_P_SET(int m; if (!parse_utc_offset(v, &m)) return "utc_offset: like +08:00 or -03:30, -12:00 .. +14:00";
               s.cfg.utc_offset_min = (int16_t) m; return nullptr;)},
    {"led_mode", Scope::BUILD, Kind::CHOICE, "blink|steady", 0, 0, false, "locked LED: short blink every 2 s, or always on",
     LTC_P_GET(s.cfg.led_mode == LedMode::STEADY ? "steady" : "blink"),
     LTC_P_SET(if (v == "steady") s.cfg.led_mode = LedMode::STEADY; else if (v == "blink") s.cfg.led_mode = LedMode::BLINK;
               else return "led_mode must be blink or steady"; return nullptr;)},
    {"low_battery_warning", Scope::BUILD, Kind::FLOAT, nullptr, 0, 5, false, "warn below this battery voltage; 0 = off",
     LTC_P_GET([&] { char b[16]; snprintf(b, sizeof b, "%.2g", s.cfg.low_battery_warning_v); return std::string(b); }()),
     LTC_P_SET(char *end = nullptr; float f = strtof(v.c_str(), &end);
               if (end == v.c_str() || (*end != 0 && strcmp(end, "V") != 0)) return "low_battery_warning: volts like 3.5";
               s.cfg.low_battery_warning_v = f; return nullptr;)},
    {"low_battery_cutoff", Scope::BUILD, Kind::FLOAT, nullptr, 0, 5, false,
     "below this battery voltage stop LTC and deep sleep (protects the cell); 0 = off",
     LTC_P_GET([&] { char b[16]; snprintf(b, sizeof b, "%.2g", s.cfg.low_battery_cutoff_v); return std::string(b); }()),
     LTC_P_SET(char *end = nullptr; float f = strtof(v.c_str(), &end);
               if (end == v.c_str() || (*end != 0 && strcmp(end, "V") != 0)) return "low_battery_cutoff: volts like 3.3";
               s.cfg.low_battery_cutoff_v = f; return nullptr;)},
    {"audio", Scope::NODE, Kind::CHOICE, "off|on", 0, 0, false,
     "audio reference track: base sends (test signal), receiver plays it on audio_pin; LTC unchanged",
     LTC_P_GET(audio_name(s.cfg.audio)),
     LTC_P_SET(Audio a; if (!parse_audio(v, &a)) return "audio must be off or on"; s.cfg.audio = a; return nullptr;)},
    {"pin", Scope::BOARD, Kind::INT, nullptr, 0, 48, false, "GPIO of the LTC output (mic-level tap)",
     LTC_P_GET(num(s.board.pin)),
     LTC_P_SET(int64_t x; if (!parse_int(v, 0, 48, &x)) return "pin: GPIO 0..48"; s.board.pin = (int) x; return nullptr;)},
    {"line_pin", Scope::BOARD, Kind::INT, nullptr, -1, 48, false, "GPIO of the line-level tap; -1 = none",
     LTC_P_GET(num(s.board.line_pin)),
     LTC_P_SET(int64_t x; if (!parse_int(v, -1, 48, &x)) return "line_pin: GPIO 0..48 or -1"; s.board.line_pin = (int) x;
               return nullptr;)},
    {"pps_pin", Scope::BOARD, Kind::INT, nullptr, -1, 48, false, "GPIO of a pulse at every second; -1 = none",
     LTC_P_GET(num(s.board.pps_pin)),
     LTC_P_SET(int64_t x; if (!parse_int(v, -1, 48, &x)) return "pps_pin: GPIO 0..48 or -1"; s.board.pps_pin = (int) x;
               return nullptr;)},
    {"led_pin", Scope::BOARD, Kind::INT, nullptr, -1, 48, false, "GPIO of the locked LED (on = locked); -1 = none",
     LTC_P_GET(num(s.board.led_pin)),
     LTC_P_SET(int64_t x; if (!parse_int(v, -1, 48, &x)) return "led_pin: GPIO 0..48 or -1"; s.board.led_pin = (int) x;
               return nullptr;)},
    {"battery_pin", Scope::BOARD, Kind::INT, nullptr, -1, 48, false, "ADC GPIO of the battery divider; -1 = none",
     LTC_P_GET(num(s.board.battery_pin)),
     LTC_P_SET(int64_t x; if (!parse_int(v, -1, 48, &x)) return "battery_pin: GPIO 0..48 or -1";
               s.board.battery_pin = (int) x; return nullptr;)},
    {"audio_pin", Scope::BOARD, Kind::INT, nullptr, -1, 48, false,
     "GPIO of the audio reference track (I2S PDM, receiver); -1 = none (decode and statistics only)",
     LTC_P_GET(num(s.board.audio_pin)),
     LTC_P_SET(int64_t x; if (!parse_int(v, -1, 48, &x)) return "audio_pin: GPIO 0..48 or -1"; s.board.audio_pin = (int) x;
               return nullptr;)},
    {"audio_click_pin", Scope::BOARD, Kind::INT, nullptr, -1, 48, false,
     "test: GPIO that pulses 1 ms when the receiver plays the click (once per second); -1 = none",
     LTC_P_GET(num(s.board.audio_click_pin)),
     LTC_P_SET(int64_t x; if (!parse_int(v, -1, 48, &x)) return "audio_click_pin: GPIO 0..48 or -1";
               s.board.audio_click_pin = (int) x; return nullptr;)},
    {"battery_divider", Scope::BOARD, Kind::FLOAT, nullptr, 1, 10, false, "battery voltage = ADC voltage x this",
     LTC_P_GET([&] { char b[16]; snprintf(b, sizeof b, "%.3g", s.board.battery_divider); return std::string(b); }()),
     LTC_P_SET(char *end = nullptr; float f = strtof(v.c_str(), &end);
               if (end == v.c_str() || *end != 0 || !(f >= 1.0f && f <= 10.0f)) return "battery_divider: 1..10";
               s.board.battery_divider = f; return nullptr;)},
};
#undef LTC_P_GET
#undef LTC_P_SET

constexpr size_t PARAM_COUNT = sizeof(PARAMS) / sizeof(PARAMS[0]);

// Keys that are no longer settings (#56): still accepted in a settings file
// and by the console, with a warning, and ignored. The ESPHome schema accepts
// them too (test/check_params.py checks both lists against __init__.py).
struct RetiredParam {
  const char *key;
  const char *why;
};
inline const RetiredParam RETIRED_PARAMS[] = {
    {"settings_sync", "settings sync is always on"},
    {"persist_temperature_model", "the temperature model is always saved"},
    {"temperature_compensation", "automatic: on when the chip has a temperature sensor"},
    {"online_idle_timeout", "not used by the native build (no Home Assistant client)"},
};

inline const RetiredParam *find_retired(const std::string &key) {
  for (const auto &r : RETIRED_PARAMS)
    if (key == r.key) return &r;
  return nullptr;
}

inline const ParamDef *find_param(const std::string &key) {
  for (const auto &p : PARAMS)
    if (key == p.key || (key == "hotspot_ssid" && std::string(p.key) == "ap_ssid")) return &p;  // compat-alias: old key
  return nullptr;
}

// Set one parameter from its text form. nullptr = ok (a retired key is
// accepted and ignored: check find_retired() to warn).
inline const char *set_param(Settings &s, const std::string &key, const std::string &value) {
  if (find_retired(key) != nullptr) return nullptr;
  const ParamDef *p = find_param(key);
  if (p == nullptr) return "unknown parameter";
  return p->set(s, value);
}

// Checks that need the whole set; fills cfg.start_frames and cfg.has_line_pin.
// nullptr = valid, otherwise the reason.
inline const char *finalize(Settings &s) {
  s.cfg.has_line_pin = s.board.line_pin >= 0;
  if (s.board.pin < 0) return "pin (the LTC output GPIO) is required";
  const int pins[] = {s.board.pin,         s.board.line_pin,  s.board.pps_pin,        s.board.led_pin,
                      s.board.battery_pin, s.board.audio_pin, s.board.audio_click_pin};
  const int npins = (int) (sizeof(pins) / sizeof(pins[0]));
  for (int i = 0; i < npins; i++)
    for (int j = i + 1; j < npins; j++)
      if (pins[i] >= 0 && pins[i] == pins[j]) return "two functions use the same GPIO";
  const char *e = parse_timecode(s.start_timecode.c_str(), s.cfg.rate, &s.cfg.start_frames);
  if (e != nullptr) return e;
  return validate(s.cfg);
}

// ---------------------------------------------------------------------------
// flat JSON: {"version": 1, "role": "node", "channel": 0, "invert": false, ...}
// BOOL as true/false, INT as numbers, everything else as strings.
// ---------------------------------------------------------------------------
inline void json_escape(std::string &out, const std::string &v) {
  out += '"';
  for (char c : v) {
    if (c == '"' || c == '\\') {
      out += '\\';
      out += c;
    } else if ((unsigned char) c < 0x20) {
      char b[8];
      snprintf(b, sizeof b, "\\u%04x", (unsigned) (unsigned char) c);
      out += b;
    } else {
      out += c;
    }
  }
  out += '"';
}

// pretty = one parameter per line (for a console / a file a person edits)
inline std::string to_json(const Settings &s, bool pretty = false) {
  std::string o = "{";
  o += pretty ? "\n  " : "";
  o += "\"version\": " + num(SETTINGS_FILE_VERSION);
  for (const auto &p : PARAMS) {
    o += pretty ? ",\n  " : ", ";
    json_escape(o, p.key);
    o += ": ";
    std::string v = p.get(s);
    if (p.kind == Kind::BOOL || p.kind == Kind::INT) o += v;
    else json_escape(o, v);
  }
  o += pretty ? "\n}" : "}";
  return o;
}

// Applies the keys found in `json` on top of `s` (keys not present keep their
// value). Unknown and retired keys are reported in *warnings ("key" or
// "key (why)"), not an error. Returns
// nullptr if the text was applied; on any error `s` is left unchanged.
// Call finalize() afterwards.
inline const char *from_json(Settings &s, const std::string &json, std::string *warnings = nullptr,
                             std::string *bad_key = nullptr) {
  Settings t = s;
  t.source_was_wifi = false;
  size_t i = 0, n = json.size();
  auto ws = [&]() {
    while (i < n && isspace((unsigned char) json[i])) i++;
  };
  auto str = [&](std::string *out) -> bool {
    if (i >= n || json[i] != '"') return false;
    i++;
    out->clear();
    while (i < n && json[i] != '"') {
      char c = json[i++];
      if (c == '\\') {
        if (i >= n) return false;
        char e = json[i++];
        if (e == 'n') c = '\n';
        else if (e == 't') c = '\t';
        else if (e == 'u') {
          if (i + 4 > n) return false;
          unsigned cp = (unsigned) strtoul(json.substr(i, 4).c_str(), nullptr, 16);
          i += 4;
          if (cp > 0x7f) return false;  // keys and values are ASCII here except SSIDs passed raw (UTF-8)
          c = (char) cp;
        } else c = e;
      }
      *out += c;
    }
    if (i >= n) return false;
    i++;
    return true;
  };
  ws();
  if (i >= n || json[i] != '{') return "settings must be a JSON object";
  i++;
  ws();
  if (i < n && json[i] == '}') {
    s = t;
    return nullptr;
  }
  for (;;) {
    ws();
    std::string key, val;
    if (!str(&key)) return "bad JSON (expected a \"key\")";
    ws();
    if (i >= n || json[i] != ':') return "bad JSON (expected ':')";
    i++;
    ws();
    if (i < n && json[i] == '"') {
      if (!str(&val)) return "bad JSON (unterminated string)";
    } else {
      size_t st = i;
      while (i < n && json[i] != ',' && json[i] != '}' && !isspace((unsigned char) json[i])) i++;
      val = json.substr(st, i - st);
      if (val.empty() || val == "null") return "bad JSON (missing value)";
    }
    if (key == "version") {
      int64_t ver;
      if (!parse_int(val, 1, 1000, &ver)) return "bad settings version";
      if (ver > SETTINGS_FILE_VERSION) return "settings file is from a newer firmware";
    } else if (const RetiredParam *r = find_retired(key)) {
      if (warnings != nullptr) *warnings += (warnings->empty() ? "" : ", ") + key + " (" + r->why + ")";
    } else if (find_param(key) == nullptr) {
      if (warnings != nullptr) *warnings += (warnings->empty() ? "" : ", ") + key;
    } else {
      const char *e = set_param(t, key, val);
      if (e != nullptr) {
        if (bad_key != nullptr) *bad_key = key;
        return e;
      }
    }
    ws();
    if (i < n && json[i] == ',') {
      i++;
      continue;
    }
    if (i < n && json[i] == '}') break;
    return "bad JSON (expected ',' or '}')";
  }
  if (t.source_was_wifi) t.cfg.power_mode = PowerMode::ALWAYS_ONLINE;  // source "wifi", whatever power_mode said
  s = t;
  return nullptr;
}

}  // namespace ltc_params
