// Unit tests for ltc_core.h, cross-checked against libltc (x42/libltc).
#include "../components/ltc_gen/ltc_core.h"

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
  CHECK(sizeof(SettingsPacket) == 36, "settings packet size %d", (int) sizeof(SettingsPacket));
  SettingsPacket a = {}, b = {};
  a.rev = 3; a.author = 1;
  b.rev = 2; b.author = 9;
  CHECK(settings_newer(a, b) && !settings_newer(b, a), "revision ordering");
  b.rev = 3;
  CHECK(settings_newer(b, a) && !settings_newer(a, b), "author tie-break");
  // raw ESP-NOW action frame
  uint8_t f[39 + 36 + 4] = {0};
  f[0] = 0xD0; f[24] = 127; f[25] = 0x18; f[26] = 0xFE; f[27] = 0x34;
  f[32] = 221; f[33] = 5 + 36; f[34] = 0x18; f[35] = 0xFE; f[36] = 0x34; f[37] = 4; f[38] = 1;
  a.magic = SETTINGS_MAGIC; a.version = SETTINGS_VERSION; a.group = 77; a.rate = 1;
  memcpy(f + 39, &a, sizeof a);
  const uint8_t *body;
  int n = espnow_payload(f, sizeof f, &body);
  CHECK(n == 36 && settings_valid(*(const SettingsPacket *) body, 77), "espnow parse");
  CHECK(!settings_valid(*(const SettingsPacket *) body, 78), "group filter");
  f[37] = 5;
  CHECK(espnow_payload(f, sizeof f, &body) < 0, "reject non-espnow vendor frame");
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
  CHECK(p.take_session_changed(), "first beacon starts a session");
  CHECK(p.on_beacon(bcn(7, 1, 500), 2000, &l, &n) && l == 1000 && n == 500, "pair seq 0 rx with seq 1 follow-up");
  CHECK(!p.on_beacon(bcn(7, 2, 0), 3000, &l, &n), "prev_tx 0 = unknown, no pair");
  CHECK(!p.on_beacon(bcn(7, 4, 900), 5000, &l, &n), "missed seq 3: no pair");
  CHECK(p.on_beacon(bcn(7, 5, 1100), 6000, &l, &n) && l == 5000 && n == 1100, "pairs again after a loss");
  CHECK(!p.take_session_changed(), "same session");
  CHECK(!p.on_beacon(bcn(9, 6, 1300), 7000, &l, &n), "new session: history cleared, no pair");
  CHECK(p.take_session_changed(), "session change reported");
  CHECK(p.on_beacon(bcn(9, 7, 1500), 8000, &l, &n) && l == 7000, "pairs within the new session");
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
  CHECK(hybrid_starts_online(0, false), "unknown hotspot: online even with timeout 0");
  CHECK(!hybrid_starts_online(0, true), "known hotspot, timeout 0: straight to low power");
  CHECK(hybrid_starts_online(1800000, true), "timeout > 0: online");
}

int main() {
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
