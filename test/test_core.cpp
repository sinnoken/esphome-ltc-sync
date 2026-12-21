// Unit tests for ltc_core.h, cross-checked against libltc (x42/libltc).
#include "../components/ltc_gen/ltc_core.h"
#include "../components/ltc_gen/ltc_sched.h"

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

extern "C" {
#include "ltc.h"
}

using namespace ltc_core;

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

static const char *fps_name_for_test(Rate r) {
  return r == Rate::FPS_24 ? "24" : r == Rate::FPS_25 ? "25" : r == Rate::FPS_2997_DF ? "29.97df" : "30";
}

static std::string tcs(const Timecode &tc) {
  char b[16];
  format_timecode(tc, b, sizeof b);
  return b;
}

static void test_timecode() {
  struct {
    int64_t frame;
    Rate r;
    const char *expect;
  } cases[] = {
      {0, Rate::FPS_30, "00:00:00:00"},
      {30 * 3600 + 29, Rate::FPS_30, "01:00:00:29"},
      {25 * 86400, Rate::FPS_25, "00:00:00:00"},  // wraps at 24h
      {24 * 61 + 5, Rate::FPS_24, "00:01:01:05"},
      {1799, Rate::FPS_2997_DF, "00:00:59;29"},
      {1800, Rate::FPS_2997_DF, "00:01:00;02"},
      {17982, Rate::FPS_2997_DF, "00:10:00;00"},
      {17981, Rate::FPS_2997_DF, "00:09:59;29"},
      {107892, Rate::FPS_2997_DF, "01:00:00;00"},
      {-1, Rate::FPS_25, "23:59:59:24"},
  };
  for (auto &c : cases) {
    std::string got = tcs(frames_to_timecode(c.frame, c.r));
    CHECK(got == c.expect, "frame %lld -> %s, expected %s", (long long) c.frame, got.c_str(), c.expect);
  }
  // Drop-frame never produces frames 0/1 at a non-10th minute.
  for (int64_t f = 0; f < (int64_t) frames_per_day(Rate::FPS_2997_DF); f += 7) {
    Timecode tc = frames_to_timecode(f, Rate::FPS_2997_DF);
    if (tc.seconds == 0 && tc.minutes % 10 != 0) CHECK(tc.frames >= 2, "dropped label used at %s", tcs(tc).c_str());
  }
}

static LTC_TV_STANDARD std_of(Rate r) {
  switch (r) {
    case Rate::FPS_24: return LTC_TV_FILM_24;
    case Rate::FPS_25: return LTC_TV_625_50;
    default: return LTC_TV_525_60;
  }
}

static void test_frame_vs_libltc() {
  Rate rates[] = {Rate::FPS_24, Rate::FPS_25, Rate::FPS_2997_DF, Rate::FPS_30};
  int compared = 0;
  for (Rate r : rates) {
    for (int64_t f = 0; f < (int64_t) frames_per_day(r); f += 9973) {
      Timecode tc = frames_to_timecode(f, r);
      Frame mine = encode_frame(tc, r);
      CHECK((mine.ones() & 1) == 0, "odd number of ones");

      LTCFrame ref;
      ltc_frame_reset(&ref);
      SMPTETimecode st = {};
      strcpy(st.timezone, "+0000");
      st.hours = tc.hours;
      st.mins = tc.minutes;
      st.secs = tc.seconds;
      st.frame = tc.frames;
      ltc_time_to_frame(&ref, &st, std_of(r), LTC_NO_PARITY);
      ref.dfbit = tc.drop ? 1 : 0;
      ltc_frame_set_parity(&ref, std_of(r));
      uint8_t rb[10];
      memcpy(rb, &ref, 10);
      CHECK(memcmp(rb, mine.bytes, 10) == 0, "frame bytes differ from libltc at %s", tcs(tc).c_str());
      compared++;
    }
  }
  printf("  compared %d frames bit-for-bit with libltc\n", compared);
}

static void test_biphase() {
  Timecode tc = frames_to_timecode(12345, Rate::FPS_25);
  Frame f = encode_frame(tc, Rate::FPS_25);
  Segment seg[MAX_SEGMENTS];
  double carry = 0;
  double ticks = 400000.0 / 1.0 + 0.37;  // 25 fps at 10 MHz + fraction
  double total = 0;
  for (int rep = 0; rep < 1000; rep++) {
    int n = biphase_encode(f, ticks, carry, false, seg);
    CHECK(n == 80 + f.ones(), "segment count");
    CHECK(seg[0].level == 1, "frame must start with a transition away from idle");
    CHECK(seg[n - 1].level == 0, "frame must end at idle level");
    for (int i = 1; i < n; i++) CHECK(seg[i].level != seg[i - 1].level, "levels must alternate");
    for (int i = 0; i < n; i++) total += seg[i].ticks;
  }
  // No accumulated rounding error over 1000 frames.
  CHECK(std::fabs(total + carry - 1000 * ticks) < 1e-6, "rounding accumulates: %f", total + carry - 1000 * ticks);
}

static void test_temp_model() {
  TempRateModel m;
  m.reset();
  // ppm(T) = 12 - 0.2 (T-25) + 0.01 (T-25)^2
  for (int i = 0; i < 20; i++) {
    double T = 15 + i;
    double d = T - 25;
    m.add(T, 12 - 0.2 * d + 0.01 * d * d, 1.0);
  }
  for (double T = 15; T <= 34; T += 3) {
    double d = T - 25;
    double exp = 12 - 0.2 * d + 0.01 * d * d;
    CHECK(std::fabs(m.ppm_at(T) - exp) < 1e-6, "temp model at %.1f: %.6f vs %.6f", T, m.ppm_at(T), exp);
  }
  // Offset-only update keeps the learned shape.
  double c0, c1, c2;
  m.get_coeffs(&c0, &c1, &c2);
  TempRateModel n;
  n.set_coeffs(c0, c1, c2);
  n.add(25.0, 12.5, 1.0);  // crystal aged by +0.5 ppm, single temperature
  CHECK(std::fabs(n.ppm_at(25.0) - 12.5) < 1e-6, "offset update");
  CHECK(std::fabs(n.ppm_at(35.0) - (12.5 - 2.0 + 1.0)) < 1e-6, "slope kept");
}

static void test_window_early_end() {
  CHECK(!window_can_end_early(30, 3000000, 1000, false), "never before 1.5 s (settings broadcast)");
  CHECK(window_can_end_early(12, 1200000, 1500, false), "12 samples after 1.5 s");
  CHECK(!window_can_end_early(11, 1100000, 2500, false), "too few samples");
  CHECK(!window_can_end_early(40, 8000000, 9000, true), "rate window needs 8.5 s of span");
  CHECK(!window_can_end_early(19, 9000000, 9000, true), "rate window needs 20 samples");
  CHECK(window_can_end_early(20, 8500000, 8600, true), "rate window complete");
}

// Outside the learned range (+ margin) the curve is held at the edge value.
static void test_temp_model_range() {
  TempRateModel m;
  m.reset();
  for (int i = 0; i <= 10; i++) {  // learned 30..40 °C
    double T = 30 + i, d = T - 25;
    m.add(T, 2 + 0.3 * d - 0.01 * d * d, 1.0);
  }
  CHECK(m.learned_temperature_terms(), "learned");
  double lo, hi;
  m.get_range(&lo, &hi);
  CHECK(lo == 30 && hi == 40, "range %.1f..%.1f", lo, hi);
  CHECK(std::fabs(m.ppm_at(35) - (2 + 3 - 1)) < 1e-6, "inside the range");
  CHECK(std::fabs(m.ppm_at(0) - m.ppm_at(28)) < 1e-9, "below the range: held at lo - margin");
  CHECK(std::fabs(m.ppm_at(80) - m.ppm_at(42)) < 1e-9, "above the range: held at hi + margin");
  // a loaded model keeps its range
  double c0, c1, c2;
  m.get_coeffs(&c0, &c1, &c2);
  TempRateModel n;
  n.set_coeffs(c0, c1, c2, lo, hi);
  CHECK(std::fabs(n.ppm_at(0) - m.ppm_at(0)) < 1e-9, "loaded range clamps the same");
  TempRateModel u;
  u.set_coeffs(c0, c1, c2);  // range unknown: no clamp
  CHECK(std::fabs(u.ppm_at(0) - m.ppm_at(0)) > 1.0, "unknown range: curve used as is");
}

// An interval in which the die temperature moved more than max_temp_swing
// does not feed the model (the crystal lags the die sensor).
static void test_sync_clock_temp_swing() {
  for (int fast = 0; fast < 2; fast++) {
    SyncClock c;
    c.set_reference(false);
    const double ppm = 5.0;
    int64_t L = 0;
    double temp = 30;
    // three windows 10 min apart; with `fast` the temperature jumps 10 °C
    // between the first and second window
    for (int w = 0; w < 3; w++) {
      if (w == 1 && fast) temp = 40;
      for (int k = 0; k < 20; k++) c.update_temperature(L + k * 1000000LL, temp);
      c.begin_window();
      for (int i = 0; i < 100; i++) {
        int64_t l = L + i * 100000LL;
        c.add_sample(l, (int64_t) llround(l * (1 + ppm * 1e-6)));
      }
      CHECK(c.end_window(), "window %d", w);
      L += 600000000LL;
    }
    if (fast)
      CHECK(c.skipped_points() >= 1, "fast change skipped (%d)", c.skipped_points());
    else
      CHECK(c.skipped_points() == 0, "steady temperature used (%d)", c.skipped_points());
  }
}

static void test_settings() {
  CHECK(sizeof(SettingsPacket) == 52 && SETTINGS_VERSION == 2, "settings packet v2: 52 bytes (#2), got %d",
        (int) sizeof(SettingsPacket));
  CHECK(sizeof(SettingsPacketV1) == 36, "v1 record 36 bytes");
  CHECK(sizeof(Beacon) == 36 && BEACON_VERSION == 2, "beacon v2: 36 bytes with the group");
  SettingsPacket a = {}, b = {};
  a.rev = 3; a.author = 1;
  b.rev = 2; b.author = 9;
  CHECK(settings_newer(a, b) && !settings_newer(b, a), "revision ordering");
  b.rev = 3;
  CHECK(settings_newer(b, a) && !settings_newer(a, b), "author tie-break");
  // raw ESP-NOW action frame
  const int N = (int) sizeof(SettingsPacket);
  uint8_t f[39 + N + 4] = {0};
  f[0] = 0xD0; f[24] = 127; f[25] = 0x18; f[26] = 0xFE; f[27] = 0x34;
  f[32] = 221; f[33] = (uint8_t) (5 + N); f[34] = 0x18; f[35] = 0xFE; f[36] = 0x34; f[37] = 4; f[38] = 1;
  a.magic = SETTINGS_MAGIC; a.version = SETTINGS_VERSION; a.group = 77; a.rate = 1;
  memcpy(f + 39, &a, sizeof a);
  const uint8_t *body;
  int n = espnow_payload(f, sizeof f, &body);
  CHECK(n == N && settings_valid(*(const SettingsPacket *) body, 77), "espnow parse");
  CHECK(espnow_magic(body) == SETTINGS_MAGIC, "told apart by the magic");
  CHECK(!settings_valid(*(const SettingsPacket *) body, 78), "group filter");
  f[37] = 5;
  CHECK(espnow_payload(f, sizeof f, &body) < 0, "reject non-espnow vendor frame");
  // version 1 (older firmware) is not accepted as v2; a v1 flash record converts
  SettingsPacket v = a;
  v.version = 1;
  CHECK(!settings_valid(v, 77), "v1 over the air rejected");
  SettingsPacketV1 o = {};
  o.magic = SETTINGS_MAGIC; o.version = 1; o.rate = 2; o.tod = 0xC4B0; o.group = 77; o.rev = 9; o.author = 5;
  o.origin = -123456789; o.resync_ms = 300000; o.online_ms = 60000;
  SettingsPacket local = {};
  local.start_us = 3600000000LL; local.after_change_ms = 90000;
  SettingsPacket c = settings_from_v1(o, local);
  CHECK(c.version == SETTINGS_VERSION && c.rate == 2 && c.tod == 0xC4B0 && c.rev == 9 && c.author == 5 &&
            c.origin == -123456789 && c.resync_ms == 300000 && c.online_ms == 60000,
        "v1 fields kept");
  CHECK(c.start_us == 3600000000LL && c.after_change_ms == 90000 && settings_valid(c, 77), "new fields from local");
  // ranges of the v2 fields
  c.start_us = DAY_US;
  CHECK(!settings_valid(c, 77), "start beyond a day rejected");
  c.start_us = -1;
  CHECK(!settings_valid(c, 77), "negative start rejected");
  c.start_us = 0;
  c.after_change_ms = MAX_DURATION_MS + 1;
  CHECK(!settings_valid(c, 77), "after_change over 24 h rejected");
  // start_timecode as µs <-> frames
  CHECK(start_frames_to_us(90000, Rate::FPS_25) == 3600000000LL, "01:00:00:00 at 25 fps");
  CHECK(start_us_to_frames(3600000000LL, Rate::FPS_25) == 90000, "and back");
  CHECK(start_us_to_frames(DAY_US, Rate::FPS_2997_DF) == (int64_t) frames_per_day(Rate::FPS_2997_DF) - 1,
        "clamped into the day");
}

static void test_settings_edges() {
  SettingsPacket a = {};
  a.magic = SETTINGS_MAGIC; a.version = SETTINGS_VERSION; a.group = 5; a.rate = 4;
  CHECK(!settings_valid(a, 5), "reject rate > 3");
  a.rate = 3;
  CHECK(settings_valid(a, 5), "accept rate 3");
  uint8_t f[39 + 36] = {0};
  f[0] = 0xD0; f[24] = 127; f[25] = 0x18; f[26] = 0xFE; f[27] = 0x34;
  f[32] = 221; f[34] = 0x18; f[35] = 0xFE; f[36] = 0x34; f[37] = 4; f[38] = 1;
  const uint8_t *body;
  CHECK(espnow_payload(f, 38, &body) < 0, "reject frame shorter than 39 bytes");
  f[33] = 5 + 37;  // IE claims one byte more than the frame holds
  CHECK(espnow_payload(f, sizeof f, &body) < 0, "reject IE longer than the frame");
  f[33] = 5 + 36;
  CHECK(espnow_payload(f, sizeof f, &body) == 36, "exact-fit IE");
}

static Beacon bcn(uint32_t session, uint32_t seq, int64_t prev_tx) {
  Beacon b = {};
  b.magic = BEACON_MAGIC; b.version = BEACON_VERSION; b.rate = 1;
  b.session = session; b.seq = seq; b.prev_tx_net = prev_tx;
  return b;
}

static void test_beacon_pairer() {
  BeaconPairer p;
  int64_t l, n;
  CHECK(!p.on_beacon(bcn(7, 0, 0), 1000, &l, &n), "seq 0 never pairs");
  CHECK(p.session() == 7, "first beacon starts a session");
  CHECK(p.on_beacon(bcn(7, 1, 500), 2000, &l, &n) && l == 1000 && n == 500, "pair seq 0 rx with seq 1 follow-up");
  CHECK(!p.on_beacon(bcn(7, 2, 0), 3000, &l, &n), "prev_tx 0 = unknown, no pair");
  CHECK(!p.on_beacon(bcn(7, 4, 900), 5000, &l, &n), "missed seq 3: no pair");
  CHECK(p.on_beacon(bcn(7, 5, 1100), 6000, &l, &n) && l == 5000 && n == 1100, "pairs again after a loss");
  CHECK(p.session() == 7, "same session");
  CHECK(!p.on_beacon(bcn(9, 6, 1300), 7000, &l, &n), "new session: history cleared, no pair");
  CHECK(p.session() == 9, "session change taken");
  CHECK(p.on_beacon(bcn(9, 7, 1500), 8000, &l, &n) && l == 7000, "pairs within the new session");
  // sync group (#2): another group's base is ignored, the session is not disturbed
  BeaconPairer g;
  g.set_group(0xAA);
  Beacon x = bcn(3, 0, 0);
  x.group = 0xBB;
  CHECK(!g.on_beacon(x, 1000, &l, &n) && !g.have_info(), "other group ignored");
  x.group = 0xAA;
  g.on_beacon(x, 1000, &l, &n);
  Beacon y = bcn(4, 1, 500);
  y.group = 0xBB;
  CHECK(!g.on_beacon(y, 2000, &l, &n) && g.session() == 3, "other group's base does not take over");
  y = bcn(3, 1, 500);
  y.group = 0xAA;
  CHECK(g.on_beacon(y, 2000, &l, &n) && l == 1000, "own group pairs");
  Beacon v1 = y;
  v1.version = 1;
  CHECK(!g.on_beacon(v1, 3000, &l, &n), "v1 beacon ignored");
}


static void test_sync_clock_jump() {
  SyncClock c;
  const double ppm = 10.0;
  auto net_of = [&](int64_t loc, double off) { return (int64_t) llround(off + loc * (1 + ppm * 1e-6)); };
  // first window: 10 s of samples, offset 1 s
  c.begin_window();
  for (int i = 0; i <= 100; i++) {
    int64_t loc = 1000000 + i * 100000LL;
    c.add_sample(loc, net_of(loc, 1e6));
  }
  CHECK(c.end_window(), "first window anchors");
  int64_t probe = 5000000;
  CHECK(std::fabs(c.to_net(probe) - net_of(probe, 1e6)) < 50, "first anchor accurate");
  // second window 100 s later: the reference restarted, offset jumps by +1 s
  c.begin_window();
  for (int i = 0; i <= 30; i++) {
    int64_t loc = 110000000 + i * 100000LL;
    c.add_sample(loc, net_of(loc, 2e6));
  }
  CHECK(c.end_window(), "window after a jump still anchors");
  probe = 111500000;
  CHECK(std::fabs(c.to_net(probe) - net_of(probe, 2e6)) < 200, "re-anchored on the new offset (err %.0f us)",
        c.to_net(probe) - net_of(probe, 2e6));
}

static void test_schedule() {
  NodeSchedule s;
  uint32_t nxt = s.after_success(10000, 600000, false);
  CHECK(nxt == 70000, "cal 1 at first sync + 1 min (%u)", nxt);
  CHECK(s.after_success(70000, 600000, false) == 310000, "cal 2 at + 5 min");
  CHECK(s.calibrating(), "still calibrating");
  CHECK(s.after_success(310000, 600000, false) == 910000, "cal 3 at + 15 min");
  CHECK(!s.calibrating(), "calibration done");
  CHECK(s.after_success(910000, 600000, false) == 1510000, "resync interval afterwards");
  CHECK(s.after_success(910000, 0, false) == NodeSchedule::NEVER, "resync 0 = never");
  CHECK(s.after_success(910000, 0, true) == 970000, "online: at least every minute");
  CHECK(s.after_success(910000, 30000, true) == 940000, "online keeps a shorter interval");
  // entering low power
  NodeSchedule p;
  CHECK(p.on_low_power(1000, 0, NodeSchedule::NEVER, false) == 6000, "never synced: keep trying");
  p.after_success(10000, 0, false);
  CHECK(p.on_low_power(20000, 0, 70000, true) == 70000, "pending calibration kept");
  p.cal_idx = 3;
  CHECK(p.on_low_power(20000, 0, 70000, true) == NodeSchedule::NEVER, "calibrated, resync 0: never");
  CHECK(p.on_low_power(20000, 600000, 70000, true) == 620000, "calibrated: resync interval");
  // hybrid boot
  CHECK(hybrid_starts_online(0, false), "unknown AP: online even with timeout 0");
  CHECK(!hybrid_starts_online(0, true), "known AP, timeout 0: straight to low power");
  CHECK(hybrid_starts_online(1800000, true), "timeout > 0: online");
}

// Group time_of_day + UTC offset in SettingsPacket::reserved, and the time-of-day anchoring math.
static void test_tod_encoding() {
  TodSettings t, u;
  CHECK(!tod_decode(0, &u), "reserved 0 (older firmware) = not set");
  for (int m = UTC_OFFSET_MIN; m <= UTC_OFFSET_MAX; m += 15)
    for (int on = 0; on < 2; on++) {
      t.on = on;
      t.offset_min = m;
      uint16_t r = tod_encode(t);
      CHECK((r & TOD_SET) && tod_decode(r, &u) && u == t, "round trip %d %d", on, m);
    }
  t.on = false;
  t.offset_min = UTC_OFFSET_MIN;
  CHECK(tod_encode(t) != 0, "-12:00 off is not 'not set'");
  t.offset_min = 841;
  CHECK(tod_encode(t) == 0, "out of range -> not set");
  t.offset_min = -721;
  CHECK(tod_encode(t) == 0, "out of range -> not set");
  CHECK(!tod_decode(TOD_SET | 2000, &u), "decoded offset out of range rejected");
  t.on = true;
  t.offset_min = 480;
  CHECK(tod_encode(t) == (0x8000 | 0x4000 | 1200), "layout: set, on, +08:00 = 480 + 720");
  // adopting: the packet's values, or ours for a packet from older firmware
  TodSettings local;
  local.on = true;
  local.offset_min = 330;
  TodSettings a = tod_adopt(0, local);
  CHECK(a == local, "reserved 0 keeps the local flag and offset");
  TodSettings g;
  g.on = false;
  g.offset_min = -180;
  CHECK(tod_adopt(tod_encode(g), local) == g, "a set packet replaces both");
  // the field sits where v1 had `reserved` (offset 6), so a v1 record keeps it
  CHECK(offsetof(SettingsPacket, tod) == 6 && offsetof(SettingsPacketV1, tod) == 6, "tod at offset 6");
}

static void test_tod_math() {
  const int64_t S = 1000000;
  // 2026-12-21 00:00:00 UTC = 1797811200
  const int64_t midnight = 1797811200;
  CHECK(time_of_day_us(midnight, 0, 0) == 0, "UTC midnight");
  CHECK(time_of_day_us(midnight, 0, 480) == 8 * 3600 * S, "+08:00 -> 08:00");
  CHECK(time_of_day_us(midnight + 3600, 250000, -300) == 20 * 3600 * S + 250000, "-05:00 wraps back to 20:00");
  CHECK(time_of_day_us(midnight + 16 * 3600, 0, 480) == 0, "16:00 UTC +08:00 = midnight");
  CHECK(time_of_day_us(midnight - 1, 999999, 0) == DAY_US - 1, "last µs of the day");
  CHECK(time_of_day_us(midnight + 13 * 3600, 0, 840) == 3 * 3600 * S, "+14:00 wraps forward");
  CHECK(time_of_day_us(midnight, 0, 345) == (5 * 3600 + 45 * 60) * S, "+05:45");

  int64_t net = 5000 * S, origin = 0, d = 0, no;
  int64_t tod = 12 * 3600 * S;
  // exact: origin = net - tod
  CHECK(!tod_check(net, tod, tod_origin(net, tod), Rate::FPS_25, &no, &d) && d == 0, "anchored: no change");
  // 2-frame threshold (25 fps: 40 ms frame)
  origin = tod_origin(net, tod);
  CHECK(!tod_check(net, tod, origin + 80000, Rate::FPS_25, &no, &d) && d == -80000, "2 frames off: kept");
  CHECK(tod_check(net, tod, origin + 80001, Rate::FPS_25, &no, &d) && no == origin, "> 2 frames: re-anchored");
  CHECK(tod_check(net, tod, origin - 100000, Rate::FPS_30, &no, &d) && no == origin && d == 100000, "behind");
  // diff mod day: an origin a day (or days) away is the same timecode
  CHECK(!tod_check(net, tod, origin + 3 * DAY_US + 1000, Rate::FPS_25, &no, &d) && d == -1000, "mod day");
  // the shorter way around midnight: 23:59:59 vs 00:00:01
  int64_t t1 = DAY_US - S;
  int64_t o1 = tod_origin(net, 1 * S);  // timecode says 00:00:01
  CHECK(tod_check(net, t1, o1, Rate::FPS_25, &no, &d) && d == 2 * S, "across midnight: +2 s, not -24 h");
  CHECK(!tod_check(net, t1, no, Rate::FPS_25, &no, &d), "then anchored");
  // half a day: folded into (-12 h, +12 h]
  tod_check(net, 0, tod_origin(net, DAY_US / 2), Rate::FPS_25, &no, &d);
  CHECK(d == DAY_US / 2, "12 h exactly stays +12 h");

  // revision = UNIX minutes beats manual revisions
  CHECK(tod_revision(5, midnight) == (uint32_t) (midnight / 60), "minutes win over a small counter");
  uint32_t big = (uint32_t) (midnight / 60) + 10;
  CHECK(tod_revision(big, midnight) == big, "never goes back");
  SettingsPacket anchored = {}, manual = {};
  anchored.rev = tod_revision(3, midnight);
  manual.rev = 40;  // a node that missed the anchoring but made 40 changes
  CHECK(settings_newer(anchored, manual), "anchoring change wins");
}

// A small model of the device's settings sync + tod_check_ (ltc_device_status.cpp):
// two anchoring nodes with the same offset converge, a node never anchors
// while the group's time_of_day is off.
struct TodNode {
  uint32_t id;
  SettingsPacket s{};
  TodSettings tod;
  int anchors = 0;
  void adopt(const SettingsPacket &p) {
    if (p.author == id || !settings_newer(p, s)) return;
    tod = tod_adopt(p.tod, tod);
    s = p;
    s.tod = tod_encode(tod);
  }
  void local_change(SettingsPacket p) {
    p.rev = s.rev + 1;
    p.author = id;
    adopt_local(p);
  }
  void adopt_local(const SettingsPacket &p) {
    tod = tod_adopt(p.tod, tod);
    s = p;
    s.tod = tod_encode(tod);
  }
  // net and utc: this node's view (clocks may differ by a few ms)
  void check(int64_t net, int64_t utc_us) {
    if (!tod.on) return;
    int64_t tod_us = time_of_day_us(utc_us / 1000000, (int32_t) (utc_us % 1000000), tod.offset_min);
    int64_t no, d;
    if (!tod_check(net, tod_us, s.origin, (Rate) s.rate, &no, &d)) return;
    SettingsPacket p = s;
    p.origin = no;
    local_change(p);
    s.rev = tod_revision(s.rev, utc_us / 1000000);
    anchors++;
  }
};

static void test_tod_converge() {
  const int64_t S = 1000000, utc0 = 1797811200LL * S + 123456;
  TodSettings on8;
  on8.on = true;
  on8.offset_min = 480;
  TodNode a, b;
  a.id = 1;
  b.id = 2;
  a.tod = b.tod = on8;
  for (TodNode *n : {&a, &b}) {
    n->s.rate = (uint8_t) Rate::FPS_25;
    n->s.tod = tod_encode(n->tod);
  }
  // both anchor in the same minute (b's SNTP 5 ms off), then exchange packets every minute
  for (int min = 0; min < 30; min++) {
    int64_t net = 1000 * S + min * 60 * S, utc = utc0 + min * 60 * S;
    a.check(net, utc);
    b.check(net, utc + 5000);
    SettingsPacket pa = a.s, pb = b.s;
    a.adopt(pb);
    b.adopt(pa);
  }
  CHECK(a.s.origin == b.s.origin && a.s.rev == b.s.rev && a.s.author == b.s.author, "converged on one packet");
  CHECK(a.anchors + b.anchors <= 2, "no ping-pong (%d anchors)", a.anchors + b.anchors);
  int64_t tc = 1000 * S + 29 * 60 * S - a.s.origin;  // timecode at the last check
  int64_t want = time_of_day_us(utc0 / S + 29 * 60, (int32_t) (utc0 % S), 480);
  CHECK(std::llabs(tc - want) <= 80000, "timecode = time of day +08:00");

  // group time_of_day off: a node never anchors; on (adopted): it anchors
  TodNode c;
  c.id = 3;
  c.tod.on = true;
  c.tod.offset_min = 480;
  c.s.rate = (uint8_t) Rate::FPS_25;
  SettingsPacket off = a.s;
  TodSettings t = on8;
  t.on = false;
  off.tod = tod_encode(t);
  off.rev += 1;
  c.adopt(off);
  CHECK(!c.tod.on, "group switch off adopted");
  int64_t kept = c.s.origin;
  c.check(5000 * S, utc0 + 3 * 3600 * S);
  CHECK(c.anchors == 0 && c.s.origin == kept, "off: never anchors, the last origin stays");
  SettingsPacket on = c.s;
  on.tod = tod_encode(on8);
  on.rev += 1;
  on.author = 9;
  c.adopt(on);
  c.check(5000 * S, utc0 + 3 * 3600 * S);
  CHECK(c.tod.on && c.anchors == 1, "on: anchors");
  // a packet from older firmware (reserved 0) keeps the local flag and offset
  SettingsPacket old = c.s;
  old.tod = 0;
  old.rev += 1;
  old.author = 10;
  c.adopt(old);
  CHECK(c.tod == on8 && c.s.tod == tod_encode(on8), "older firmware: local values kept and re-sent");
}

// A small model of the device's AP-restart handling (#11: ltc_device_settings.cpp
// tsf_window_ / settings_loop_ with OriginEpoch): nodes measure the TSF step at
// their own windows and hear each other's packets in between.
struct EpNode {
  uint32_t id;
  SettingsPacket s{};
  OriginEpoch ep;
  int64_t err = 0;     // this node's free-run error against the AP (µs)
  bool stepped = false;  // its clock has seen the new TSF
  int reanchors = 0;
  void local_change(SettingsPacket p, uint32_t min_rev = 0) {
    p.rev = s.rev + 1;
    if (p.rev < min_rev) p.rev = min_rev;
    p.author = id;
    s = p;
  }
  void adopt(SettingsPacket p) {
    if (p.author == id || !settings_newer(p, s)) return;
    switch (ep.on_adopt(&p, s)) {
      case OriginEpoch::Adopt::PLAIN:
      case OriginEpoch::Adopt::AHEAD: s = p; break;
      case OriginEpoch::Adopt::CONVERT: local_change(p, p.rev + 1); break;
    }
  }
  // a window: before the restart no step; the first one after it measures J
  void window(bool restarted, int64_t true_jump) {
    int64_t j = 0;
    if (restarted && !stepped) {
      j = true_jump - err;
      stepped = true;
    }
    SettingsPacket out;
    if (ep.on_window(s, j, &out) == OriginEpoch::Window::REANCHOR) {
      local_change(out);
      reanchors++;
    }
  }
  // timecode (µs since 00:00:00:00) at true time t; old TSF = t + T0 (free-run
  // error err), new TSF = t - tr (just synced, no error)
  int64_t tc(int64_t t, int64_t T0, int64_t tr) const {
    int64_t net = stepped ? t - tr : t + T0 + err;
    return net - s.origin;
  }
};

static void test_ap_restart() {
  const int64_t S = 1000000, T0 = 7200 * S, tr = 9000 * S;
  const int64_t J = -(tr + T0);  // the TSF goes back to 0 at tr
  EpNode a, b, c;
  a.id = 1; b.id = 2; c.id = 3;
  a.err = 300; b.err = -200; c.err = 800;
  for (EpNode *n : {&a, &b, &c}) {
    n->s.origin = -3600 * S;
    n->s.rev = 4;
    n->s.author = 9;
    n->ep.reset(0);
  }
  int64_t t = tr + 60 * S;
  int64_t before[3] = {a.tc(t, T0, tr), b.tc(t, T0, tr), c.tc(t, T0, tr)};
  // A measures first and broadcasts; B hears it before its own window (ahead), C measures on its own
  a.window(true, J);
  CHECK(a.s.epoch == 1 && a.s.rev == 5 && a.reanchors == 1, "A re-anchors: epoch 1, rev + 1");
  CHECK(std::llabs(a.tc(t, T0, tr) - before[0]) == 0, "A's timecode continues exactly");
  b.adopt(a.s);
  CHECK(b.ep.ahead() && b.s.origin == a.s.origin, "B adopts A's origin ahead of its clock");
  b.window(true, J);
  CHECK(!b.ep.ahead() && b.reanchors == 0 && b.s.origin == a.s.origin, "B's step: already moved, not again");
  c.window(true, J);
  CHECK(c.reanchors == 1 && c.s.rev == 5, "C re-anchors on its own (same rev as A)");
  for (int round = 0; round < 3; round++)
    for (EpNode *x : {&a, &b, &c})
      for (EpNode *y : {&a, &b, &c}) y->adopt(x->s);
  CHECK(a.s.origin == b.s.origin && b.s.origin == c.s.origin && a.s.rev == c.s.rev, "one winning origin (author C)");
  CHECK(a.s.author == 3 && a.ep.clock_epoch() == 1 && c.ep.clock_epoch() == 1, "tie broken by author, epoch 1");
  for (int i = 0; i < 3; i++) {
    EpNode *n = i == 0 ? &a : i == 1 ? &b : &c;
    CHECK(std::llabs(n->tc(t, T0, tr) - before[i]) <= 1000, "node %d timecode continues within its drift (%lld us)", i,
          (long long) (n->tc(t, T0, tr) - before[i]));
  }
  // the nodes still agree with each other within the drift of the winner
  CHECK(std::llabs(a.tc(t, T0, tr) - b.tc(t, T0, tr)) <= 1100, "A and B together");

  // D missed the restart but made changes since (higher revision, old epoch)
  EpNode d;
  d.id = 4;
  d.s = c.s;
  d.s.epoch = 0;
  d.s.origin = -3600 * S;  // the old timeline's origin
  d.s.rev = 20;
  d.s.rate = 1;  // a change D made
  d.ep.reset(0);
  a.adopt(d.s);
  CHECK(a.s.rev == 21 && a.s.author == 1 && a.s.epoch == 1 && a.s.rate == 1, "A takes D's change, re-issued above it");
  CHECK(a.s.origin == -3600 * S + (J - a.err), "D's origin moved by A's step");
  d.adopt(a.s);
  CHECK(d.ep.ahead(), "D is behind the group's timeline");
  d.window(true, J);
  CHECK(d.reanchors == 0 && d.s.origin == a.s.origin && d.ep.clock_epoch() == 1, "D catches up without moving it again");

  // E boots after the restart (restored epoch 0, clock already on the new TSF): no step, takes the epoch
  EpNode e;
  e.id = 5;
  e.s = d.s;
  e.s.epoch = 0;
  e.s.rev = 1;
  e.ep.reset(0);
  e.stepped = true;
  e.adopt(a.s);
  e.window(true, J);
  CHECK(e.reanchors == 0 && e.ep.clock_epoch() == 1 && !e.ep.ahead(), "late boot: epoch taken, nothing moved");
  // a second restart later: E moves the origin itself (epoch 2)
  e.stepped = false;
  e.window(true, -5 * S);
  CHECK(e.reanchors == 1 && e.s.epoch == 2, "next restart: epoch 2");
  CHECK(epoch_after(0, 0xFFFF) && !epoch_after(0xFFFF, 0), "epoch wraps");
}

// #59: received settings are range-checked, a beacon's rate too
static void test_settings_ranges() {
  SettingsPacket p = {};
  p.magic = SETTINGS_MAGIC; p.version = SETTINGS_VERSION; p.group = 1; p.rate = 1;
  p.resync_ms = 600000; p.online_ms = 1800000; p.after_change_ms = 120000;
  CHECK(settings_valid(p, 1), "defaults valid");
  p.resync_ms = 1;
  CHECK(!settings_valid(p, 1), "resync 1 ms rejected");
  p.resync_ms = MIN_RESYNC_MS - 1;
  CHECK(!settings_valid(p, 1), "resync below 1 min rejected");
  p.resync_ms = 0;
  CHECK(settings_valid(p, 1), "resync 0 (never) ok");
  p.resync_ms = MAX_DURATION_MS + 1;
  CHECK(!settings_valid(p, 1), "resync above 24 h rejected");
  p.resync_ms = 600000;
  p.online_ms = MAX_DURATION_MS + 1;
  CHECK(!settings_valid(p, 1), "online time above 24 h rejected");
  p.online_ms = 0;
  p.tod = 0x1234;  // no "set" bit but not 0: garbage
  CHECK(!settings_valid(p, 1), "undecodable tod rejected");
  p.tod = TOD_SET | 2000;  // offset out of range
  CHECK(!settings_valid(p, 1), "tod offset out of range rejected");
  TodSettings t;
  t.on = true;
  t.offset_min = 480;
  p.tod = tod_encode(t);
  CHECK(settings_valid(p, 1), "a valid tod");
  BeaconPairer bp;
  Beacon b = bcn(1, 0, 0);
  b.rate = 4;
  int64_t l, n;
  bp.on_beacon(b, 1000, &l, &n);
  CHECK(!bp.have_info(), "beacon with rate 4 ignored");
}

// #59: 29.97 DF + time_of_day over several days. The DF timecode day is 86.4 ms
// shorter than 24 h; the fold by the timecode day moves the origin once a
// day (just after midnight), so the label stays within ~3 frames of the
// time of day instead of drifting 86 ms per day.
static int64_t tod_label_err_us(int64_t net, int64_t origin, int64_t tod_us, Rate r) {
  int64_t k = (int64_t) std::floor((double) (net - origin) / frame_period_us(r));
  Timecode tc = frames_to_timecode(k, r);
  RateInfo i = rate_info(r);
  int64_t lab = ((int64_t) tc.hours * 3600 + tc.minutes * 60 + tc.seconds) * 1000000LL +
                (int64_t) llround(tc.frames * 1e6 / i.nominal);
  int64_t d = ((lab - tod_us) % DAY_US + DAY_US) % DAY_US;
  if (d > DAY_US / 2) d -= DAY_US;
  return d;
}

static void test_tod_multiday() {
  CHECK(timecode_day_us(Rate::FPS_2997_DF) == 86399913600LL, "DF timecode day = 86399.9136 s");
  CHECK(timecode_day_us(Rate::FPS_25) == DAY_US && timecode_day_us(Rate::FPS_24) == DAY_US &&
            timecode_day_us(Rate::FPS_30) == DAY_US,
        "other rates: 24 h");
  const int64_t S = 1000000, M = 60 * S;
  const int64_t utc0 = 1797811200LL * S + 12 * 3600 * S;  // noon UTC
  for (Rate r : {Rate::FPS_2997_DF, Rate::FPS_25}) {
    int64_t net0 = 123456789;
    int64_t origin = tod_origin(net0, time_of_day_us(utc0 / S, 0, 0));
    int anchors = 0;
    int64_t worst = 0, day_worst[3] = {0, 0, 0};
    for (int64_t m = 1; m <= 3 * 1440; m++) {
      int64_t net = net0 + m * M, utc = utc0 + m * M;
      int64_t tod = time_of_day_us(utc / S, (int32_t) (utc % S), 0);
      int64_t no, d;
      if (tod_check(net, tod, origin, r, &no, &d)) {
        origin = no;
        anchors++;
      }
      int64_t e = std::llabs(tod_label_err_us(net, origin, tod, r));
      if (e > worst) worst = e;
      int day = (int) ((m - 1) / 1440);
      if (e > day_worst[day]) day_worst[day] = e;
    }
    if (r == Rate::FPS_2997_DF) {
      // DF labels run up to 2 frames behind within a minute and 86 ms ahead by the end of a day
      CHECK(anchors == 3, "DF: one re-anchor per day over 3 days (%d)", anchors);
      CHECK(worst <= 200000, "DF: label near the time of day (worst %lld us)", (long long) worst);
      CHECK(day_worst[2] - day_worst[0] <= 20000, "DF: no drift from day to day (%lld -> %lld us)",
            (long long) day_worst[0], (long long) day_worst[2]);
    } else {
      CHECK(anchors == 0 && worst <= 40000, "25 fps: never re-anchored, within a frame (%d, %lld us)", anchors,
            (long long) worst);
    }
  }
}

// #59: times since boot wrap after 49.7 days; the schedule keeps going
static void test_sched_wrap() {
  using namespace ltc_sched;
  CHECK(NodeSchedule::at(NodeSchedule::NEVER) == 0 && NodeSchedule::at(5) == 5, "no planned time is NEVER");
  NodeSchedule s;
  s.cal_idx = 3;
  uint32_t t = 0xFFFFF000u;  // 49.7 days after boot, 4 s before the wrap
  uint32_t nxt = s.after_success(t, 600000, false);
  CHECK(nxt == t + 600000u && nxt < t, "next window wraps past 2^32 (%u)", nxt);
  CHECK(!window_due(t + 1000, false, nxt, false), "not due before it");
  CHECK(!window_due(5000, false, nxt, false), "not due after the wrap but before it");
  CHECK(window_due(nxt, false, nxt, false) && window_due(nxt + 1, false, nxt, false), "due at and after it");
  CHECK(!window_due(nxt, false, NodeSchedule::NEVER, false), "NEVER stays never");
  CHECK(window_due(0x80000005u, false, 0x80000000u, false), "due also past 24.8 days");
  // a window open across the wrap ends on time
  uint32_t st = 0xFFFFFF00u, end = st + 3000;
  CHECK(!window_should_end(st + 100, st, end, 0, 0, false), "open across the wrap");
  CHECK(window_should_end(end, st, end, 0, 0, false), "ends at its planned end after the wrap");
  CHECK(first_window_after_wifi_off(0xFFFFFF00u, 0xFFFFFF10u) == 0xFFFFFF00u + BOOT_WIFI_OFF_MARGIN_MS,
        "first window after the margin, across the wrap");
  CHECK(first_window_after_wifi_off(10, NodeSchedule::NEVER) == NodeSchedule::NEVER, "NEVER kept");
  CHECK(next_window_ok(0xFFFFFF00u, NodeSchedule::NEVER, true) == 0xFFFFFF00u + AUDIO_RESYNC_MS, "audio across the wrap");
}

// #17: an auto receiver without an AP name searches for a base channel by channel
static void test_hop_for_base() {
  using namespace ltc_sched;
  CHECK(hop_for_base(true, true, false, false), "auto receiver, no AP name, low power: hops");
  CHECK(!hop_for_base(true, true, true, false), "AP name known: scans for the AP instead");
  CHECK(!hop_for_base(true, false, false, false), "source ap: no hop");
  CHECK(!hop_for_base(false, true, false, false), "base: no hop");
  CHECK(!hop_for_base(true, true, false, true), "online: the connection decides");
  uint8_t ch = 6;
  for (int i = 0; i < 13; i++) ch = next_channel(ch);
  CHECK(ch == 6 && next_channel(13) == 1 && next_channel(1) == 2 && next_channel(0) == 1, "1..13 round");
}

// #59: Engine (frame scheduling) on a reference clock (net = local)
static void test_engine() {
  const double p30 = frame_period_us(Rate::FPS_30);
  Engine e;
  e.clock().set_reference(true);
  e.set_depth(4);
  e.set_timebase(Rate::FPS_30, 0);
  int64_t start;
  CHECK(e.plan_start(1000000, 5000, &start), "plan_start with a valid clock");
  CHECK(std::fabs((double) start - std::ceil((1005000.0) / p30) * p30) < 1.0, "starts on a frame boundary");
  QueuedFrame qf;
  for (int i = 0; i < e.depth(); i++) e.next_frame(&qf);
  CHECK(e.in_flight() == 4, "depth frames queued");
  // frames finish exactly on time: locks after lock_frames
  double t = (double) start;
  for (int i = 0; i < e.lock_frames + 5; i++) {
    t += p30;
    e.on_frame_done((int64_t) llround(t));
    e.next_frame(&qf);
  }
  CHECK(e.stats().locked && std::fabs(e.stats().last_err_us) < 1.0, "locked on time (err %.1f)", e.stats().last_err_us);
  // origin step at the same rate: whole frames relabelled, no restart
  int64_t idx_before = qf.index;
  uint32_t jumps = e.stats().jumps;
  e.set_timebase(Rate::FPS_30, (int64_t) llround(10 * p30));  // origin 10 frames later
  CHECK(!e.restart_pending(), "same rate: no restart");
  t += p30;
  e.on_frame_done((int64_t) llround(t));
  e.next_frame(&qf);
  CHECK(e.stats().jumps == jumps + 1 && !e.stats().locked, "relabelled (jump counted, unlocked)");
  CHECK(qf.index == idx_before + 1 - 10, "frame index moved back by 10 (%lld)", (long long) (qf.index - idx_before));
  CHECK(std::fabs(e.stats().last_err_us) < 1.0, "remainder slewed: on time again");
  // unlock on a large error, lock again only after lock_frames good frames
  for (int i = 0; i < e.lock_frames; i++) {
    t += p30;
    e.on_frame_done((int64_t) llround(t));
    e.next_frame(&qf);
  }
  CHECK(e.stats().locked, "locked again");
  t += p30 + 3000;  // 3 ms late (> unlock_us, < half a frame)
  e.on_frame_done((int64_t) llround(t));
  e.next_frame(&qf);
  CHECK(!e.stats().locked, "3 ms error unlocks");
  // rate change: restart pending, the stream drains
  e.set_timebase(Rate::FPS_25, 0);
  CHECK(e.restart_pending(), "rate change -> restart_pending");
  int fl = e.in_flight();
  for (int i = 0; i < fl; i++) e.on_frame_done((int64_t) llround(t += p30));
  CHECK(e.in_flight() == 0, "drained");
  CHECK(e.plan_start((int64_t) t, 5000, &start) && !e.restart_pending(), "restarted at the new rate");
  // underflow: nothing queued when a frame finishes -> unlocked
  Engine u;
  u.clock().set_reference(true);
  u.set_timebase(Rate::FPS_25, 0);
  u.plan_start(0, 5000, &start);
  u.next_frame(&qf);
  u.on_frame_done(start + 40000);
  CHECK(u.in_flight() == 0 && !u.stats().locked, "underflow: not locked");
  // segment widths: DF and 24 fps frames last their period, half bits 1/160 of it
  for (Rate r : {Rate::FPS_2997_DF, Rate::FPS_24}) {
    Engine g;
    g.clock().set_reference(true);
    g.set_timebase(r, 0);
    g.plan_start(0, 5000, &start);
    double per = frame_period_us(r), total = 0;
    int bad = 0;
    for (int f = 0; f < 300; f++) {
      g.next_frame(&qf);
      for (int i = 0; i < qf.nseg; i++) {
        total += qf.seg[i].ticks;
        double half = per * 10.0 / 160.0;
        if (std::fabs(qf.seg[i].ticks - half) > 1.0 && std::fabs(qf.seg[i].ticks - 2 * half) > 1.0) bad++;
      }
      g.on_frame_done(start + (int64_t) llround((f + 1) * per));
    }
    CHECK(bad == 0, "%s: every segment a half or a whole bit (%d bad)", fps_name_for_test(r), bad);
    CHECK(std::fabs(total - 300 * per * 10.0) <= 1.0, "%s: 300 frames = 300 periods (%.1f ticks off)",
          fps_name_for_test(r), total - 300 * per * 10.0);
    if (r == Rate::FPS_2997_DF) CHECK(qf.tc.drop, "DF frames carry the drop flag");
  }
}

int main() {
  test_settings_ranges();
  test_tod_multiday();
  test_sched_wrap();
  test_engine();
  test_hop_for_base();
  test_ap_restart();
  test_tod_encoding();
  test_tod_math();
  test_tod_converge();
  test_settings();
  test_settings_edges();
  test_beacon_pairer();
  test_sync_clock_jump();
  test_schedule();
  test_timecode();
  test_frame_vs_libltc();
  test_biphase();
  test_temp_model();
  test_temp_model_range();
  test_window_early_end();
  test_sync_clock_temp_swing();
  printf(failures ? "test_core: %d FAILURES\n" : "test_core: all passed\n", failures);
  return failures ? 1 : 0;
}
