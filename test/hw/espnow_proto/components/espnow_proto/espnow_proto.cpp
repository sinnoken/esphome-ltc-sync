// ESP-NOW audio protection sweep (docs/dev/test-results/2026-12-06.md, test A3; docs/dev/audio-reference.md
// experiment 3, radio part only). Not product code.
//
// TX sends a stream shaped like the real codec output, one transmission at a
// time (next one only after the send callback), with the two-step time stamps
// of R5 in every packet:
//   - SBC 48 kHz dual bitpool 20: 7 frames (92 B each) per packet = 644 B every 18.67 ms
//   - Opus 48 kHz 96 kbps: 240 B every 20 ms
// Protection: none; "rtx2" = every packet sent twice, the repeat 3 ms after the
// first; "red1" = every packet also carries the previous packet (twice the size,
// a lost packet is recovered from the next one, +1 packet of latency).
// PHY rate 1M and 11M. 10 s per case.
// RX applies four artificial loss models to the same received stream at once
// (each decides per received transmission): none, random 5 %, random 20 %, and
// bursts (Gilbert model, mean burst 4 transmissions, about 4.8 % overall). For
// each it counts the audio packets that could not be recovered. Sync is
// measured like R5 on the copy-0 transmissions (hardware RX stamp vs TX send
// callback, straight line removed). TX reports the airtime share
// (sum of request-to-callback time / wall time).
//
// suite 4 (test A4): time-diverse redundancy against bursts, 11M only. Modes:
// none, red1, red2, red3 (each packet also carries packet n-1 / n-2 / n-3) and
// red1+3 (carries n-1 and n-3). Latency cost: the largest offset x packet
// interval. Loss models are time-based here: none, random 5 %, and bursts with
// a mean length of 20 ms or 60 ms (exponential lengths and gaps, about 5 % of
// the time lost); a transmission is lost if it arrives inside a burst.
#include "espnow_proto.h"
#include "esphome/core/log.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <esp_event.h>
#include <esp_netif.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

namespace esphome {
namespace espnow_proto {

static const char *const TAG = "proto";
static const uint32_t MAGIC = 0x9A0C0DEC;
static const uint8_t BCAST[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
static const int64_t CASE_US = 10000000;
static const int64_t RTX_GAP_US = 3000;

struct Profile { const char *name; uint16_t bytes; uint32_t interval_us; };
static const Profile PROFILES[] = {{"SBC-bp20", 644, 18667}, {"Opus-96k", 240, 20000}};
static const char *const MODES[] = {"none", "rtx2", "red1", "red2", "red3", "red1+3"};
// redundant offsets per mode
static const uint8_t MODE_OFF[6][2] = {{0, 0}, {0, 0}, {1, 0}, {2, 0}, {3, 0}, {1, 3}};
static int g_suite = 3;
struct Rate { wifi_phy_mode_t mode; wifi_phy_rate_t rate; const char *name; };
static const Rate RATES[] = {{WIFI_PHY_MODE_11B, WIFI_PHY_RATE_1M_L, "1M"}, {WIFI_PHY_MODE_11B, WIFI_PHY_RATE_11M_L, "11M"}};
struct Case { uint8_t profile, mode, rate; };
static Case CASES[12];
static int N_CASES = 0;
static void build_cases() {
  N_CASES = 0;
  if (g_suite == 4) {
    static const uint8_t m4[5] = {0, 2, 3, 4, 5};
    for (uint8_t p = 0; p < 2; p++)
      for (uint8_t m : m4) CASES[N_CASES++] = {p, m, 1};
    return;
  }
  for (uint8_t r = 0; r < 2; r++)
    for (uint8_t p = 0; p < 2; p++)
      for (uint8_t m = 0; m < 3; m++) CASES[N_CASES++] = {p, m, r};
}
static int n_red(const Case &c) { return (MODE_OFF[c.mode][0] != 0) + (MODE_OFF[c.mode][1] != 0); }
static uint16_t case_size(const Case &c) {
  return sizeof(ProtoPkt) + PROFILES[c.profile].bytes * (1 + n_red(c));
}

// ------------------------------------------------------------------ TX
static SemaphoreHandle_t g_sent = nullptr;
static volatile int64_t g_cb_time = 0;
static volatile uint32_t g_cb_fail = 0;

void EspnowProto::send_cb_(const esp_now_send_info_t *info, esp_now_send_status_t status) {
  g_cb_time = esp_timer_get_time();
  if (status != ESP_NOW_SEND_SUCCESS) g_cb_fail++;
  if (g_sent) xSemaphoreGive(g_sent);
}

void EspnowProto::task_entry_(void *arg) { static_cast<EspnowProto *>(arg)->tx_task_(); }

static bool send_one(uint8_t *buf, uint16_t size, int64_t *req, int64_t *cb) {
  xSemaphoreTake(g_sent, 0);
  *req = esp_timer_get_time();
  if (esp_now_send(BCAST, buf, size) != ESP_OK) return false;
  if (xSemaphoreTake(g_sent, pdMS_TO_TICKS(100)) != pdTRUE) return false;
  *cb = g_cb_time;
  return true;
}

static void wait_until(int64_t t) {
  int64_t now = esp_timer_get_time();
  while (t - now > 2000) { vTaskDelay(1); now = esp_timer_get_time(); }
  if (t > now) esp_rom_delay_us(t - now);
}

void EspnowProto::tx_task_() {
  static uint8_t buf[1470];
  memset(buf, 0x3C, sizeof(buf));
  vTaskDelay(pdMS_TO_TICKS(3000));
  for (uint16_t round = 1;; round++) {
    for (int ci = 0; ci < N_CASES; ci++) {
      const Case &c = CASES[ci];
      const Profile &pf = PROFILES[c.profile];
      esp_now_rate_config_t rc = {};
      rc.phymode = RATES[c.rate].mode;
      rc.rate = RATES[c.rate].rate;
      esp_now_set_peer_rate_config(BCAST, &rc);
      uint16_t size = case_size(c);
      int64_t prev_req = 0, prev_cb = 0, busy = 0, lat_max = 0;
      uint32_t packets = 0, tx = 0, fails = 0;
      int64_t t0 = esp_timer_get_time(), next = t0;
      for (uint32_t seq = 0; esp_timer_get_time() - t0 < CASE_US; seq++) {
        wait_until(next);
        next += pf.interval_us;
        ProtoPkt p = {};
        p.magic = MAGIC; p.round = round; p.case_id = (uint8_t) ci; p.seq = seq;
        p.nframes = 1 + n_red(c);
        p.off[0] = MODE_OFF[c.mode][0];
        p.off[1] = MODE_OFF[c.mode][1];
        p.prev_req = prev_req; p.prev_cb = prev_cb;
        p.copy = 0;
        memcpy(buf, &p, sizeof(p));
        int64_t req, cb;
        bool ok = send_one(buf, size, &req, &cb);
        tx++;
        if (ok) { busy += cb - req; lat_max = std::max(lat_max, cb - req); prev_req = req; prev_cb = cb; }
        else { fails++; prev_req = prev_cb = 0; }
        if (c.mode == 1) {
          wait_until(req + RTX_GAP_US);
          p.copy = 1;
          memcpy(buf, &p, sizeof(p));
          int64_t r2, c2;
          if (send_one(buf, size, &r2, &c2)) busy += c2 - r2; else fails++;
          tx++;
        }
        packets++;
      }
      double secs = (esp_timer_get_time() - t0) / 1e6;
      ESP_LOGI(TAG, "TXP round=%u case=%d %s %s %s size=%u | packets %u, transmissions %u, fails %u | airtime %.1f%% | req-cb max %lld us",
               round, ci, pf.name, MODES[c.mode], RATES[c.rate].name, size, (unsigned) packets, (unsigned) tx,
               (unsigned) fails, 100.0 * busy / (secs * 1e6), (long long) lat_max);
      vTaskDelay(pdMS_TO_TICKS(1000));
    }
  }
}

// ------------------------------------------------------------------ RX
static const int NINJ = 4;
static const char *const INJ_NAME3[NINJ] = {"none", "rnd5", "rnd20", "burst"};
static const char *const INJ_NAME4[NINJ] = {"none", "rnd5", "burst20ms", "burst60ms"};
static const char *const *INJ_NAME = INJ_NAME3;
static const int MAXF = 1024;
struct Inj {
  uint32_t rng;
  bool bad;
  int64_t t_switch;  // suite 4 bursts: time of the next state change
  uint32_t kept;
  uint8_t got[MAXF / 8];
};
static inline uint32_t xs(uint32_t &s) { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
static double expo(Inj &j, double mean_us) {
  double u = ((xs(j.rng) >> 8) + 1) / 16777217.0;
  return -log(u) * mean_us;
}
static bool inj_drop_time(int k, Inj &j, int64_t now) {
  if (k == 0) return false;
  if (k == 1) return xs(j.rng) % 10000 < 500;
  double burst = k == 2 ? 20000.0 : 60000.0, gap = burst * 19.0;  // about 5 % of the time in bursts
  if (j.t_switch == 0) j.t_switch = now + (int64_t) expo(j, gap);
  while (now >= j.t_switch) {
    j.bad = !j.bad;
    j.t_switch += (int64_t) expo(j, j.bad ? burst : gap);
  }
  return j.bad;
}
static bool inj_drop(int k, Inj &j) {
  uint32_t r = xs(j.rng) % 10000;
  switch (k) {
    case 0: return false;
    case 1: return r < 500;
    case 2: return r < 2000;
    default:
      if (j.bad) { if (r < 2500) j.bad = false; }
      else if (r < 125) j.bad = true;
      return j.bad;
  }
}

static const int CAP = 1200;
struct Sample { int32_t x, y; };
struct RxState {
  bool active;
  uint16_t round;
  uint8_t case_id;
  uint32_t rx_tx;            // transmissions received (before injection)
  uint32_t seq_min, seq_max;
  Inj inj[NINJ];
  // sync (injector "none", copy 0)
  bool prev_valid; uint32_t prev_seq; uint32_t prev_hw;
  bool have_ref; int64_t cb0; uint32_t hw0;
  int n; Sample s[CAP];
  int64_t last_us;
};
static RxState g_cur, g_done;
static volatile bool g_ready = false;
static portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;

static void rx_start(RxState &st, uint16_t round, uint8_t ci) {
  memset(&st, 0, sizeof(st));
  st.active = true; st.round = round; st.case_id = ci;
  st.seq_min = UINT32_MAX;
  for (int k = 0; k < NINJ; k++) st.inj[k].rng = 0x12345u + 7919u * (k + 1) + 104729u * ci + round;
}

void EspnowProto::recv_cb_(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  if (len < (int) sizeof(ProtoPkt)) return;
  ProtoPkt p;
  memcpy(&p, data, sizeof(p));
  if (p.magic != MAGIC || p.case_id >= N_CASES) return;
  uint32_t hw = info->rx_ctrl ? info->rx_ctrl->timestamp : 0;
  int64_t now = esp_timer_get_time();
  portENTER_CRITICAL(&g_mux);
  if (g_cur.active && (g_cur.round != p.round || g_cur.case_id != p.case_id)) {
    if (!g_ready) { g_done = g_cur; g_ready = true; }
    g_cur.active = false;
  }
  if (!g_cur.active) rx_start(g_cur, p.round, p.case_id);
  RxState &st = g_cur;
  st.last_us = now;
  st.rx_tx++;
  if (p.seq < st.seq_min) st.seq_min = p.seq;
  if (p.seq > st.seq_max) st.seq_max = p.seq;
  for (int k = 0; k < NINJ; k++) {
    Inj &j = st.inj[k];
    if (g_suite == 4 ? inj_drop_time(k, j, now) : inj_drop(k, j)) continue;
    j.kept++;
    for (int f = 0; f < p.nframes; f++) {
      uint32_t o = f == 0 ? 0 : (p.off[f - 1] ? p.off[f - 1] : 1);
      if (p.seq < o) continue;
      uint32_t idx = p.seq - o;
      if (idx < MAXF) j.got[idx >> 3] |= (uint8_t) (1u << (idx & 7));
    }
  }
  if (p.copy == 0) {
    if (st.prev_valid && p.seq == st.prev_seq + 1 && p.prev_cb != 0) {
      if (!st.have_ref) { st.cb0 = p.prev_cb; st.hw0 = st.prev_hw; st.have_ref = true; }
      if (st.n < CAP) {
        int64_t cb_rel = p.prev_cb - st.cb0;
        int64_t hw_rel = (int64_t) (uint32_t) (st.prev_hw - st.hw0);
        st.s[st.n++] = {(int32_t) cb_rel, (int32_t) (hw_rel - cb_rel)};
      }
    }
    st.prev_valid = true; st.prev_seq = p.seq; st.prev_hw = hw;
  }
  portEXIT_CRITICAL(&g_mux);
}

static void report(const RxState &st) {
  const Case &c = CASES[st.case_id];
  const Profile &pf = PROFILES[c.profile];
  uint32_t npk = st.seq_max >= st.seq_min ? st.seq_max - st.seq_min + 1 : 0;
  uint32_t copies = c.mode == 1 ? 2 : 1;
  uint32_t exp_tx = npk * copies;
  char lost[160];
  int o = 0;
  for (int k = 0; k < NINJ; k++) {
    uint32_t miss = 0;
    for (uint32_t i = st.seq_min + 3; i + 3 <= st.seq_max && i < MAXF; i++)  // skip edges (partial redundancy)
      if (!(st.inj[k].got[i >> 3] & (1u << (i & 7)))) miss++;
    uint32_t ncount = npk > 6 ? npk - 6 : 1;
    o += snprintf(lost + o, sizeof(lost) - o, "%s%s %u (%.2f%%)", k ? ", " : "", INJ_NAME[k], (unsigned) miss,
                  100.0 * miss / ncount);
  }
  // sync fit
  double sd = 0, pp = 0, p99 = 0;
  int n = st.n;
  if (n >= 10) {
    double mx = 0, my = 0;
    for (int i = 0; i < n; i++) { mx += st.s[i].x; my += st.s[i].y; }
    mx /= n; my /= n;
    double sxx = 0, sxy = 0;
    for (int i = 0; i < n; i++) { double x = st.s[i].x - mx; sxx += x * x; sxy += x * (st.s[i].y - my); }
    double b = sxx > 0 ? sxy / sxx : 0;
    static float r[CAP];
    double ss = 0, mn = 1e18, mxe = -1e18;
    for (int i = 0; i < n; i++) {
      double e = st.s[i].y - (my + b * (st.s[i].x - mx));
      r[i] = (float) fabs(e); ss += e * e; mn = std::min(mn, e); mxe = std::max(mxe, e);
    }
    std::sort(r, r + n);
    sd = sqrt(ss / n); pp = mxe - mn; p99 = r[std::min(n - 1, (int) (n * 0.99))];
  }
  uint32_t maxoff = std::max(MODE_OFF[c.mode][0], MODE_OFF[c.mode][1]);
  ESP_LOGI(TAG, "RXP case=%u added latency %.1f ms", st.case_id, maxoff * pf.interval_us / 1000.0);
  ESP_LOGI(TAG, "RXP round=%u case=%u %s %s %s size=%u | received %u of %u transmissions (air loss %.2f%%) | unrecovered packets of %u: %s | sync hw std %.1f us, p99 %.1f us, p-p %.1f us (n=%d)",
           st.round, st.case_id, pf.name, MODES[c.mode], RATES[c.rate].name, case_size(c), (unsigned) st.rx_tx,
           (unsigned) exp_tx, exp_tx ? 100.0 * (1.0 - (double) st.rx_tx / exp_tx) : 0.0, (unsigned) npk, lost, sd, p99, pp, n);
}

void EspnowProto::loop() {
  if (tx_) return;
  static RxState snap;
  bool have = false;
  portENTER_CRITICAL(&g_mux);
  if (g_ready) { have = true; }
  else if (g_cur.active && esp_timer_get_time() - g_cur.last_us > 1500000) {
    g_done = g_cur; g_cur.active = false; have = true;
  }
  if (have) { snap = g_done; g_ready = false; }
  portEXIT_CRITICAL(&g_mux);
  if (have) report(snap);
}

// ------------------------------------------------------------------ setup
void EspnowProto::setup() {
  g_suite = suite_;
  if (g_suite == 4) INJ_NAME = INJ_NAME4;
  build_cases();
  esp_netif_init();
  esp_err_t err = esp_event_loop_create_default();
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) ESP_LOGW(TAG, "event loop: %s", esp_err_to_name(err));
  wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
  cfg.nvs_enable = 0;
  ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_init(&cfg));
  esp_wifi_set_storage(WIFI_STORAGE_RAM);
  esp_wifi_set_mode(WIFI_MODE_STA);
  ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_start());
  esp_wifi_set_ps(WIFI_PS_NONE);
  ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_set_channel(channel_, WIFI_SECOND_CHAN_NONE));
  ESP_ERROR_CHECK_WITHOUT_ABORT(esp_now_init());
  ESP_LOGI(TAG, "ESP-NOW protection sweep, role %s, channel %u, %d cases", tx_ ? "TX" : "RX", channel_, N_CASES);
  if (tx_) {
    esp_now_peer_info_t peer = {};
    memcpy(peer.peer_addr, BCAST, 6);
    peer.ifidx = WIFI_IF_STA;
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_now_add_peer(&peer));
    g_sent = xSemaphoreCreateBinary();
    esp_now_register_send_cb(send_cb_);
    xTaskCreate(task_entry_, "pr_tx", 4096, this, 5, nullptr);
  } else {
    esp_now_register_recv_cb(recv_cb_);
  }
}

}  // namespace espnow_proto
}  // namespace esphome
