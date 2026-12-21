// ESP-NOW bandwidth test (docs/dev/functional-tests.md, tests R2 and R2b). Not product code.
// TX broadcasts its suite in rounds:
//  - base (R2, 12 cases x 5 s): flood (next packet after the send callback) at
//    1M / 11M / 24M / MCS7 with 250 B and 1470 B payloads (v2), then paced
//    100 pkt/s x 250 B and 50 pkt/s x 1000 B at 1M and 24M.
//  - phy (R2b, 11 cases x 20 s): the audio stream's shape (1322 B at 54 pkt/s)
//    at 11M, 6M, 12M, 18M, 24M, 36M, 54M, MCS0, MCS3, MCS5, MCS7.
//  - sat (R2b, 12 cases x 10 s): 1322 B at 54 pkt/s at 11M / 24M / MCS7, each
//    with the TX power limited to 20 / 14 / 8 / 2 dBm (near-range saturation).
// RX prints one "RX round=.. case=.." line per case (loss from sequence gaps,
// goodput, RSSI, TX power, burst-length histogram of consecutive losses); both
// print the chip temperature every 5 s ("TEMP").
#include "espnow_bench.h"
#include "esphome/core/log.h"
#include <cstring>
#include <esp_event.h>
#include <esp_netif.h>
#include <esp_timer.h>
#include <esp_rom_sys.h>
#include <driver/temperature_sensor.h>

namespace esphome {
namespace espnow_bench {

static const char *const TAG = "bw";
static const uint32_t MAGIC = 0xB3A7C0DE;
static const uint8_t BCAST[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};

struct Rate { wifi_phy_mode_t mode; wifi_phy_rate_t rate; const char *name; };
static const Rate RATES[] = {
    {WIFI_PHY_MODE_11B, WIFI_PHY_RATE_1M_L, "1M"},
    {WIFI_PHY_MODE_11B, WIFI_PHY_RATE_11M_L, "11M"},
    {WIFI_PHY_MODE_11G, WIFI_PHY_RATE_24M, "24M"},
    {WIFI_PHY_MODE_HT20, WIFI_PHY_RATE_MCS7_SGI, "MCS7"},
    {WIFI_PHY_MODE_11G, WIFI_PHY_RATE_6M, "6M"},     // 4
    {WIFI_PHY_MODE_11G, WIFI_PHY_RATE_12M, "12M"},   // 5
    {WIFI_PHY_MODE_11G, WIFI_PHY_RATE_18M, "18M"},   // 6
    {WIFI_PHY_MODE_11G, WIFI_PHY_RATE_36M, "36M"},   // 7
    {WIFI_PHY_MODE_11G, WIFI_PHY_RATE_54M, "54M"},   // 8
    {WIFI_PHY_MODE_HT20, WIFI_PHY_RATE_MCS0_LGI, "MCS0"},  // 9
    {WIFI_PHY_MODE_HT20, WIFI_PHY_RATE_MCS3_LGI, "MCS3"},  // 10
    {WIFI_PHY_MODE_HT20, WIFI_PHY_RATE_MCS5_LGI, "MCS5"},  // 11
};
struct Case { uint8_t rate_idx; uint16_t size; uint16_t pps; int8_t txp; };  // txp 0 = default
static const Case CASES_BASE[] = {
    {0, 250, 0, 0}, {1, 250, 0, 0}, {2, 250, 0, 0}, {3, 250, 0, 0},
    {0, 1470, 0, 0}, {1, 1470, 0, 0}, {2, 1470, 0, 0}, {3, 1470, 0, 0},
    {0, 250, 100, 0}, {2, 250, 100, 0}, {0, 1000, 50, 0}, {2, 1000, 50, 0},
};
// The audio stream: 7 SBC frames (644 B) + 1 redundant copy + headers = 1322 B every 18.7 ms.
static const uint16_t AUDIO_SIZE = 1322, AUDIO_PPS = 54;
static const Case CASES_PHY[] = {
    {1, AUDIO_SIZE, AUDIO_PPS, 0}, {4, AUDIO_SIZE, AUDIO_PPS, 0}, {5, AUDIO_SIZE, AUDIO_PPS, 0},
    {6, AUDIO_SIZE, AUDIO_PPS, 0}, {2, AUDIO_SIZE, AUDIO_PPS, 0}, {7, AUDIO_SIZE, AUDIO_PPS, 0},
    {8, AUDIO_SIZE, AUDIO_PPS, 0}, {9, AUDIO_SIZE, AUDIO_PPS, 0}, {10, AUDIO_SIZE, AUDIO_PPS, 0},
    {11, AUDIO_SIZE, AUDIO_PPS, 0}, {3, AUDIO_SIZE, AUDIO_PPS, 0},
};
static const Case CASES_SAT[] = {
    {1, AUDIO_SIZE, AUDIO_PPS, 20}, {1, AUDIO_SIZE, AUDIO_PPS, 14}, {1, AUDIO_SIZE, AUDIO_PPS, 8}, {1, AUDIO_SIZE, AUDIO_PPS, 2},
    {2, AUDIO_SIZE, AUDIO_PPS, 20}, {2, AUDIO_SIZE, AUDIO_PPS, 14}, {2, AUDIO_SIZE, AUDIO_PPS, 8}, {2, AUDIO_SIZE, AUDIO_PPS, 2},
    {3, AUDIO_SIZE, AUDIO_PPS, 20}, {3, AUDIO_SIZE, AUDIO_PPS, 14}, {3, AUDIO_SIZE, AUDIO_PPS, 8}, {3, AUDIO_SIZE, AUDIO_PPS, 2},
};
struct Suite { const Case *cases; int n; int64_t case_us; const char *name; };
static const Suite SUITES[] = {
    {CASES_BASE, sizeof(CASES_BASE) / sizeof(Case), 5000000, "base"},
    {CASES_PHY, sizeof(CASES_PHY) / sizeof(Case), 20000000, "phy"},
    {CASES_SAT, sizeof(CASES_SAT) / sizeof(Case), 10000000, "sat"},
};

static SemaphoreHandle_t g_sent = nullptr;
static temperature_sensor_handle_t g_ts = nullptr;
static uint32_t g_temp_ms = 0;
static volatile uint32_t g_cb_fail = 0;

// rx accumulation (written in the wifi task, read in loop)
struct Acc {
  bool active; uint16_t round; uint8_t case_id; uint8_t rate_idx; uint16_t size; uint16_t pps; int8_t txp;
  uint32_t n, seq_min, seq_max, seq_last; uint64_t bytes; int64_t t_first, t_last; int32_t rssi_sum; int8_t rssi_min;
  uint32_t burst[4];  // runs of consecutive lost packets: 1, 2, 3-5, 6+
  uint32_t max_gap;
};
static portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;
static Acc g_cur = {}, g_done = {};
static volatile bool g_done_ready = false;

void EspnowBench::send_cb_(const esp_now_send_info_t *info, esp_now_send_status_t status) {
  if (status != ESP_NOW_SEND_SUCCESS) g_cb_fail++;
  if (g_sent) xSemaphoreGive(g_sent);
}

void EspnowBench::recv_cb_(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  int64_t now = esp_timer_get_time();
  if (len < (int) sizeof(Pkt)) return;
  Pkt p;
  memcpy(&p, data, sizeof(p));
  if (p.magic != MAGIC) return;
  int rssi = info->rx_ctrl ? info->rx_ctrl->rssi : 0;
  portENTER_CRITICAL(&g_mux);
  if (g_cur.active && (g_cur.round != p.round || g_cur.case_id != p.case_id)) {
    g_done = g_cur;
    g_done_ready = true;
    g_cur.active = false;
  }
  if (!g_cur.active) {
    g_cur = {};
    g_cur.active = true; g_cur.round = p.round; g_cur.case_id = p.case_id; g_cur.rate_idx = p.rate_idx;
    g_cur.size = p.size; g_cur.pps = p.pps; g_cur.txp = p.txp; g_cur.seq_min = p.seq; g_cur.seq_max = p.seq;
    g_cur.seq_last = p.seq; g_cur.t_first = now;
    g_cur.rssi_min = 0;
  } else if (p.seq > g_cur.seq_last + 1) {
    uint32_t gap = p.seq - g_cur.seq_last - 1;  // one broadcast sender: packets arrive in order
    g_cur.burst[gap == 1 ? 0 : gap == 2 ? 1 : gap <= 5 ? 2 : 3]++;
    if (gap > g_cur.max_gap) g_cur.max_gap = gap;
  }
  if (p.seq > g_cur.seq_last) g_cur.seq_last = p.seq;
  g_cur.n++;
  g_cur.bytes += len;
  if (p.seq < g_cur.seq_min) g_cur.seq_min = p.seq;
  if (p.seq > g_cur.seq_max) g_cur.seq_max = p.seq;
  g_cur.t_last = now;
  g_cur.rssi_sum += rssi;
  if (rssi < g_cur.rssi_min) g_cur.rssi_min = rssi;
  portEXIT_CRITICAL(&g_mux);
}

static void print_acc(const Acc &a) {
  uint32_t expect = a.seq_max - a.seq_min + 1;
  double dur = (a.t_last - a.t_first) / 1e6;
  double kbps = dur > 0 ? a.bytes * 8.0 / dur / 1000.0 : 0;
  ESP_LOGI(TAG, "RX round=%u case=%u rate=%s size=%u pps=%u rx=%u expect=%u loss=%.2f%% goodput=%.1fkbps pkt/s=%.1f rssi_avg=%.1f rssi_min=%d dur=%.2fs txp=%d bursts=%u/%u/%u/%u maxgap=%u",
           a.round, a.case_id, RATES[a.rate_idx].name, a.size, a.pps, (unsigned) a.n, (unsigned) expect,
           100.0 * (1.0 - (double) a.n / expect), kbps, dur > 0 ? a.n / dur : 0, (double) a.rssi_sum / a.n,
           a.rssi_min, dur, a.txp, (unsigned) a.burst[0], (unsigned) a.burst[1], (unsigned) a.burst[2],
           (unsigned) a.burst[3], (unsigned) a.max_gap);
}

void EspnowBench::setup() {
  temperature_sensor_config_t tc = TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
  if (temperature_sensor_install(&tc, &g_ts) == ESP_OK) temperature_sensor_enable(g_ts); else g_ts = nullptr;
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
  uint32_t ver = 0;
  esp_now_get_version(&ver);
  ESP_LOGI(TAG, "ESP-NOW version %u, role %s, channel %u, suite %s", (unsigned) ver, tx_ ? "TX" : "RX", channel_,
           tx_ ? SUITES[suite_].name : "-");
  if (tx_) {
    esp_now_peer_info_t peer = {};
    memcpy(peer.peer_addr, BCAST, 6);
    peer.channel = 0;
    peer.ifidx = WIFI_IF_STA;
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_now_add_peer(&peer));
    g_sent = xSemaphoreCreateBinary();
    esp_now_register_send_cb(send_cb_);
    xTaskCreate(task_entry_, "bw_tx", 4096, this, 5, nullptr);
  } else {
    esp_now_register_recv_cb(recv_cb_);
  }
}

void EspnowBench::task_entry_(void *arg) { static_cast<EspnowBench *>(arg)->tx_task_(); }

void EspnowBench::tx_task_() {
  static uint8_t buf[1470];
  memset(buf, 0x55, sizeof(buf));
  vTaskDelay(pdMS_TO_TICKS(3000));
  const Suite &su = SUITES[suite_];
  int8_t txp_set = -1;
  for (uint16_t round = 1;; round++) {
    for (int c = 0; c < su.n; c++) {
      const Case &cs = su.cases[c];
      int8_t txp = cs.txp ? cs.txp : 20;  // 20 dBm = the default limit
      if (txp != txp_set) {
        esp_err_t pe = esp_wifi_set_max_tx_power(txp * 4);  // unit 0.25 dBm
        if (pe != ESP_OK) ESP_LOGW(TAG, "tx power %d dBm: %s", txp, esp_err_to_name(pe));
        txp_set = txp;
        vTaskDelay(pdMS_TO_TICKS(50));
      }
      esp_now_rate_config_t rc = {};
      rc.phymode = RATES[cs.rate_idx].mode;
      rc.rate = RATES[cs.rate_idx].rate;
      rc.ersu = false;
      rc.dcm = false;
      esp_err_t re = esp_now_set_peer_rate_config(BCAST, &rc);
      if (re != ESP_OK) ESP_LOGW(TAG, "rate %s: %s", RATES[cs.rate_idx].name, esp_err_to_name(re));
      uint32_t sent = 0, err = 0, timeouts = 0;
      uint32_t fail0 = g_cb_fail;
      int64_t t0 = esp_timer_get_time(), next = t0;
      int64_t period = cs.pps ? 1000000 / cs.pps : 0;
      while (esp_timer_get_time() - t0 < su.case_us) {
        if (period) {
          int64_t now = esp_timer_get_time();
          while (next - now > 2000) { vTaskDelay(1); now = esp_timer_get_time(); }
          if (next > now) esp_rom_delay_us(next - now);
          next += period;
        }
        Pkt p = {MAGIC, round, (uint8_t) c, cs.rate_idx, cs.size, cs.pps, sent, cs.txp};
        memcpy(buf, &p, sizeof(p));
        xSemaphoreTake(g_sent, 0);
        if (esp_now_send(BCAST, buf, cs.size) != ESP_OK) {
          err++;
          vTaskDelay(1);
          continue;
        }
        sent++;
        if (xSemaphoreTake(g_sent, pdMS_TO_TICKS(100)) != pdTRUE) timeouts++;
      }
      double dur = (esp_timer_get_time() - t0) / 1e6;
      ESP_LOGI(TAG, "TX round=%u case=%u rate=%s size=%u pps=%u txp=%d sent=%u pkt/s=%.1f offered=%.1fkbps send_err=%u cb_fail=%u cb_timeout=%u",
               round, c, RATES[cs.rate_idx].name, cs.size, cs.pps, cs.txp, (unsigned) sent, sent / dur,
               sent * cs.size * 8.0 / dur / 1000.0, (unsigned) err, (unsigned) (g_cb_fail - fail0), (unsigned) timeouts);
      vTaskDelay(pdMS_TO_TICKS(1000));
    }
  }
}

void EspnowBench::loop() {
  uint32_t ms = esp_timer_get_time() / 1000;
  if (g_ts && ms - g_temp_ms >= 5000) {
    g_temp_ms = ms;
    float t;
    if (temperature_sensor_get_celsius(g_ts, &t) == ESP_OK) ESP_LOGI(TAG, "TEMP %.1f", t);
  }
  if (tx_) return;
  Acc d = {};
  bool have = false;
  portENTER_CRITICAL(&g_mux);
  if (g_done_ready) { d = g_done; g_done_ready = false; have = true; }
  else if (g_cur.active && esp_timer_get_time() - g_cur.t_last > 800000) { d = g_cur; g_cur.active = false; have = true; }
  portEXIT_CRITICAL(&g_mux);
  if (have) print_acc(d);
}

}  // namespace espnow_bench
}  // namespace esphome
