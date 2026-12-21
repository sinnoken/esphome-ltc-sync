// Unit tests for ltc_params.h / ltc_settings.h (parameters, validation,
// settings file, storage interface).
#include "../components/ltc_gen/ltc_settings.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

using namespace ltc_params;
using ltc_core::Rate;

static int failures = 0;
#define CHECK(cond, ...)                         \
  do {                                           \
    if (!(cond)) {                               \
      failures++;                                \
      printf("FAIL %s:%d: ", __FILE__, __LINE__); \
      printf(__VA_ARGS__);                       \
      printf("\n");                              \
    }                                            \
  } while (0)

// The defaults must match the ESPHome schema defaults (__init__.py).
static void test_defaults() {
  Config c;
  CHECK(validate(c) == nullptr, "defaults invalid: %s", validate(c));
  CHECK(c.role == Role::RECEIVER && c.source == Source::AP, "role/source");
  CHECK(c.rate == Rate::FPS_30, "fps");
  CHECK(c.initial_window_ms == 12000 && c.window_ms == 3000, "windows");
  CHECK(c.resync_ms == 600000, "resync");
  CHECK(c.online_timeout_ms == 1800000 && c.after_change_ms == 120000, "online times");
  CHECK(c.usb_keeps_online && c.power_mode == PowerMode::HYBRID, "online flags");
  CHECK(c.sync_group == "ltc", "sync group");
}

static void test_validate() {
  struct Case {
    const char *name;
    void (*edit)(Config &);
    bool ok;
  };
  const Case cases[] = {
      {"initial window 9 s", [](Config &c) { c.initial_window_ms = 9000; }, true},
      {"initial window < 9 s", [](Config &c) { c.initial_window_ms = 8999; }, false},
      {"window 1 s", [](Config &c) { c.window_ms = 1000; }, true},
      {"window < 1 s", [](Config &c) { c.window_ms = 999; }, false},
      {"channel 13", [](Config &c) { c.channel = 13; }, true},
      {"channel 14", [](Config &c) { c.channel = 14; }, false},
      {"ssid 32", [](Config &c) { c.ap_ssid = std::string(32, 'a'); }, true},
      {"ssid 33", [](Config &c) { c.ap_ssid = std::string(33, 'a'); }, false},
      {"line without pin", [](Config &c) { c.output_level = 1; }, false},
      {"line with pin",
       [](Config &c) {
         c.output_level = 1;
         c.has_line_pin = true;
       },
       true},
      {"level 2", [](Config &c) { c.output_level = 2; }, false},
      {"rate 4", [](Config &c) { c.rate = (Rate) 4; }, false},
      {"role 2", [](Config &c) { c.role = (Role) 2; }, false},
      {"source auto", [](Config &c) { c.source = Source::AUTO; }, true},
      {"source 4", [](Config &c) { c.source = (Source) 4; }, false},
      {"source 1 (retired espnow)", [](Config &c) { c.source = (Source) 1; }, false},
      {"source 2 (retired wifi)", [](Config &c) { c.source = (Source) 2; }, false},
      {"last frame of the day", [](Config &c) { c.start_frames = (int64_t) ltc_core::frames_per_day(c.rate) - 1; },
       true},
      {"one day", [](Config &c) { c.start_frames = (int64_t) ltc_core::frames_per_day(c.rate); }, false},
      {"negative start", [](Config &c) { c.start_frames = -1; }, false},
      {"offset +100 ms", [](Config &c) { c.output_offset_us = 100000; }, true},
      {"offset > 100 ms", [](Config &c) { c.output_offset_us = 100001; }, false},
      {"offset < -100 ms", [](Config &c) { c.output_offset_us = -100001; }, false},
      {"empty group", [](Config &c) { c.sync_group.clear(); }, false},
  };
  for (const auto &k : cases) {
    Config c;
    k.edit(c);
    const char *err = validate(c);
    CHECK((err == nullptr) == k.ok, "%s: expected %s, got %s", k.name, k.ok ? "valid" : "invalid",
          err ? err : "valid");
  }
}

static void test_names() {
  Rate r;
  const char *names[] = {"24", "25", "29.97df", "30"};
  for (int i = 0; i < 4; i++) {
    CHECK(parse_fps(names[i], &r) && (int) r == i, "parse %s", names[i]);
    CHECK(strcmp(fps_name((Rate) i), names[i]) == 0, "name %d", i);
  }
  CHECK(parse_fps("29.97", &r) && r == Rate::FPS_2997_DF, "29.97 alias");
  CHECK(!parse_fps("60", &r) && !parse_fps("", &r), "bad fps accepted");
  CHECK(parse_level("mic") == 0 && parse_level("line") == 1 && parse_level("LINE") == -1, "levels");
  Role ro;
  CHECK(parse_role("receiver", &ro) && ro == Role::RECEIVER && parse_role("node", &ro) && ro == Role::RECEIVER, "receiver");
  CHECK(parse_role("base", &ro) && ro == Role::BASE && parse_role("master", &ro) && ro == Role::BASE, "base");
  CHECK(!parse_role("Base", &ro) && strcmp(role_name(Role::BASE), "base") == 0, "role names");
  Source so;
  CHECK(parse_source("ap", &so) && so == Source::AP && parse_source("hotspot", &so) && so == Source::AP &&  // compat-alias
        std::string(source_name(Source::AP)) == "ap" && find_param("hotspot_ssid") == find_param("ap_ssid"),  // compat-alias
        "ap source and the old hotspot names");  // compat-alias
  bool ao;
  CHECK(parse_source("auto", &so, &ao) && so == Source::AUTO && !ao && !parse_source("esp-now", &so), "sources");
  // retired values (#56): espnow = auto, wifi = ap + always_online
  CHECK(parse_source("espnow", &so, &ao) && so == Source::AUTO && !ao && std::string(source_name(so)) == "auto",
        "espnow is auto");
  CHECK(parse_source("wifi", &so, &ao) && so == Source::AP && ao, "wifi is ap + always_online");
  CHECK(migrate_source(1, &so, &ao) && so == Source::AUTO && !ao, "stored espnow");
  CHECK(migrate_source(2, &so, &ao) && so == Source::AP && ao, "stored wifi");
  CHECK(migrate_source(0, &so, &ao) && so == Source::AP && !ao && migrate_source(3, &so, &ao) && so == Source::AUTO,
        "stored ap / auto");
  CHECK(!migrate_source(4, &so, &ao), "stored garbage");
  PowerMode pm;
  CHECK(parse_power_mode("low_power", &pm) && pm == PowerMode::LOW_POWER && !parse_power_mode("off", &pm), "power");
  CHECK(strcmp(level_name(0), "mic") == 0 && strcmp(level_name(1), "line") == 0, "level names");
}

static void test_minutes() {
  CHECK(minutes_to_ms(10) == 600000, "10 min");
  CHECK(minutes_to_ms(0.5f) == 30000, "0.5 min");
  CHECK(minutes_to_ms(0) == 0, "0");
  CHECK(minutes_to_ms(-5) == 0, "negative");
  CHECK(minutes_to_ms(NAN) == 0, "NaN");
  CHECK(minutes_to_ms(1e9f) == 1440u * 60000u, "clamped to a day");
}

// Group ids and preference ids must equal ESPHome's fnv1_hash()
// (checked against esphome.helpers.fnv1_hash in Python).
static void test_hash() {
  CHECK(fnv1_hash("ltc") == 0x3781d8a4u, "fnv1 ltc %08x", fnv1_hash("ltc"));
  CHECK(fnv1_hash("ltc_gen_settings") == 0xf8dd1d3du, "fnv1 settings");
  CHECK(fnv1_hash("ltc_gen_temp_model") == 0x28b7153eu, "fnv1 model");
  CHECK(fnv1_hash("") == 2166136261u, "fnv1 empty");
}

// Every parameter has a unique key; the storage keys are unique too.
static void test_tables() {
  const size_t n = sizeof(PARAMS) / sizeof(PARAMS[0]);
  for (size_t i = 0; i < n; i++)
    for (size_t j = i + 1; j < n; j++) CHECK(strcmp(PARAMS[i].key, PARAMS[j].key) != 0, "dup %s", PARAMS[i].key);
  const char *k[] = {keys::SETTINGS, keys::OUTPUT_LEVEL, keys::ALWAYS_ONLINE, keys::POWER_MODE, keys::AP_SSID, keys::TEMP_MODEL};
  for (size_t i = 0; i < 6; i++)
    for (size_t j = i + 1; j < 6; j++) CHECK(fnv1_hash(k[i]) != fnv1_hash(k[j]), "key hash clash %s", k[i]);
}

// A Store as a native build would write it (here: in memory).
class MemStore : public Store {
 public:
  using Store::load;
  using Store::save;
  bool load(const char *key, void *data, size_t len) override {
    auto it = m_.find(key);
    if (it == m_.end() || it->second.size() != len) return false;  // size change = different record
    memcpy(data, it->second.data(), len);
    return true;
  }
  bool save(const char *key, const void *data, size_t len) override {
    auto p = static_cast<const uint8_t *>(data);
    m_[key].assign(p, p + len);
    return true;
  }
  void flush() override { flushes++; }
  int flushes = 0;

 private:
  std::map<std::string, std::vector<uint8_t>> m_;
};

static void test_store() {
  MemStore st;
  uint8_t lv = 0;
  CHECK(!st.load(keys::OUTPUT_LEVEL, &lv), "empty store loaded");
  CHECK(st.save(keys::OUTPUT_LEVEL, (uint8_t) 1), "save");
  CHECK(st.load(keys::OUTPUT_LEVEL, &lv) && lv == 1, "level round trip");
  TempModelRecord m = {TEMP_MODEL_MAGIC, 1.5, -0.25, 0.003, 22.0, 41.0};
  st.save(keys::TEMP_MODEL, m);
  TempModelRecord r{};
  CHECK(st.load(keys::TEMP_MODEL, &r) && r.magic == TEMP_MODEL_MAGIC && r.c1 == -0.25 && r.hi == 41.0, "model");
  uint32_t wrong;
  CHECK(!st.load(keys::TEMP_MODEL, &wrong), "loaded a record with another size");
  SsidRecord s{};
  strncpy(s.ssid, "wide", sizeof(s.ssid) - 1);
  st.save(keys::AP_SSID, s);
  SsidRecord s2{};
  CHECK(st.load(keys::AP_SSID, &s2) && strcmp(s2.ssid, "wide") == 0, "ssid");
  st.flush();
  CHECK(st.flushes == 1, "flush");
}

// Settings file: every parameter round-trips through its text and JSON form.
static void test_settings_file() {
  Settings s;
  s.board.pin = 5;
  s.board.line_pin = 6;
  s.board.led_pin = 20;
  s.board.battery_pin = 3;
  CHECK(finalize(s) == nullptr, "defaults with pins: %s", finalize(s));
  for (const auto &p : PARAMS) {
    Settings t = s;
    CHECK(p.set(t, p.get(s)) == nullptr, "%s does not accept its own value '%s'", p.key, p.get(s).c_str());
    CHECK(p.get(t) == p.get(s), "%s changed on round trip", p.key);
  }
  std::string j = to_json(s, true), w;
  Settings t;
  CHECK(from_json(t, j, &w) == nullptr && w.empty(), "json read back");
  CHECK(to_json(t) == to_json(s), "json round trip");
  // partial file: only the keys present change
  Settings u = s;
  CHECK(from_json(u, "{\"fps\": \"25\", \"invert\": true, \"channel\": 6}") == nullptr, "partial");
  CHECK(u.cfg.rate == Rate::FPS_25 && u.cfg.invert && u.cfg.channel == 6 && u.board.pin == 5, "partial values");
  // errors leave the settings unchanged and name the key
  std::string bk;
  Settings v = s;
  CHECK(from_json(v, "{\"fps\": \"25\", \"channel\": 14}", nullptr, &bk) != nullptr && bk == "channel", "bad value");
  CHECK(v.cfg.rate == s.cfg.rate, "failed import must not apply anything");
  CHECK(from_json(v, "{\"version\": 99}") != nullptr, "newer file accepted");
  CHECK(from_json(v, "[1,2]") != nullptr && from_json(v, "{\"fps\" \"25\"}") != nullptr, "bad json accepted");
  CHECK(from_json(v, "{\"future_option\": 1}", &w) == nullptr && w.find("future_option") != std::string::npos,
        "unknown key should only warn");
  // retired keys (#56): accepted with a warning, ignored
  for (const auto &r : RETIRED_PARAMS) {
    std::string rw;
    Settings rv = v;
    CHECK(find_param(r.key) == nullptr, "%s is still a parameter", r.key);
    CHECK(from_json(rv, std::string("{\"") + r.key + "\": false}", &rw) == nullptr && rw.find(r.key) != std::string::npos &&
              to_json(rv) == to_json(v),
          "retired %s should only warn", r.key);
    CHECK(set_param(rv, r.key, "false") == nullptr, "set retired %s", r.key);
  }
  // source "wifi": always_online wins over a power_mode later in the file
  Settings wv;
  CHECK(from_json(wv, "{\"source\": \"wifi\", \"power_mode\": \"hybrid\"}") == nullptr && wv.cfg.source == Source::AP &&
            wv.cfg.power_mode == PowerMode::ALWAYS_ONLINE,
        "source wifi in a file");
  CHECK(from_json(wv, "{\"source\": \"ap\", \"power_mode\": \"hybrid\"}") == nullptr && wv.cfg.power_mode == PowerMode::HYBRID,
        "wifi flag not sticky");
  // start_timecode is checked against the final fps
  Settings d = s;
  CHECK(from_json(d, "{\"start_timecode\": \"01:01:00:00\", \"fps\": \"29.97df\"}") == nullptr, "tc set");
  CHECK(finalize(d) != nullptr, "dropped label accepted at 29.97df");
  CHECK(set_param(d, "start_timecode", "01:10:00:00") == nullptr && finalize(d) == nullptr, "10th minute label");
  CHECK(set_param(d, "start_timecode", "1:2:3") != nullptr, "bad timecode format accepted");
  // board rules
  Settings b = s;
  b.board.led_pin = 5;
  CHECK(finalize(b) != nullptr, "shared GPIO accepted");
  b = s;
  b.board.pin = -1;
  CHECK(finalize(b) != nullptr, "missing output pin accepted");
  b = s;
  b.board.line_pin = -1;
  b.cfg.output_level = 1;
  CHECK(finalize(b) != nullptr, "line level without line_pin accepted");
  // text forms
  uint32_t ms;
  CHECK(parse_duration_ms("10min", &ms) && ms == 600000 && parse_duration_ms("0", &ms) && ms == 0, "durations");
  CHECK(!parse_duration_ms("10", &ms) && !parse_duration_ms("5 days", &ms), "bad durations accepted");
  CHECK(format_duration_ms(600000) == "10min" && format_duration_ms(90000) == "90s" && format_duration_ms(1500) == "1500ms",
        "duration names");
  int64_t f;
  CHECK(parse_timecode("10:00:00;00", Rate::FPS_2997_DF, &f) == nullptr && f == 1078920, "29.97df 10h = %lld",
        (long long) f);
}

static void test_utc_offset() {
  Config c;
  CHECK(c.utc_offset_min == 480 && !c.time_of_day, "defaults +08:00, time_of_day off");
  int m = 0;
  struct {
    const char *s;
    int m;
  } ok[] = {{"+08:00", 480}, {"-03:30", -210}, {"+05:45", 345}, {"+8", 480}, {"08:00", 480}, {"-12:00", -720},
            {"+14:00", 840}, {"+00:00", 0}, {"-0", 0}};
  for (auto &k : ok) CHECK(parse_utc_offset(k.s, &m) && m == k.m, "%s -> %d (got %d)", k.s, k.m, m);
  const char *bad[] = {"", "+", "+14:15", "-12:15", "+08:10", "+8:0", "+08:60", "UTC+8", "+008:00", "+08:00 "};
  for (auto b : bad) CHECK(!parse_utc_offset(b, &m), "'%s' rejected", b);
  CHECK(utc_offset_name(480) == "+08:00" && utc_offset_name(-210) == "-03:30" && utc_offset_name(0) == "+00:00",
        "names");
  Settings s;
  CHECK(set_param(s, "utc_offset", "-05:00") == nullptr && s.cfg.utc_offset_min == -300, "set utc_offset");
  CHECK(find_param("utc_offset")->get(s) == "-05:00", "get utc_offset");
  CHECK(set_param(s, "utc_offset", "+3:20") != nullptr, "not a 15-minute step");
  CHECK(find_param("utc_offset")->scope == Scope::SYNCED && find_param("time_of_day")->scope == Scope::SYNCED,
        "group settings");
  CHECK(find_param("utc_offset")->live && find_param("time_of_day")->live, "live");
  // group tier since #2: carried by the settings packet
  CHECK(find_param("start_timecode")->scope == Scope::SYNCED && find_param("online_after_change")->scope == Scope::SYNCED &&
            find_param("start_timecode")->live && find_param("online_after_change")->live,
        "start_timecode / online_after_change are live group settings");
  c.utc_offset_min = 7;
  CHECK(validate(c) != nullptr, "validate rejects a non-15-minute offset");
}

int main() {
  test_defaults();
  test_utc_offset();
  test_validate();
  test_names();
  test_minutes();
  test_hash();
  test_tables();
  test_store();
  test_settings_file();
  if (failures) {
    printf("test_params: %d failure(s)\n", failures);
    return 1;
  }
  printf("test_params: all passed\n");
  return 0;
}
