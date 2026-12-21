// Host tests for audio_core.h: packet format, timeline, jitter buffer, loss
// concealment, resampler / phase control and an end-to-end channel simulation.
// The numbers printed here are quoted in docs/dev/audio-reference.md.
#include "../components/ltc_gen/audio_core.h"

#include <algorithm>
#include <cstdio>
#include <random>
#include <vector>

using namespace audio_core;

static int failures = 0;
#define CHECK(cond, ...)                          \
  do {                                            \
    if (!(cond)) {                                \
      failures++;                                 \
      printf("FAIL %s:%d: ", __FILE__, __LINE__); \
      printf(__VA_ARGS__);                        \
      printf("\n");                               \
    }                                             \
  } while (0)

static const int B = 896, CH = 2;
static const double FS = 48000.0;
static const double PI = 3.14159265358979323846;
typedef JitterBuffer<8, B, CH> JB;
typedef Playout<8, B, CH, 4096> PO;

static int16_t sine_at(int64_t idx, double f, double amp) {
  return (int16_t) std::lround(amp * std::sin(2 * PI * f * (double) idx / FS));
}
static void fill_sine(int64_t first, double f, double amp, int16_t *out) {
  for (int i = 0; i < B; i++) {
    int16_t v = sine_at(first + i, f, amp);
    out[i * CH] = v;
    out[i * CH + 1] = v;
  }
}

// ---------------------------------------------------------------------------
static void test_packet() {
  Config cfg;
  CHECK(cfg.samples_per_packet() == 896, "default 7 x 128 samples");
  CHECK(std::fabs(cfg.packet_period_us() - 18666.67) < 0.01, "18.67 ms");
  CHECK(fits_espnow(1, SBC_PACKET_BYTES, SBC_PACKET_BYTES), "default fits ESP-NOW v2");
  CHECK(!fits_espnow(2, SBC_PACKET_BYTES, SBC_PACKET_BYTES), "2 copies do not fit");
  CHECK(packet_size(1, 644, 644) == 1326, "default packet = 1326 B");

  for (int red = 0; red <= MAX_RED; red++) {
    Packetizer<700> pk;
    cfg.redundancy = (uint8_t) red;
    pk.start(cfg, 0xABCDEF01, 0, 0x5EED1234);
    std::vector<std::vector<uint8_t>> pay;
    for (int n = 0; n < 6; n++) {
      std::vector<uint8_t> p(644 - n);  // different lengths on purpose
      for (size_t i = 0; i < p.size(); i++) p[i] = (uint8_t) (n * 31 + i);
      pay.push_back(p);
      std::vector<uint8_t> buf(4000);
      size_t len = pk.make(p.data(), p.size(), buf.data(), buf.size());
      CHECK(len > 0, "build %d", n);
      PacketView v;
      CHECK(packet_parse(buf.data(), len, v), "parse red=%d n=%d", red, n);
      int expect_red = std::min(red, n);
      CHECK(v.hdr.red_count == expect_red, "red_count %d vs %d", v.hdr.red_count, expect_red);
      CHECK(v.hdr.seq == (uint32_t) n && v.hdr.session == 0xABCDEF01, "seq/session");
      CHECK(v.hdr.group == 0x5EED1234 && v.hdr.version == 2, "sync group carried (v2, #2)");
      CHECK(v.hdr.first_sample == (uint64_t) n * 896, "first_sample");
      CHECK((v.hdr.flags & FLAG_START) == (n == 0 ? FLAG_START : 0), "start flag");
      CHECK(v.main_len == p.size() && !memcmp(v.main, p.data(), p.size()), "main payload");
      for (int k = 1; k <= v.hdr.red_count; k++) {
        const std::vector<uint8_t> &q = pay[n - k];
        CHECK(v.red_len[k - 1] == q.size() && !memcmp(v.red[k - 1], q.data(), q.size()), "red %d payload", k);
        CHECK(v.first_sample_of(k) == (int64_t) (n - k) * 896, "red %d first sample", k);
      }
    }
  }

  // bounds / malformed
  Packetizer<700> pk;
  cfg.redundancy = 1;
  pk.start(cfg, 7, 0);
  std::vector<uint8_t> pay(644, 0x55), buf(4000), a, b;
  size_t l0 = pk.make(pay.data(), pay.size(), buf.data(), buf.size());
  a.assign(buf.begin(), buf.begin() + l0);
  size_t l1 = pk.make(pay.data(), pay.size(), buf.data(), buf.size());
  b.assign(buf.begin(), buf.begin() + l1);
  PacketView v;
  CHECK(l1 == 1326, "second packet 1326 B, got %zu", l1);
  CHECK(!packet_parse(b.data(), 0, v) && !packet_parse(nullptr, 100, v), "empty / null");
  for (size_t n = 0; n < b.size(); n += 37) CHECK(!packet_parse(b.data(), n, v), "truncated %zu", n);
  CHECK(!packet_parse(b.data(), b.size() - 1, v), "one byte short");
  std::vector<uint8_t> t = b;
  t.push_back(0);
  CHECK(!packet_parse(t.data(), t.size(), v), "trailing byte");
  t = b;
  t[0] ^= 1;
  CHECK(!packet_parse(t.data(), t.size(), v), "bad magic");
  t = b;
  t[4] = 9;
  CHECK(!packet_parse(t.data(), t.size(), v), "bad version");
  t = b;
  t[28] = 9;  // red_count > MAX_RED
  CHECK(!packet_parse(t.data(), t.size(), v), "red_count too large");
  t = b;
  t[30] = 0xFF;
  t[31] = 0xFF;  // main_len beyond buffer
  CHECK(!packet_parse(t.data(), t.size(), v), "main_len beyond buffer");
  t = b;
  t[36] = 0xFF;
  t[37] = 0xFF;  // red_len beyond buffer
  CHECK(!packet_parse(t.data(), t.size(), v), "red_len beyond buffer");
  CHECK(packet_parse(a.data(), a.size(), v) && v.hdr.red_count == 0, "first packet has no copy");
  uint8_t small[100];
  CHECK(pk.make(pay.data(), pay.size(), small, sizeof small) == 0, "cap too small -> 0");
  std::vector<uint8_t> big(701);
  CHECK(pk.make(big.data(), big.size(), buf.data(), buf.size()) == 0, "payload > MAXPAY -> 0");
  PacketIn bad;
  bad.red_count = 1;
  bad.first_sample = 0;  // copy of a packet before the start
  CHECK(packet_build(bad, buf.data(), buf.size()) == 0, "red copy before stream start rejected");
}

// ---------------------------------------------------------------------------
static void test_timeline() {
  Timeline tl;
  tl.origin_net_us = 1234567;
  tl.rate_hz = 48000;
  CHECK(tl.index_to_net(0) == 1234567, "index 0 = origin");
  CHECK(tl.index_to_net(48000) == 1234567 + 1000000, "one second");
  CHECK(tl.index_to_net(896) == 1234567 + 18667, "one packet (18666.67 us)");
  for (int64_t i : {0LL, 1LL, 895LL, 896LL, 123456789LL, 48000LL * 86400}) {
    CHECK(tl.net_to_index(tl.index_to_net(i)) == i, "round trip %lld", (long long) i);
  }
  CHECK(tl.net_to_index(1234567 - 1) == -1, "before the origin: floor");
  CHECK(tl.index_to_net(-48000) == 1234567 - 1000000, "negative index");
  // 24 h: exact, no drift
  CHECK(tl.index_to_net(48000LL * 86400) - tl.index_to_net(0) == 86400LL * 1000000, "24 h exact");
  CHECK(play_net_us(tl, 896, 50000) == 1234567 + 18667 + 50000, "play time = index time + D");
  CHECK(std::fabs(tl.net_to_index_f(1234567 + 500000.0) - 24000.0) < 1e-9, "fractional");

  // consistent with SyncClock: a reference clock has net == local
  ltc_core::SyncClock sc;
  sc.set_reference(true);
  tl.origin_net_us = 0;
  CHECK(tl.net_to_index((int64_t) sc.to_net(2000000)) == 96000, "SyncClock net time -> index");
}

// ---------------------------------------------------------------------------
static void test_jitter() {
  Timeline tl;
  tl.origin_net_us = 0;
  JB jb;
  jb.set_timeline(tl, 50000);
  std::vector<int16_t> pcm(B * CH, 1), out(B * CH);
  CHECK(jb.put(0, nullptr, 0, false, 0) == JB::Put::INVALID, "not started, no data");
  // blocks that arrive before the first seek are kept
  for (int i = 0; i < B * CH; i++) pcm[i] = 100;
  CHECK(jb.put(0, pcm.data(), B, false, 0) == JB::Put::STORED, "pre-start store");
  jb.seek(0);
  CHECK(jb.stats().stored == 1, "pre-start block survived seek");
  auto blk = [&](int64_t n) { return n * B; };
  CHECK(jb.put(blk(1) + 1, pcm.data(), B, false, 0) == JB::Put::INVALID, "misaligned");
  CHECK(jb.put(blk(1), pcm.data(), B - 1, false, 0) == JB::Put::INVALID, "wrong size");

  // block 0 primary, block 1 only via redundancy (primary lost), block 2 twice
  for (int i = 0; i < B * CH; i++) pcm[i] = 100;
  CHECK(jb.put(blk(0), pcm.data(), B, false, 1000) == JB::Put::DUPLICATE, "b0 already there (pre-start)");
  jb.reset_stats();
  for (int i = 0; i < B * CH; i++) pcm[i] = 200;
  CHECK(jb.put(blk(1), pcm.data(), B, true, 20000) == JB::Put::STORED, "b1 from red");
  for (int i = 0; i < B * CH; i++) pcm[i] = 300;
  CHECK(jb.put(blk(2), pcm.data(), B, false, 30000) == JB::Put::STORED, "b2");
  CHECK(jb.put(blk(2), pcm.data(), B, true, 40000) == JB::Put::DUPLICATE, "b2 dup");
  CHECK(jb.put(blk(3), pcm.data(), B, false, 40000) == JB::Put::STORED, "b3 (will be fetched missing? no)");
  CHECK(jb.put(blk(20), pcm.data(), B, false, 40000) == JB::Put::OVERRUN, "far ahead");
  CHECK(jb.wants(blk(4)) && !jb.wants(blk(5)) && !jb.wants(blk(2)), "wants");
  CHECK(jb.stats().recovered == 1 && jb.stats().duplicates == 1 && jb.stats().overrun == 1, "counters");

  CHECK(jb.fetch(out.data()) && out[0] == 100, "fetch b0");
  CHECK(jb.fetch(out.data()) && out[B * CH - 1] == 200, "fetch b1 (recovered)");
  CHECK(jb.fetch(out.data()) && out[5] == 300, "fetch b2");
  CHECK(jb.fetch(out.data()), "fetch b3");
  // block 4: nothing -> missing; block 5 arrives; block 4 arrives late
  CHECK(!jb.fetch(out.data()), "b4 missing");
  CHECK(jb.put(blk(4), pcm.data(), B, true, 150000) == JB::Put::LATE, "b4 arrives late");
  CHECK(jb.stats().late == 1 && jb.stats().late_max_us == 150000 - (tl.index_to_net(blk(4)) + 50000), "late stats, %lld",
        (long long) jb.stats().late_max_us);
  CHECK(jb.put(blk(4), pcm.data(), B, false, 91000) == JB::Put::DUPLICATE, "second late copy is a duplicate");
  // block 5 never arrives -> lost after it leaves the window
  CHECK(!jb.fetch(out.data()), "b5 missing");
  for (int n = 6; n < 12; n++) {
    jb.put(blk(n), pcm.data(), B, false, 0);
    jb.fetch(out.data());
  }
  CHECK(jb.stats().lost == 1 && jb.stats().late == 1, "b5 lost, b4 late: lost=%u late=%u", jb.stats().lost, jb.stats().late);
  CHECK(jb.put(blk(0), pcm.data(), B, true, 0) == JB::Put::STALE, "old copy is stale");
  CHECK(jb.stats().missing == 2 && jb.stats().on_time == 10, "fetch counts");
}

// ---------------------------------------------------------------------------
// concealment: run a continuous sine through the concealer with chosen losses
struct ConcealResult {
  double max_step = 0, clean_step = 0, min_block_rms = 1e9;
};
static ConcealResult run_conceal(ConcealMode mode, int xfade, double f, const std::vector<int> &lost, int nblocks) {
  const double A = 12000;
  Concealer<B, CH> c;
  ConcealConfig cc;
  cc.mode = mode;
  cc.xfade = xfade;
  c.configure(cc);
  std::vector<int16_t> in(B * CH), out;
  std::vector<int16_t> all;
  for (int n = 0; n < nblocks; n++) {
    fill_sine((int64_t) n * B, f, A, in.data());
    bool miss = std::find(lost.begin(), lost.end(), n) != lost.end();
    out.assign(B * CH, 0);
    c.process(miss ? nullptr : in.data(), out.data());
    all.insert(all.end(), out.begin(), out.end());
  }
  ConcealResult r;
  size_t start = 2 * B;  // skip the start-up fade-in
  for (size_t i = start + 1; i < (size_t) nblocks * B; i++) {
    double d = std::fabs((double) all[i * CH] - all[(i - 1) * CH]);
    r.max_step = std::max(r.max_step, d);
  }
  for (size_t i = start + 1; i < (size_t) nblocks * B; i++) {
    double d = std::fabs(sine_at((int64_t) i, f, A) - (double) sine_at((int64_t) i - 1, f, A));
    r.clean_step = std::max(r.clean_step, d);
  }
  for (int n = 2; n < nblocks; n++) {
    double e = 0;
    for (int i = 0; i < B; i++) e += (double) all[(n * B + i) * CH] * all[(n * B + i) * CH];
    r.min_block_rms = std::min(r.min_block_rms, std::sqrt(e / B));
  }
  return r;
}

static void test_conceal() {
  struct P {
    const char *name;
    std::vector<int> lost;
  };
  std::vector<int> r5, r20, rnd;
  for (int i = 10; i < 15; i++) r5.push_back(i);
  for (int i = 10; i < 30; i++) r20.push_back(i);
  std::mt19937 g(5);
  for (int i = 3; i < 200; i++)
    if (g() % 100 < 8) rnd.push_back(i);
  P pats[] = {{"none", {}}, {"1 block", {10}}, {"2 in a row", {10, 11}}, {"5 in a row", r5}, {"20 in a row", r20}, {"random 8%", rnd}};
  const ConcealMode modes[2] = {ConcealMode::REPEAT_XFADE, ConcealMode::FADE_OUT_IN};
  const char *mn[2] = {"repeat+xfade", "fade out/in "};
  printf("conceal: max sample step / clean sine step (xfade 144 samples = 3 ms), 1 kHz and 4 kHz\n");
  for (double f : {1000.0, 4000.0}) {
    for (int m = 0; m < 2; m++) {
      for (const P &p : pats) {
        ConcealResult r = run_conceal(modes[m], 144, f, p.lost, 200);
        double ratio = r.max_step / r.clean_step;
        printf("  %4.0f Hz %s %-11s step %6.0f clean %6.0f ratio %.3f  min block rms %.0f\n", f, mn[m], p.name, r.max_step,
               r.clean_step, ratio, r.min_block_rms);
        CHECK(ratio <= 1.25, "%s %s step ratio %.3f", mn[m], p.name, ratio);
        // no hard silence: even after 20 lost blocks the output keeps a floor level
        CHECK(r.min_block_rms > 100, "%s %s fell silent (rms %.1f)", mn[m], p.name, r.min_block_rms);
      }
    }
  }
  // crossfade length 2..5 ms stays click free
  for (int x : {96, 144, 240}) {
    for (int m = 0; m < 2; m++) {
      ConcealResult r = run_conceal(modes[m], x, 1000, {10, 11, 40}, 100);
      CHECK(r.max_step / r.clean_step <= 1.25, "xfade %d mode %d ratio %.3f", x, m, r.max_step / r.clean_step);
    }
  }
  // a hard cut for comparison (what happens without concealment: zeros for a lost block)
  {
    std::vector<int16_t> s(B * 100);
    for (size_t i = 0; i < s.size(); i++) s[i] = sine_at((int64_t) i, 1000, 12000);
    for (int i = 10 * B; i < 11 * B; i++) s[i] = 0;
    double mx = 0;
    for (size_t i = 1; i < s.size(); i++) mx = std::max(mx, (double) std::abs(s[i] - s[i - 1]));
    printf("  reference: muting one block gives a step of %.0f (clean %.0f)\n", mx, 12000 * 2 * std::sin(PI * 1000 / FS));
  }
  // first block / start-up: no history -> must not crash, stays silent until real data
  Concealer<B, CH> c;
  c.configure(ConcealConfig());
  std::vector<int16_t> o(B * CH);
  c.process(nullptr, o.data());
  c.process(nullptr, o.data());
  CHECK(c.concealed_blocks == 2, "start-up counts");
}

// ---------------------------------------------------------------------------
// SNR of x against the best-fit sine at frequency f (least squares on sin / cos)
static double sine_snr_db(const std::vector<double> &x, double f, double fs) {
  double ss = 0, cc = 0, sc = 0, xs = 0, xc = 0, xx = 0;
  for (size_t i = 0; i < x.size(); i++) {
    double w = 2 * PI * f * (double) i / fs, s = std::sin(w), c = std::cos(w);
    ss += s * s;
    cc += c * c;
    sc += s * c;
    xs += x[i] * s;
    xc += x[i] * c;
    xx += x[i] * x[i];
  }
  double det = ss * cc - sc * sc;
  double a = (xs * cc - xc * sc) / det, b = (xc * ss - xs * sc) / det;
  double sig = a * xs + b * xc;  // explained energy
  double res = xx - sig;
  return 10 * std::log10(sig / std::max(res, 1e-9));
}

static void test_resampler() {
  // ratio 1.0: identity (with the read position at integer steps)
  {
    Resampler<4096, CH> rs;
    rs.reset(0);
    std::vector<int16_t> in(2000 * CH), out(1500 * CH);
    for (size_t i = 0; i < in.size(); i++) in[i] = (int16_t) (i * 7 - 5000);
    rs.push(in.data(), 2000);
    int n = rs.pull(out.data(), 1500);
    CHECK(n == 1500, "pull n=%d", n);
    CHECK(!memcmp(in.data(), out.data(), 1500 * CH * 2), "ratio 1 is identity");
  }
  // frequency and distortion at +-100 ppm, 10 s of 1 kHz
  for (double ppm : {100.0, -100.0, 0.0, 33.3}) {
    Resampler<4096, CH> rs;
    rs.reset(0);
    rs.set_ratio(1.0 + ppm * 1e-6);
    std::vector<double> y;
    int64_t fed = 0;
    std::vector<int16_t> blk(B * CH), o(256 * CH);
    int64_t total = 10 * 48000;
    while ((int64_t) y.size() < total) {
      int n = rs.pull(o.data(), 256);
      for (int i = 0; i < n; i++) y.push_back(o[i * CH]);
      if (n < 256) {
        fill_sine(fed, 1000, 12000, blk.data());
        rs.push(blk.data(), B);
        fed += B;
      }
    }
    // output frame k reads input position k * ratio: frequency in output frames = f * ratio
    double fexp = 1000.0 * (1.0 + ppm * 1e-6);
    std::vector<double> w(y.begin(), y.begin() + total);
    double snr = sine_snr_db(w, fexp, FS);
    // frequency estimate: best of a few trial offsets around the expectation (+-2 ppm)
    double bestf = fexp, best = snr;
    for (double dppm = -2; dppm <= 2; dppm += 0.5) {
      double s2 = sine_snr_db(w, fexp * (1 + dppm * 1e-6), FS);
      if (s2 > best) best = s2, bestf = fexp * (1 + dppm * 1e-6);
    }
    printf("resampler %+7.1f ppm: 1 kHz -> %.4f Hz (expected %.4f), sine SNR %.1f dB, best-fit offset %+.2f ppm\n", ppm,
           bestf, fexp, snr, (bestf / fexp - 1) * 1e6);
    CHECK(snr > 40, "SNR %.1f dB at %.1f ppm", snr, ppm);
    CHECK(std::fabs(bestf / fexp - 1) < 1e-6, "frequency off by %.2f ppm", (bestf / fexp - 1) * 1e6);
    CHECK(rs.overflows == 0, "overflow");
  }
}

// ---------------------------------------------------------------------------
// End-to-end simulation
// ---------------------------------------------------------------------------
struct SimParams {
  double seconds = 120;
  double dac_ppm = 0;
  double D_us = 50000;
  int redundancy = 1;
  double loss_random = 0;      // fraction of packets lost at random
  double burst_ms = 0;         // mean burst length (A4 model), 0 = off; ~5 % of the time in bursts
  double jitter_tail_ms = 0;   // extra delay U(0, tail) with probability tail_prob
  double tail_prob = 0.02;
  double sync_noise_us = 0;    // Gaussian error of the receiver's net time estimate
  double start_offset_samples = 0;  // deliberately start with this phase error
  double conceal_xfade = 144;
  ConcealMode mode = ConcealMode::REPEAT_XFADE;
  bool click_signal = false;   // silence with a click every 2 s (timing check) instead of 1 kHz
  unsigned seed = 1;
};

struct SimResult {
  JbStats jb;
  uint32_t blocks = 0, concealed_blocks = 0, sent = 0, lost_in_channel = 0, resyncs = 0;
  uint32_t rs_overflows = 0;
  double max_err = 0, max_err_settled = 0, final_ratio_ppm = 0, ratio_p2p_ppm = 0;
  double settle_s = 0;  // first time after which |err| stays < 1 sample
  double max_step = 0, clean_step = 0;
  int clicks_found = 0, clicks_expected = 0;
  double click_err_max = 0;  // samples
  std::vector<double> click_errs;
};

struct Pkt {
  double arrive_us;
  std::vector<uint8_t> data;
  bool operator<(const Pkt &o) const { return arrive_us < o.arrive_us; }
};

static SimResult run_sim(const SimParams &sp) {
  Config cfg;
  cfg.redundancy = (uint8_t) sp.redundancy;
  cfg.delay_us = (int64_t) sp.D_us;
  cfg.codec = Codec::PCM16;  // payload = raw PCM in the host tests (size limit does not apply)
  Timeline tl;
  tl.origin_net_us = 0;
  std::mt19937 rng(sp.seed);
  auto uni = [&]() { return (rng() + 0.5) / 4294967296.0; };
  auto expo = [&](double mean) { return -std::log(uni()) * mean; };
  auto gauss = [&]() { return std::sqrt(-2 * std::log(uni())) * std::cos(2 * PI * uni()); };

  // ---- sender + channel: build the whole list of arrivals up front
  const int nblocks = (int) (sp.seconds * FS / B) + 20;
  std::vector<Pkt> pkts;
  Packetizer<B * CH * 2> pk;
  pk.start(cfg, 42, 0);
  std::vector<uint8_t> buf(B * CH * 2 * 4 + 64);
  std::vector<int16_t> pcm(B * CH);
  SimResult R;
  bool bad = false;
  double t_switch = expo(sp.burst_ms * 1000.0 * 19);  // time of the next burst state change
  std::vector<int64_t> click_idx;
  for (int n = 0; n < nblocks; n++) {
    if (sp.click_signal) {
      std::fill(pcm.begin(), pcm.end(), 0);
      // one click every 2 s, on a sample inside a block
      int64_t first = (int64_t) n * B;
      int64_t k = first / 96000, c = k * 96000 + 40000 + 300;
      if (k >= 1 && c >= first && c < first + B) {
        pcm[(c - first) * CH] = pcm[(c - first) * CH + 1] = 20000;
        click_idx.push_back(c);
      }
    } else {
      fill_sine((int64_t) n * B, 1000, 12000, pcm.data());
    }
    size_t len = pk.make((const uint8_t *) pcm.data(), B * CH * 2, buf.data(), buf.size());
    double t_done = (double) tl.index_to_net((int64_t) (n + 1) * B);  // last sample captured
    R.sent++;
    // loss
    bool lost = false;
    if (sp.burst_ms > 0) {
      while (t_switch <= t_done) {
        bad = !bad;
        t_switch += expo(bad ? sp.burst_ms * 1000.0 : sp.burst_ms * 1000.0 * 19);
      }
      lost = bad;
    }
    if (!lost && sp.loss_random > 0 && uni() < sp.loss_random) lost = true;
    if (lost) {
      R.lost_in_channel++;
      continue;
    }
    double tx = 3000 + uni() * 1000;
    if (sp.jitter_tail_ms > 0 && uni() < sp.tail_prob) tx += uni() * sp.jitter_tail_ms * 1000;
    Pkt p;
    p.arrive_us = t_done + tx;
    p.data.assign(buf.begin(), buf.begin() + len);
    pkts.push_back(std::move(p));
  }
  std::stable_sort(pkts.begin(), pkts.end());

  // ---- receiver
  PO *pl = new PO();
  ConcealConfig cc;
  cc.mode = sp.mode;
  cc.xfade = (int) sp.conceal_xfade;
  pl->configure(cfg, tl, cc);
  const int CHUNK = 256;
  const double t_dac0 = 0.0;  // DAC sample 0 leaves at net time t_dac0 (start() decides what plays)
  size_t pi = 0;
  std::vector<int16_t> out(CHUNK * CH), scratch(B * CH);
  std::vector<int16_t> left;  // output, left channel
  left.reserve((size_t) (sp.seconds * FS * 1.0005) + 4096);
  double t_start = 0.3e6;  // receiver starts after 0.3 s
  int64_t nout = 0;        // output frames so far
  double ratio_min = 1e9, ratio_max = -1e9, ratio_sum = 0;
  int64_t ratio_n = 0;
  bool started = false;
  int64_t out_at_start = 0;
  double t_end = sp.seconds * 1e6 + sp.D_us;
  std::vector<double> errs;
  std::vector<double> err_t;
  for (;;) {
    double t_true = t_dac0 + (double) nout * 1e6 / (FS * (1 + sp.dac_ppm * 1e-6));
    if (t_true > t_end) break;
    while (pi < pkts.size() && pkts[pi].arrive_us <= t_true) {
      PacketView pv;
      if (packet_parse(pkts[pi].data.data(), pkts[pi].data.size(), pv)) {
        auto dec = [&](const uint8_t *p, size_t len, int16_t *o, int maxs) -> int {
          if (len != (size_t) B * CH * 2 || maxs < B) return 0;
          memcpy(o, p, len);
          return B;
        };
        ingest_packet(pv, pl->jb, dec, (int64_t) pkts[pi].arrive_us, scratch.data(), B);
      }
      pi++;
    }
    double t_meas = t_true + (sp.sync_noise_us > 0 ? gauss() * sp.sync_noise_us : 0);
    if (!started && t_true >= t_start) {
      pl->start(t_meas + sp.start_offset_samples * 1e6 / FS);
      started = true;
      out_at_start = nout;
    }
    if (started) {
      double tgt = tl.net_to_index_f(t_true - sp.D_us);
      double err = pl->rs.position() - pl->conceal.latency() - tgt;
      double t_since = (double) (nout - out_at_start) / FS;
      errs.push_back(err);
      err_t.push_back(t_since);
      R.max_err = std::max(R.max_err, std::fabs(err));
    }
    pl->render(out.data(), CHUNK, t_meas);
    if (started) {
      if ((double) (nout - out_at_start) / FS >= 60) {
        ratio_min = std::min(ratio_min, pl->stats.ratio);
        ratio_max = std::max(ratio_max, pl->stats.ratio);
        ratio_sum += pl->stats.ratio;
        ratio_n++;
      }
    }
    for (int i = 0; i < CHUNK; i++) left.push_back(out[i * CH]);
    nout += CHUNK;
  }
  pl->jb.finalize();
  R.jb = pl->jb.stats();
  R.blocks = R.jb.on_time + R.jb.missing;
  R.concealed_blocks = pl->conceal.concealed_blocks;
  R.resyncs = pl->stats.resyncs;
  R.rs_overflows = pl->rs.overflows;
  R.final_ratio_ppm = ratio_n ? (ratio_sum / ratio_n - 1) * 1e6 : 0;
  R.ratio_p2p_ppm = (ratio_max - ratio_min) * 1e6;
  // settling: last time |err| >= 1 sample
  double last_bad = 0;
  for (size_t i = 0; i < errs.size(); i++)
    if (std::fabs(errs[i]) >= 1.0) last_bad = err_t[i];
  R.settle_s = last_bad;
  for (size_t i = 0; i < errs.size(); i++)
    if (err_t[i] >= 60) R.max_err_settled = std::max(R.max_err_settled, std::fabs(errs[i]));

  if (!sp.click_signal) {
    // output step vs the clean sine, after the start-up
    size_t from = (size_t) out_at_start + 3 * B + 4096;
    for (size_t i = from + 1; i < left.size(); i++) R.max_step = std::max(R.max_step, std::fabs((double) left[i] - left[i - 1]));
    R.clean_step = 12000 * 2 * std::sin(PI * 1000 / FS) / (1 + 0 * 1e-6);
  } else {
    // find the clicks in the output and compare with index + D
    size_t i = 0;
    std::vector<double> centroid_t;
    while (i + 4 < left.size()) {
      if (std::abs((int) left[i]) > 5000) {
        double sw = 0, sx = 0;
        for (size_t j = i > 3 ? i - 3 : 0; j < i + 4 && j < left.size(); j++) {
          double a = std::abs((double) left[j]);
          if (a > 400) sw += a, sx += a * (double) j;
        }
        double c = sx / sw;  // output frame index
        centroid_t.push_back(t_dac0 + c * 1e6 / (FS * (1 + sp.dac_ppm * 1e-6)));
        i += 200;
      } else {
        i++;
      }
    }
    for (int64_t c : click_idx)
      if (tl.index_to_net(c) + sp.D_us > 13e6) R.clicks_expected++;
    for (double t : centroid_t) {
      // match to the nearest expected click time
      double best = 1e18;
      for (int64_t c : click_idx) {
        if (tl.index_to_net(c) < 9000000) continue;
        double te = (double) tl.index_to_net(c) + sp.D_us;
        if (std::fabs(t - te) < std::fabs(best)) best = t - te;
      }
      if (std::fabs(best) < 5000 && t > 13e6) {  // within 5 ms: the click itself, not a repeat; after convergence
        R.clicks_found++;
        double e = best * FS / 1e6;
        R.click_errs.push_back(e);
        R.click_err_max = std::max(R.click_err_max, std::fabs(e));
      }
    }
  }
  delete pl;
  return R;
}

static void report(const char *name, const SimParams &sp, const SimResult &r) {
  double tot = r.blocks ? r.blocks : 1;
  uint32_t primary_missing = r.jb.recovered + r.jb.missing;
  printf("  %-34s D=%3.0f ms sent %u  chan-lost %5.1f%%  | recovered %5.2f%% (%.1f%% of the %u blocks whose primary missed)  "
         "concealed %5.2f%%  late %5.2f%% lost %5.2f%%  primary past D %5.2f%%  margin min %.1f ms  late max %.1f ms  step %.2f\n",
         name, sp.D_us / 1000, r.sent, 100.0 * r.lost_in_channel / r.sent, 100.0 * r.jb.recovered / tot,
         primary_missing ? 100.0 * r.jb.recovered / primary_missing : 100.0, primary_missing,
         100.0 * r.concealed_blocks / tot, 100.0 * r.jb.late / tot, 100.0 * r.jb.lost / tot, 100.0 * r.jb.primary_over_d / tot,
         r.jb.margin_min_us == INT64_MAX ? 0.0 : r.jb.margin_min_us / 1000.0, r.jb.late_max_us / 1000.0,
         r.clean_step > 0 ? r.max_step / r.clean_step : 0.0);
}

static void test_phase_converge() {
  printf("phase control: 10 min simulated, perfect channel\n");
  struct C {
    double ppm, noise, offs;
  } cases[] = {{30, 0, 0}, {-50, 0, 0}, {30, 5, 0}, {-50, 5, 0}, {-50, 5, 100}, {150, 5, 0}};
  for (const C &c : cases) {
    SimParams sp;
    sp.seconds = 600;
    sp.dac_ppm = c.ppm;
    sp.sync_noise_us = c.noise;
    sp.start_offset_samples = c.offs;
    SimResult r = run_sim(sp);
    printf("  DAC %+6.1f ppm, sync noise %.0f us, start offset %3.0f samples: settled <1 sample after %.1f s, max |err| after 60 s "
           "%.3f samples, mean ratio %+.2f ppm (p2p after 60 s %.2f ppm), concealed %u, overrun %u, resyncs %u, fifo overflows %u\n",
           c.ppm, c.noise, c.offs, r.settle_s, r.max_err_settled, r.final_ratio_ppm, r.ratio_p2p_ppm, r.concealed_blocks,
           r.jb.overrun, r.resyncs, r.rs_overflows);
    CHECK(r.max_err_settled < 1.0, "phase error %.3f samples after settling (ppm %.0f)", r.max_err_settled, c.ppm);
    CHECK(std::fabs(r.final_ratio_ppm + c.ppm) < 1.0, "ratio %+.2f ppm should be about %+.0f", r.final_ratio_ppm, -c.ppm);
    CHECK(r.concealed_blocks <= (0u), "no underrun: %u concealed", r.concealed_blocks);
    CHECK(r.jb.overrun == 0 && r.rs_overflows == 0 && r.resyncs == 0, "no overrun / resync");
    CHECK(r.jb.duplicates > 0, "redundant copies seen as duplicates");
    CHECK(r.ratio_p2p_ppm < 40 + 10 * c.noise, "ratio wobble %.1f ppm", r.ratio_p2p_ppm);
  }
}

static void test_e2e() {
  printf("end to end (120 s, 1 kHz stereo, 7 x 128 samples per packet, redundancy 1, DAC +30 ppm)\n");
  struct S {
    const char *name;
    SimParams sp;
  };
  auto mk = [](double loss, double burst, double tail, double D, int red = 1) {
    SimParams p;
    p.dac_ppm = 30;
    p.sync_noise_us = 5;
    p.loss_random = loss;
    p.burst_ms = burst;
    p.jitter_tail_ms = tail;
    p.D_us = D * 1000;
    p.redundancy = red;
    return p;
  };
  std::vector<S> sc = {
      {"clean", mk(0, 0, 0, 50)},
      {"random 5 %", mk(0.05, 0, 0, 50)},
      {"random 5 %, no redundancy", mk(0.05, 0, 0, 50, 0)},
      {"burst 20 ms", mk(0, 20, 0, 50)},
      {"burst 20 ms, no redundancy", mk(0, 20, 0, 50, 0)},
      {"jitter tail 0-30 ms (2 %)", mk(0, 0, 30, 50)},
      {"jitter tail 0-30 ms (2 %)", mk(0, 0, 30, 60)},
      {"jitter tail 0-30 ms (2 %)", mk(0, 0, 30, 80)},
      {"random 5 % + burst 20 ms + jitter", mk(0.05, 20, 30, 50)},
      {"random 5 % + burst 20 ms + jitter", mk(0.05, 20, 30, 60)},
      {"random 5 % + burst 20 ms + jitter", mk(0.05, 20, 30, 80)},
  };
  for (S &s : sc) {
    SimResult r = run_sim(s.sp);
    report(s.name, s.sp, r);
    CHECK(r.resyncs == 0 && r.rs_overflows == 0 && r.jb.overrun == 0, "%s: resync / overflow", s.name);
    CHECK(r.max_err_settled < 1.0, "%s: phase error %.2f", s.name, r.max_err_settled);
    CHECK(r.max_step / r.clean_step < 1.3, "%s: output step ratio %.2f", s.name, r.max_step / r.clean_step);
  }
  // spot checks on the numbers
  {
    SimResult c = run_sim(sc[0].sp);
    CHECK(c.concealed_blocks == 0 && c.jb.late == 0 && c.jb.lost == 0, "clean channel: nothing concealed");
    SimResult r5 = run_sim(sc[1].sp), r5n = run_sim(sc[2].sp);
    CHECK(r5.jb.recovered > 0 && r5.concealed_blocks < r5n.concealed_blocks / 5, "redundancy cuts random loss: %u vs %u",
          r5.concealed_blocks, r5n.concealed_blocks);
    CHECK(100.0 * r5.concealed_blocks / r5.blocks < 1.0, "random 5 %% -> residual %.2f %%", 100.0 * r5.concealed_blocks / r5.blocks);
    SimResult b = run_sim(sc[3].sp), bn = run_sim(sc[4].sp);
    CHECK(b.concealed_blocks < bn.concealed_blocks, "burst: redundancy helps");
    CHECK(100.0 * b.concealed_blocks / b.blocks < 3.0, "burst 20 ms residual %.2f %%", 100.0 * b.concealed_blocks / b.blocks);
  }

  // concealment strategy comparison in the full chain
  for (int m = 0; m < 2; m++) {
    SimParams sp = mk(0.05, 20, 30, 60);
    sp.mode = m ? ConcealMode::FADE_OUT_IN : ConcealMode::REPEAT_XFADE;
    SimResult r = run_sim(sp);
    printf("  conceal %-12s (random 5 %% + burst 20 ms + jitter, D 60): concealed %.2f %%, max step / clean %.3f\n",
           m ? "fade out/in" : "repeat+xfade", 100.0 * r.concealed_blocks / r.blocks, r.max_step / r.clean_step);
  }

  // timing: a click at sample index i comes out at i + D
  printf("timing: click at index i must come out at net time index_to_net(i) + D\n");
  for (double ppm : {0.0, 30.0, -50.0}) {
    SimParams sp = mk(0, 0, 0, 50);
    sp.click_signal = true;
    sp.dac_ppm = ppm;
    sp.seconds = 120;
    SimResult r = run_sim(sp);
    printf("  DAC %+5.1f ppm clean: %d / %d clicks found, max |error| %.3f samples\n", ppm, r.clicks_found, r.clicks_expected,
           r.click_err_max);
    CHECK(r.clicks_found >= r.clicks_expected - 1 && r.clicks_found > 30, "clicks found %d of %d", r.clicks_found, r.clicks_expected);
    CHECK(r.click_err_max <= 1.0, "click timing error %.3f samples", r.click_err_max);
  }
  {
    SimParams sp = mk(0.05, 20, 30, 60);
    sp.click_signal = true;
    SimResult r = run_sim(sp);
    printf("  lossy channel (D 60): %d / %d clicks found, max |error| %.3f samples\n", r.clicks_found, r.clicks_expected,
           r.click_err_max);
    CHECK(r.click_err_max <= 1.0, "lossy click timing error %.3f samples", r.click_err_max);
    CHECK(r.clicks_found >= r.clicks_expected * 8 / 10, "lossy: clicks found %d of %d", r.clicks_found, r.clicks_expected);
  }
  {
    SimParams sp = mk(0, 0, 0, 50);
    sp.click_signal = true;
    sp.start_offset_samples = 100;
    sp.seconds = 120;
    SimResult r = run_sim(sp);
    // after the start offset has been slewed away (<= 15 s) the clicks are exact
    int ok = 0;
    for (size_t i = 0; i < r.click_errs.size(); i++)
      if (i >= 10 && std::fabs(r.click_errs[i]) <= 1.0) ok++;
    printf("  start with 100 samples phase error: clicks after 20 s within 1 sample: %d / %d\n", ok,
           (int) r.click_errs.size() - 10);
    CHECK(ok >= (int) r.click_errs.size() - 10 && r.click_errs.size() > 40, "slewed back to exact timing");
  }
}

// ---------------------------------------------------------------------------
// Step 2 helpers (firmware): test signal, click marker, DAC clock, device FIFO size
// ---------------------------------------------------------------------------
static void test_step2() {
  printf("step 2 helpers:\n");
  static TestSignal sig;
  TestSignalConfig tc;
  CHECK(sig.init(tc), "test signal init");
  // clicks exactly at multiples of 48000 (both channels, click_len samples), nowhere else
  int clicks = 0, wrong = 0;
  for (int64_t i = -96000; i < 5 * 48000; i++) {
    bool c = sig.sample(i, 0) == 32767 && sig.sample(i, 1) == 32767;
    if (c) clicks++;
    int64_t m = ((i % 48000) + 48000) % 48000;
    if (c != (m < tc.click_len)) wrong++;
  }
  CHECK(clicks == 7 * tc.click_len && wrong == 0, "clicks %d, wrong %d", clicks, wrong);
  CHECK(sig.next_click(1) == 48000 && sig.next_click(0) == 0 && sig.next_click(-1) == 0 && sig.next_click(48001) == 96000,
        "next_click");
  // tones: exact frequency and level, independent of where a block starts
  double maxdev = 0;
  int peak = 0;
  for (int64_t i = 10; i < 48000; i++) {
    if (sig.is_click(i)) continue;
    double l = 0.25118864 * 32767 * std::sin(2 * PI * 1000.0 * (double) i / FS);
    double r = 0.25118864 * 32767 * std::sin(2 * PI * 440.0 * (double) i / FS);
    maxdev = std::max(maxdev, std::max(std::fabs(sig.sample(i, 0) - l), std::fabs(sig.sample(i, 1) - r)));
    peak = std::max(peak, (int) std::abs(sig.sample(i, 0)));
  }
  CHECK(maxdev <= 1.0 && peak > 8200 && peak < 8240, "tones: deviation %.2f, peak %d", maxdev, peak);
  int16_t a[2 * 1000], b[2 * 1000];
  sig.fill(123456789LL, 1000, a);
  for (int i = 0; i < 1000; i++) {
    b[2 * i] = sig.sample(123456789LL + i, 0);
    b[2 * i + 1] = sig.sample(123456789LL + i, 1);
  }
  CHECK(memcmp(a, b, sizeof a) == 0, "fill == sample");
  TestSignalConfig bad = tc;
  bad.l_hz = 997;  // period 48000 samples: not a supported tone
  TestSignal *t2 = new TestSignal;
  CHECK(!t2->init(bad), "unsupported tone refused");
  delete t2;
  printf("  test signal: clicks only at k*48000 (%d samples), tone deviation %.2f LSB, L peak %d\n", clicks, maxdev,
         peak);

  // click marker: offset of the click inside a chunk
  CHECK(std::fabs(click_in_chunk(47990.0, 1.0, 240, 48000) - 10.0) < 1e-9, "click at +10");
  CHECK(click_in_chunk(48000.5, 1.0, 240, 48000) < 0, "click just passed");
  CHECK(std::fabs(click_in_chunk(48000.0, 1.0, 240, 48000)) < 1e-9, "click at 0");
  CHECK(std::fabs(click_in_chunk(-10.0, 1.0001, 240, 48000) - 10.0 / 1.0001) < 1e-9, "click at origin, ratio");
  CHECK(click_in_chunk(1000.0, 1.0, 240, 48000) < 0, "no click");

  // DAC clock: true rate +37 ppm, timestamps with 0..40 µs interrupt latency
  std::mt19937 rng(7);
  std::uniform_real_distribution<double> lat(0, 40);
  DacClock dc;
  const double fs_true = FS * (1 + 37e-6);
  int64_t t_en = 1000000;
  dc.reset(FS, t_en, 0);
  double err_max = 0;
  for (int k = 1; k <= 200 * 120; k++) {  // 240-frame buffers for 120 s
    int64_t f = (int64_t) k * 240;
    double t = t_en + f * 1e6 / fs_true;
    dc.on_done((int64_t) (t + lat(rng)), f);
    if (k > 200 * 10) {  // after 10 s: predict the play time of a frame 30 ms ahead
      int64_t w = f + 1440;
      double truth = t_en + w * 1e6 / fs_true + 20;  // + mean latency (a constant offset)
      err_max = std::max(err_max, std::fabs(dc.time_of(w) - truth));
    }
  }
  printf("  DAC clock: rate %+.3f ppm (true +37), time error after 10 s max %.1f us (latency jitter 0..40 us)\n",
         dc.ppm(), err_max);
  CHECK(std::fabs(dc.ppm() - 37) < 0.5 && err_max < 12, "dac clock %.3f ppm, %.1f us", dc.ppm(), err_max);

  // the device's smaller resampler FIFO (2048 frames) never overflows, also through a resync
  typedef Playout<8, B, CH, 2048> PO2;
  PO2 *po = new PO2;
  Config cfg;
  Timeline tl;
  tl.origin_net_us = 0;
  ConcealConfig cc;
  po->configure(cfg, tl, cc);
  static int16_t blk[B * CH], out[240 * CH];
  double t = 5e6;
  po->start(t);
  int64_t next_put = po->jb.next_block();
  for (int i = 0; i < 200 * 30; i++) {  // 30 s of 5 ms chunks
    while (next_put < po->jb.next_block() + 4) {
      fill_sine(next_put * B, 1000, 8000, blk);
      po->jb.put(next_put * B, blk, B, false, 0);
      next_put++;
    }
    if (i == 200 * 15) t += 20000;  // a 20 ms jump: resync
    po->render(out, 240, t);
    t += 5000;
  }
  printf("  device playout (FIFO 2048): overflows %u, resyncs %u\n", (unsigned) po->rs.overflows,
         (unsigned) po->stats.resyncs);
  CHECK(po->rs.overflows == 0 && po->stats.resyncs == 1, "fifo 2048: overflows %u resyncs %u", (unsigned) po->rs.overflows,
        (unsigned) po->stats.resyncs);
  delete po;
}

int main() {
  test_step2();
  test_packet();
  test_timeline();
  test_jitter();
  test_conceal();
  test_resampler();
  test_phase_converge();
  test_e2e();
  printf(failures ? "test_audio: %d FAILURES\n" : "test_audio: all passed\n", failures);
  return failures ? 1 : 0;
}
