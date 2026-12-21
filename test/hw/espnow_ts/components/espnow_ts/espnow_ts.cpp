// ESP-NOW timestamp check (docs/dev/test-results/2026-12-06.md, test R5). Not product code.
//
// TX sends one frame at a time (next one only after the send callback of the
// previous one) and puts the esp_timer times of the previous frame into each
// frame: just before esp_now_send() (req) and at its send callback (cb). This
// is the two-step scheme planned for the audio mode.
// RX stamps every frame twice: esp_timer at the start of the receive callback
// (software) and rx_ctrl->timestamp (Wi-Fi hardware). Pairing frame k's two RX
// stamps with its TX callback time (carried in frame k+1) gives, per phase:
//   - hw-cb and sw-cb after removing a straight line (the two crystals' rate
//     difference): the jitter of each RX stamp against the TX callback time
//   - sw-hw (low 32 bits): whether rx_ctrl.timestamp runs on the esp_timer base,
//     and how late the receive callback starts
//   - cb-req on TX: queue + airtime + callback delay
// Phases go from a beacon-like 10 frames/s up to a flood, to see whether load
// makes the stamps worse.
#include "espnow_ts.h"
#include "esphome/core/log.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <esp_event.h>
#include <esp_netif.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>

namespace esphome {
namespace espnow_ts {

static const char *const TAG = "ts";
static const uint32_t MAGIC = 0x75C0FFEE;
static const uint8_t BCAST[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};

struct Phase {
  uint16_t pps;  // 0 = flood
  uint16_t size;
  wifi_phy_mode_t mode;
  wifi_phy_rate_t rate;
  const char *rate_name;
};
static const Phase PHASES[] = {
    {10, 64, WIFI_PHY_MODE_11B, WIFI_PHY_RATE_1M_L, "1M"},     // like today's beacons
    {50, 250, WIFI_PHY_MODE_11B, WIFI_PHY_RATE_1M_L, "1M"},    // audio-like, 20 ms frames
    {100, 250, WIFI_PHY_MODE_11B, WIFI_PHY_RATE_1M_L, "1M"},   // audio-like, 10 ms frames
    {0, 250, WIFI_PHY_MODE_11B, WIFI_PHY_RATE_1M_L, "1M"},     // flood
    {50, 1000, WIFI_PHY_MODE_11B, WIFI_PHY_RATE_11M_L, "11M"}, // bigger frames
    {0, 1470, WIFI_PHY_MODE_11B, WIFI_PHY_RATE_11M_L, "11M"},  // flood, v2 max
};
static const int N_PHASES = sizeof(PHASES) / sizeof(PHASES[0]);
static const int64_t PHASE_US = 10000000;

// ---------------- TX ----------------
static SemaphoreHandle_t g_sent = nullptr;
static volatile int64_t g_cb_time = 0;
static volatile uint32_t g_cb_fail = 0;

void EspnowTs::send_cb_(const esp_now_send_info_t *info, esp_now_send_status_t status) {
  g_cb_time = esp_timer_get_time();
  if (status != ESP_NOW_SEND_SUCCESS) g_cb_fail++;
  if (g_sent) xSemaphoreGive(g_sent);
}

void EspnowTs::task_entry_(void *arg) { static_cast<EspnowTs *>(arg)->tx_task_(); }

void EspnowTs::tx_task_() {
  static uint8_t buf[1470];
  memset(buf, 0xA5, sizeof(buf));
  vTaskDelay(pdMS_TO_TICKS(3000));
  uint32_t seq = 0;
  for (uint16_t round = 1;; round++) {
    for (int ph = 0; ph < N_PHASES; ph++) {
      const Phase &p = PHASES[ph];
      esp_now_rate_config_t rc = {};
      rc.phymode = p.mode;
      rc.rate = p.rate;
      esp_now_set_peer_rate_config(BCAST, &rc);
      int64_t prev_req = 0, prev_cb = 0;
      uint32_t sent = 0, timeouts = 0, fail0 = g_cb_fail;
      int64_t lat_sum = 0, lat_max = 0;
      int64_t t0 = esp_timer_get_time(), next = t0;
      int64_t period = p.pps ? 1000000 / p.pps : 0;
      while (esp_timer_get_time() - t0 < PHASE_US) {
        if (period) {
          int64_t now = esp_timer_get_time();
          while (next - now > 2000) { vTaskDelay(1); now = esp_timer_get_time(); }
          if (next > now) esp_rom_delay_us(next - now);
          next += period;
        }
        TsPkt pk = {MAGIC, round, (uint8_t) ph, 0, seq, prev_req, prev_cb};
        memcpy(buf, &pk, sizeof(pk));
        xSemaphoreTake(g_sent, 0);
        int64_t req = esp_timer_get_time();
        if (esp_now_send(BCAST, buf, p.size) != ESP_OK) {
          prev_req = prev_cb = 0;
          vTaskDelay(1);
          continue;
        }
        if (xSemaphoreTake(g_sent, pdMS_TO_TICKS(100)) != pdTRUE) {
          timeouts++;
          prev_req = prev_cb = 0;  // unknown: do not let RX pair it
        } else {
          prev_req = req;
          prev_cb = g_cb_time;
          int64_t lat = prev_cb - req;
          lat_sum += lat;
          lat_max = std::max(lat_max, lat);
        }
        seq++;
        sent++;
      }
      ESP_LOGI(TAG, "TX round=%u phase=%d rate=%s size=%u pps=%u sent=%u cb_timeout=%u cb_fail=%u cb-req mean=%.0fus max=%lldus",
               round, ph, p.rate_name, p.size, p.pps, (unsigned) sent, (unsigned) timeouts, (unsigned) (g_cb_fail - fail0),
               sent ? (double) lat_sum / sent : 0.0, (long long) lat_max);
      vTaskDelay(pdMS_TO_TICKS(1000));
    }
  }
}

// ---------------- RX ----------------
static const int CAP = 5000;
struct Sample { int32_t x, y_hw, y_sw, d; };  // x = cb time (us from phase start)
static Sample g_s[CAP];
static int g_n = 0;
static bool g_have_ref = false;
static int64_t g_cb0 = 0, g_sw0 = 0;
static uint32_t g_hw0 = 0;
static uint16_t g_round = 0;
static uint8_t g_phase = 0xff;
static uint32_t g_rx = 0, g_dropped = 0;
static int64_t g_last_rx_us = 0;
// previous frame
static bool g_prev_valid = false;
static uint32_t g_prev_seq = 0;
static int64_t g_prev_sw = 0;
static uint32_t g_prev_hw = 0;
static volatile bool g_ready = false;  // a finished phase waits in g_s for loop()
static portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;

void EspnowTs::recv_cb_(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  int64_t sw = esp_timer_get_time();
  if (len < (int) sizeof(TsPkt)) return;
  TsPkt p;
  memcpy(&p, data, sizeof(p));
  if (p.magic != MAGIC) return;
  uint32_t hw = info->rx_ctrl ? info->rx_ctrl->timestamp : 0;
  portENTER_CRITICAL(&g_mux);
  if (g_ready) {  // loop() has not printed the last phase yet: skip
    portEXIT_CRITICAL(&g_mux);
    return;
  }
  if (p.round != g_round || p.phase != g_phase) {
    if (g_n > 0) {
      g_ready = true;  // hand the finished phase to loop()
      g_prev_valid = false;
      portEXIT_CRITICAL(&g_mux);
      return;  // this first frame of the new phase is lost; fine
    }
    g_round = p.round;
    g_phase = p.phase;
    g_have_ref = false;
    g_rx = 0;
    g_dropped = 0;
    g_prev_valid = false;
  }
  g_rx++;
  g_last_rx_us = sw;
  if (g_prev_valid && p.seq == g_prev_seq + 1 && p.prev_cb != 0) {
    // frame seq-1: RX stamps g_prev_sw / g_prev_hw, TX callback time p.prev_cb
    if (!g_have_ref) {
      g_cb0 = p.prev_cb;
      g_sw0 = g_prev_sw;
      g_hw0 = g_prev_hw;
      g_have_ref = true;
    }
    if (g_n < CAP) {
      Sample &s = g_s[g_n++];
      int64_t cb_rel = p.prev_cb - g_cb0;
      int64_t hw_rel = (int64_t) (uint32_t) (g_prev_hw - g_hw0);
      int64_t sw_rel = g_prev_sw - g_sw0;
      s.x = (int32_t) cb_rel;
      s.y_hw = (int32_t) (hw_rel - cb_rel);
      s.y_sw = (int32_t) (sw_rel - cb_rel);
      s.d = (int32_t) ((uint32_t) g_prev_sw - g_prev_hw);
    } else {
      g_dropped++;
    }
  }
  g_prev_valid = true;
  g_prev_seq = p.seq;
  g_prev_sw = sw;
  g_prev_hw = hw;
  portEXIT_CRITICAL(&g_mux);
}

struct Fit { double slope_ppm, std, pp, p99; };
static Fit fit_resid(int n, int which) {
  double mx0 = 0, my0 = 0;
  for (int i = 0; i < n; i++) { mx0 += g_s[i].x; my0 += which ? g_s[i].y_sw : g_s[i].y_hw; }
  mx0 /= n; my0 /= n;
  double sxx = 0, sxy = 0;
  for (int i = 0; i < n; i++) {
    double x = g_s[i].x - mx0, y = (which ? g_s[i].y_sw : g_s[i].y_hw) - my0;
    sxx += x * x; sxy += x * y;
  }
  double b = sxx > 0 ? sxy / sxx : 0, a = my0 - b * mx0;
  static float r[CAP];
  double ss = 0, mn = 1e18, mx = -1e18;
  for (int i = 0; i < n; i++) {
    double y = which ? g_s[i].y_sw : g_s[i].y_hw;
    double e = y - (a + b * g_s[i].x);
    r[i] = (float) fabs(e);
    ss += e * e; mn = std::min(mn, e); mx = std::max(mx, e);
  }
  std::sort(r, r + n);
  Fit f;
  f.slope_ppm = b * 1e6;
  f.std = sqrt(ss / n);
  f.pp = mx - mn;
  f.p99 = r[std::min(n - 1, (int) (n * 0.99))];
  return f;
}

void EspnowTs::loop() {
  if (tx_) return;
  bool ready;
  portENTER_CRITICAL(&g_mux);
  ready = g_ready || (g_n > 0 && esp_timer_get_time() - g_last_rx_us > 1500000);
  if (ready) g_ready = true;  // freeze g_s while we read it
  portEXIT_CRITICAL(&g_mux);
  if (!ready) return;
  int n = g_n;
  if (n >= 10) {
    const Phase &p = PHASES[g_phase < N_PHASES ? g_phase : 0];
    Fit h = fit_resid(n, 0), s = fit_resid(n, 1);
    double dsum = 0, dmin = 1e18, dmax = -1e18, dss = 0;
    for (int i = 0; i < n; i++) {
      double d = g_s[i].d;
      dsum += d; dmin = std::min(dmin, d); dmax = std::max(dmax, d);
    }
    double dmean = dsum / n;
    for (int i = 0; i < n; i++) dss += (g_s[i].d - dmean) * (g_s[i].d - dmean);
    ESP_LOGI(TAG, "RX round=%u phase=%u rate=%s size=%u pps=%u frames=%u pairs=%d dropped=%u",
             g_round, g_phase, p.rate_name, p.size, p.pps, (unsigned) g_rx, n, (unsigned) g_dropped);
    ESP_LOGI(TAG, "   hw-cb: rate %.2f ppm, resid std %.1f us, p99 %.1f us, p-p %.1f us", h.slope_ppm, h.std, h.p99, h.pp);
    ESP_LOGI(TAG, "   sw-cb: rate %.2f ppm, resid std %.1f us, p99 %.1f us, p-p %.1f us", s.slope_ppm, s.std, s.p99, s.pp);
    ESP_LOGI(TAG, "   sw-hw: mean %.1f us, std %.1f us, min %.0f, max %.0f", dmean, sqrt(dss / n), dmin, dmax);
  }
  portENTER_CRITICAL(&g_mux);
  g_n = 0;
  g_phase = 0xff;
  g_prev_valid = false;
  g_ready = false;
  portEXIT_CRITICAL(&g_mux);
}

// ---------------- setup ----------------
void EspnowTs::setup() {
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
  ESP_LOGI(TAG, "ESP-NOW timestamp check, role %s, channel %u", tx_ ? "TX" : "RX", channel_);
  if (tx_) {
    esp_now_peer_info_t peer = {};
    memcpy(peer.peer_addr, BCAST, 6);
    peer.ifidx = WIFI_IF_STA;
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_now_add_peer(&peer));
    g_sent = xSemaphoreCreateBinary();
    esp_now_register_send_cb(send_cb_);
    xTaskCreate(task_entry_, "ts_tx", 4096, this, 5, nullptr);
  } else {
    esp_now_register_recv_cb(recv_cb_);
  }
}

}  // namespace espnow_ts
}  // namespace esphome
