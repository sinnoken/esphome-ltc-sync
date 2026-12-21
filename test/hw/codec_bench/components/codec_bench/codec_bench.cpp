// Codec bench (docs/dev/audio-reference.md experiment 1, docs/dev/test-results/2026-12-06.md A1).
// Not product code. Runs once at boot on one XIAO ESP32C3, Wi-Fi off.
//
// For every configuration: encode + decode `seconds` of a deterministic
// two-channel test signal with Espressif esp_audio_codec, and print one line:
//   - bytes per frame, frame length and bitrate (what goes on the air)
//   - encode and decode CPU (% of real time at the current CPU clock) and the
//     slowest single frame (sets the buffer / latency floor)
//   - heap taken by the encoder and decoder, smallest stack headroom
//   - digital SNR per channel: decoded vs. original after aligning the codec
//     delay and the best gain. Perceptual codecs (Opus, LC3, SBC) score lower
//     on waveform SNR than they sound; compare configurations of the same codec
//     with it, and listen before choosing.
// Variants with "loss=5" drop 5 % of the frames (fixed pseudo-random pattern):
// with packet-loss concealment where the decoder offers it, otherwise the lost
// frame is played as silence.
//
// Test signal (16-bit, both channels with a little deterministic white noise so
// that the delay search has a single peak):
//   L: tones 220 / 1000 / 3150 / 7000 / 12000 Hz (those below 0.45 fs), or with
//      `ltc_left: true` our own 25 fps LTC (ltc_core.h encoder, square wave at
//      half scale, no noise). Then every transition of the decoded L channel is
//      found (zero crossing with hysteresis, interpolated) and compared with the
//      transition times of the source: edge error (constant codec delay removed),
//      missed and extra transitions. That tells whether the track still carries
//      usable timing after the codec and after frame loss.
//   R: one tone stepping every 0.25 s through 300 / 800 / 2000 / 5000 / 9000 / 14000 Hz
#include "codec_bench.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <esp_heap_caps.h>
#include <esp_private/esp_clk.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "esp_audio_dec.h"
#include "esp_audio_dec_default.h"
#include "esp_audio_enc.h"
#include "esp_audio_enc_default.h"
#include "esp_adpcm_dec.h"
#include "esp_adpcm_enc.h"
#include "esp_lc3_dec.h"
#include "esp_lc3_enc.h"
#include "esp_opus_dec.h"
#include "esp_opus_enc.h"
#include "esp_sbc_dec.h"
#include "esp_sbc_enc.h"
#include "ltc_core.h"

namespace esphome {
namespace codec_bench {

static const char *const TAG = "codec";

// ---------------------------------------------------------------- signal
static int16_t g_sin[1024];
static void init_sin() {
  for (int i = 0; i < 1024; i++) g_sin[i] = (int16_t) lrintf(32767.0f * sinf(2.0f * (float) M_PI * i / 1024.0f));
}
static inline int32_t sin_at(uint32_t phase) { return g_sin[phase >> 22]; }
static inline uint32_t hash32(uint32_t x) {
  x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16;
  return x;
}
struct Sig {
  uint32_t sr;
  uint32_t incL[5]; int nL;
  uint32_t incR[6]; bool okR[6];
  uint32_t seg;
  bool ltc = false;
  uint32_t bit_len = 0, frame_len = 0;
  mutable int64_t cached_frame = -1;
  mutable ltc_core::Frame fr;
  void init(uint32_t fs, bool use_ltc) {
    sr = fs;
    ltc = use_ltc;
    bit_len = fs / 2000;  // 25 fps x 80 bits
    frame_len = bit_len * 80;
    cached_frame = -1;
    static const uint32_t fl[5] = {220, 1000, 3150, 7000, 12000};
    static const uint32_t fr[6] = {300, 800, 2000, 5000, 9000, 14000};
    nL = 0;
    for (uint32_t f : fl)
      if (f < fs * 45 / 100) incL[nL++] = (uint32_t) (((uint64_t) f << 32) / fs);
    for (int i = 0; i < 6; i++) {
      okR[i] = fr[i] < fs * 45 / 100;
      incR[i] = (uint32_t) (((uint64_t) fr[i] << 32) / fs);
    }
    seg = fs / 4;
  }
  const ltc_core::Frame &frame_at(uint32_t k) const {
    if ((int64_t) k != cached_frame) {
      cached_frame = k;
      fr = ltc_core::encode_frame(ltc_core::frames_to_timecode(90000 + k, ltc_core::Rate::FPS_25),
                                  ltc_core::Rate::FPS_25);
    }
    return fr;
  }
  // number of transitions from the start of the frame up to sample n (inclusive of the one at n)
  inline int ltc_level(uint32_t n) const {
    uint32_t k = n / frame_len, p = n % frame_len, b = p / bit_len, h = p % bit_len;
    const ltc_core::Frame &f = frame_at(k);
    int t = (int) b + 1;
    for (uint32_t i = 0; i < b; i++) t += f.bit(i);
    if (h >= bit_len / 2 && f.bit(b)) t++;
    return t & 1;
  }
  // is there a source transition exactly at sample position e?
  inline bool ltc_edge_at(uint32_t e) const {
    uint32_t p = e % frame_len, h = p % bit_len;
    if (h == 0) return true;
    if (h != bit_len / 2) return false;
    return frame_at(e / frame_len).bit(p / bit_len);
  }
  inline int16_t at(uint32_t n, int ch) const {
    if (ch == 0 && ltc) return ltc_level(n) ? 16383 : -16384;
    int32_t s = ((int32_t) (hash32(n * 2 + ch) >> 16) - 32768) / 20;  // about -26 dBFS noise
    if (ch == 0) {
      for (int i = 0; i < nL; i++) s += sin_at(n * incL[i]) * 4 / 33;  // 0.12 FS each
    } else {
      int k = (n / seg) % 6;
      if (okR[k]) s += sin_at((n % seg) * incR[k]) * 2 / 5;  // 0.4 FS
    }
    if (s > 32767) s = 32767;
    if (s < -32768) s = -32768;
    return (int16_t) s;
  }
};

// ---------------------------------------------------------------- compare
static const int WIN = 4096, MAXLAG = 2048;
struct Cmp {
  const Sig *sig;
  uint32_t idx = 0;       // decoded stereo samples seen
  uint32_t w0 = 0;        // window start
  int16_t win[2][WIN];
  int lag = -1;
  int64_t rr[2] = {0, 0}, dd[2] = {0, 0}, dr[2] = {0, 0};
  // LTC edge check on L
  int state = 0;            // -1 low, +1 high, 0 unknown (hysteresis)
  int16_t prev = 0;
  uint32_t edges = 0, extra = 0, expected = 0, first_src = 0, last_src = 0;
  double esum = 0, esq = 0, emin = 1e9, emax = -1e9;
  void begin(const Sig *s) {
    sig = s; idx = 0; lag = -1; w0 = s->sr * 3 / 10;
    for (int c = 0; c < 2; c++) rr[c] = dd[c] = dr[c] = 0;
    state = 0; prev = 0; edges = extra = expected = 0; first_src = last_src = 0;
    esum = esq = 0; emin = 1e9; emax = -1e9;
  }
  void ltc_sample(int16_t v) {
    const int16_t T = 4000;
    int ns = v > T ? 1 : (v < -T ? -1 : state);
    if (state != 0 && ns != state) {
      // crossing of zero between the last sample on the old side and now: walk back to it
      double x = (double) idx - lag;  // source position of this sample
      double cross = x - 1.0 + (prev != v ? (double) prev / (double) (prev - v) : 0.5);
      if (prev * (int32_t) v > 0) cross = x - 0.5;  // passed zero earlier (slow edge); rough
      uint32_t half = sig->bit_len / 2;
      double q = cross / half;
      uint32_t e = (uint32_t) llround(q) * half;
      double err = cross - e;
      if (sig->ltc_edge_at(e) && fabs(err) < half / 2.0) {
        if (edges == 0) first_src = e;
        last_src = e;
        edges++;
        esum += err; esq += err * err;
        if (err < emin) emin = err;
        if (err > emax) emax = err;
      } else {
        extra++;
      }
    }
    if (ns != 0) state = ns;
    prev = v;
  }
  uint32_t count_expected() const {
    uint32_t n = 0, half = sig->bit_len / 2;
    if (edges == 0) return 0;
    for (uint32_t e = first_src; e <= last_src; e += half) n += sig->ltc_edge_at(e);
    return n;
  }
  void find_lag() {
    // L channel; the R tone steps make it ambiguous less often, but L has 5 tones + noise
    // reference from w0 - MAXLAG to w0 + WIN, computed once
    static int16_t ref[WIN + MAXLAG];
    for (int i = 0; i < WIN + MAXLAG; i++) ref[i] = sig->at(w0 - MAXLAG + i, 0);
    int64_t best = INT64_MIN;
    int bl = 0;
    for (int l = 0; l <= MAXLAG; l++) {
      const int16_t *r = ref + MAXLAG - l;
      int64_t acc = 0;
      for (int i = 0; i < WIN; i++) acc += (int32_t) win[0][i] * r[i];
      if (acc > best) { best = acc; bl = l; }
      if ((l & 127) == 0) vTaskDelay(1);
    }
    lag = bl;
  }
  void push(const int16_t *pcm, int frames) {
    for (int i = 0; i < frames; i++, idx++) {
      if (lag < 0) {
        if (idx >= w0 && idx < w0 + WIN) {
          win[0][idx - w0] = pcm[2 * i];
          win[1][idx - w0] = pcm[2 * i + 1];
        }
        if (idx + 1 == w0 + WIN) find_lag();
        continue;
      }
      if (sig->ltc) ltc_sample(pcm[2 * i]);
      for (int c = 0; c < 2; c++) {
        int32_t d = pcm[2 * i + c], r = sig->at(idx - lag, c);
        rr[c] += (int64_t) r * r; dd[c] += (int64_t) d * d; dr[c] += (int64_t) d * r;
      }
    }
  }
  float snr(int c) const {
    if (rr[c] == 0) return NAN;
    double g = (double) dr[c] / rr[c];
    double noise = (double) dd[c] - 2 * g * dr[c] + g * g * rr[c];
    double sigp = g * g * rr[c];
    if (noise <= 0) return 99.0f;
    return (float) (10.0 * log10(sigp / noise));
  }
};
static Cmp g_cmp;

// ---------------------------------------------------------------- configs
enum Kind { SBC, OPUS, LC3, ADPCM };
struct Conf {
  Kind kind;
  uint32_t sr;
  int p1, p2;  // SBC: bitpool, -; OPUS: bitrate, frame enum; LC3: nbyte/ch, frame_dms; ADPCM: -
  int loss;    // percent
  const char *note;
};
static const Conf CONFS[] = {
    {SBC, 48000, 12, 0, 0, "dual"}, {SBC, 48000, 20, 0, 0, "dual"}, {SBC, 48000, 32, 0, 0, "dual"},
    {SBC, 32000, 20, 0, 0, "dual"}, {SBC, 16000, 20, 0, 0, "dual"},
    {SBC, 48000, 20, 0, 5, "dual, no PLC (std SBC)"},
    {OPUS, 48000, 32000, ESP_OPUS_ENC_FRAME_DURATION_20_MS, 0, "audio c0"},
    {OPUS, 48000, 64000, ESP_OPUS_ENC_FRAME_DURATION_20_MS, 0, "audio c0"},
    {OPUS, 48000, 96000, ESP_OPUS_ENC_FRAME_DURATION_20_MS, 0, "audio c0"},
    {OPUS, 48000, 64000, ESP_OPUS_ENC_FRAME_DURATION_10_MS, 0, "audio c0"},
    {OPUS, 24000, 48000, ESP_OPUS_ENC_FRAME_DURATION_20_MS, 0, "audio c0"},
    {OPUS, 16000, 32000, ESP_OPUS_ENC_FRAME_DURATION_20_MS, 0, "audio c0"},
    {OPUS, 48000, 64000, ESP_OPUS_ENC_FRAME_DURATION_20_MS, 5, "audio c0, PLC"},
    {LC3, 48000, 40, 100, 0, "10 ms"}, {LC3, 48000, 60, 100, 0, "10 ms"}, {LC3, 48000, 100, 100, 0, "10 ms"},
    {LC3, 32000, 40, 100, 0, "10 ms"}, {LC3, 48000, 45, 75, 0, "7.5 ms"},
    {LC3, 48000, 60, 100, 5, "10 ms, PLC"},
    {ADPCM, 16000, 0, 0, 0, "IMA"}, {ADPCM, 32000, 0, 0, 0, "IMA"}, {ADPCM, 48000, 0, 0, 0, "IMA"},
    {ADPCM, 32000, 0, 0, 5, "IMA, no PLC"},
};
static const int N_CONFS = sizeof(CONFS) / sizeof(CONFS[0]);

static const char *kind_name(Kind k) {
  switch (k) {
    case SBC: return "SBC";
    case OPUS: return "Opus";
    case LC3: return "LC3";
    default: return "ADPCM";
  }
}

static bool open_pair(const Conf &c, esp_audio_enc_handle_t *enc, esp_audio_dec_handle_t *dec, bool *plc, char *param,
                      size_t plen) {
  esp_audio_enc_config_t ec = {};
  esp_audio_dec_cfg_t dc = {};
  *plc = false;
  static esp_sbc_enc_config_t sbc_e;
  static esp_sbc_dec_cfg_t sbc_d;
  static esp_opus_enc_config_t opus_e;
  static esp_opus_dec_cfg_t opus_d;
  static esp_lc3_enc_config_t lc3_e;
  static esp_lc3_dec_cfg_t lc3_d;
  static esp_adpcm_enc_config_t ad_e;
  static esp_adpcm_dec_cfg_t ad_d;
  switch (c.kind) {
    case SBC:
      sbc_e = {};
      sbc_e.sbc_mode = ESP_SBC_MODE_STD;
      sbc_e.allocation_method = ESP_SBC_ALLOC_LOUDNESS;
      sbc_e.ch_mode = ESP_SBC_CH_MODE_DUAL;
      sbc_e.sample_rate = c.sr;
      sbc_e.bits_per_sample = 16;
      sbc_e.bitpool = c.p1;
      sbc_e.block_length = 16;
      sbc_e.sub_bands_num = 8;
      ec = {ESP_AUDIO_TYPE_SBC, &sbc_e, sizeof(sbc_e)};
      sbc_d = {};
      sbc_d.sbc_mode = ESP_SBC_MODE_STD;
      sbc_d.ch_num = 2;
      sbc_d.enable_plc = 0;
      dc = {ESP_AUDIO_TYPE_SBC, &sbc_d, sizeof(sbc_d)};
      snprintf(param, plen, "bitpool=%d", c.p1);
      break;
    case OPUS: {
      opus_e = {};
      opus_e.sample_rate = c.sr;
      opus_e.channel = 2;
      opus_e.bits_per_sample = 16;
      opus_e.bitrate = c.p1;
      opus_e.frame_duration = (esp_opus_enc_frame_duration_t) c.p2;
      opus_e.application_mode = ESP_OPUS_ENC_APPLICATION_AUDIO;
      opus_e.complexity = 0;
      opus_e.enable_fec = false;
      opus_e.enable_dtx = false;
      opus_e.enable_vbr = false;
      ec = {ESP_AUDIO_TYPE_OPUS, &opus_e, sizeof(opus_e)};
      opus_d = {};
      opus_d.sample_rate = c.sr;
      opus_d.channel = 2;
      opus_d.frame_duration = (esp_opus_dec_frame_duration_t) c.p2;
      opus_d.self_delimited = false;
      dc = {ESP_AUDIO_TYPE_OPUS, &opus_d, sizeof(opus_d)};
      *plc = true;
      snprintf(param, plen, "target=%dkbps", c.p1 / 1000);
      break;
    }
    case LC3:
      lc3_e = {};
      lc3_e.sample_rate = c.sr;
      lc3_e.bits_per_sample = 16;
      lc3_e.channel = 2;
      lc3_e.frame_dms = c.p2;
      lc3_e.nbyte = c.p1;
      lc3_e.len_prefixed = 0;
      ec = {ESP_AUDIO_TYPE_LC3, &lc3_e, sizeof(lc3_e)};
      lc3_d = {};
      lc3_d.sample_rate = c.sr;
      lc3_d.channel = 2;
      lc3_d.bits_per_sample = 16;
      lc3_d.frame_dms = c.p2;
      lc3_d.nbyte = c.p1;
      lc3_d.is_cbr = 1;
      lc3_d.len_prefixed = 0;
      lc3_d.enable_plc = 1;
      dc = {ESP_AUDIO_TYPE_LC3, &lc3_d, sizeof(lc3_d)};
      *plc = true;
      snprintf(param, plen, "nbyte/ch=%d", c.p1);
      break;
    case ADPCM:
      ad_e = {};
      ad_e.sample_rate = c.sr;
      ad_e.channel = 2;
      ad_e.bits_per_sample = 16;
      ec = {ESP_AUDIO_TYPE_ADPCM, &ad_e, sizeof(ad_e)};
      ad_d = {};
      ad_d.sample_rate = c.sr;
      ad_d.channel = 2;
      ad_d.bits_per_sample = 4;
      dc = {ESP_AUDIO_TYPE_ADPCM, &ad_d, sizeof(ad_d)};
      snprintf(param, plen, "4-bit");
      break;
  }
  if (esp_audio_enc_open(&ec, enc) != ESP_AUDIO_ERR_OK) return false;
  if (esp_audio_dec_open(&dc, dec) != ESP_AUDIO_ERR_OK) {
    esp_audio_enc_close(*enc);
    return false;
  }
  return true;
}

// ---------------------------------------------------------------- run
void CodecBench::setup() {
  xTaskCreate(task_entry_, "codec_bench", 48 * 1024, this, 3, nullptr);
}
void CodecBench::task_entry_(void *arg) {
  static_cast<CodecBench *>(arg)->run_();
  vTaskDelete(nullptr);
}

void CodecBench::run_() {
  vTaskDelay(pdMS_TO_TICKS(2000));
  init_sin();
  esp_audio_enc_register_default();
  esp_audio_dec_register_default();
  ESP_LOGI(TAG, "codec bench start: %d s per config, CPU %u MHz, free heap %u", seconds_,
           (unsigned) (esp_clk_cpu_freq() / 1000000), (unsigned) heap_caps_get_free_size(MALLOC_CAP_8BIT));
  static Sig sig;
  for (int ci = 0; ci < N_CONFS; ci++) {
    const Conf &c = CONFS[ci];
    sig.init(c.sr, ltc_left_);
    char param[32];
    esp_audio_enc_handle_t enc = nullptr;
    esp_audio_dec_handle_t dec = nullptr;
    bool plc = false;
    size_t h0 = heap_caps_get_free_size(MALLOC_CAP_8BIT);
    if (!open_pair(c, &enc, &dec, &plc, param, sizeof(param))) {
      ESP_LOGW(TAG, "%s sr=%u %s: open failed", kind_name(c.kind), (unsigned) c.sr, CONFS[ci].note);
      continue;
    }
    size_t h1 = heap_caps_get_free_size(MALLOC_CAP_8BIT);
    int in_size = 0, out_size = 0;
    esp_audio_enc_get_frame_size(enc, &in_size, &out_size);
    int spf = in_size / 4;  // stereo 16-bit samples per frame
    int16_t *pcm = (int16_t *) malloc(in_size);
    uint8_t *bits = (uint8_t *) malloc(out_size);
    int dec_cap = 16384;
    uint8_t *dout = (uint8_t *) malloc(dec_cap);
    if (!pcm || !bits || !dout) {
      ESP_LOGW(TAG, "alloc failed");
      free(pcm); free(bits); free(dout);
      esp_audio_enc_close(enc); esp_audio_dec_close(dec);
      continue;
    }
    g_cmp.begin(&sig);
    uint32_t total = c.sr * seconds_, n = 0, frames = 0, lost = 0, dec_err = 0;
    int64_t t_enc = 0, t_dec = 0, m_enc = 0, m_dec = 0;
    uint64_t bytes = 0;
    size_t hmin = h1;
    while (n + spf <= total) {
      for (int i = 0; i < spf; i++) {
        pcm[2 * i] = sig.at(n + i, 0);
        pcm[2 * i + 1] = sig.at(n + i, 1);
      }
      n += spf;
      esp_audio_enc_in_frame_t ein = {(uint8_t *) pcm, (uint32_t) in_size};
      esp_audio_enc_out_frame_t eout = {bits, (uint32_t) out_size, 0, 0};
      int64_t t0 = esp_timer_get_time();
      esp_audio_err_t er = esp_audio_enc_process(enc, &ein, &eout);
      int64_t t1 = esp_timer_get_time();
      if (er != ESP_AUDIO_ERR_OK) { dec_err++; continue; }
      t_enc += t1 - t0; m_enc = std::max(m_enc, t1 - t0);
      bytes += eout.encoded_bytes;
      frames++;
      bool drop = c.loss && (hash32(frames * 7919u) % 100) < (uint32_t) c.loss;
      esp_audio_dec_in_raw_t raw = {bits, eout.encoded_bytes, 0, ESP_AUDIO_DEC_RECOVERY_NONE};
      esp_audio_dec_out_frame_t dfr = {dout, (uint32_t) dec_cap, 0, 0};
      if (drop) {
        lost++;
        if (!plc) {  // play silence for one frame
          memset(dout, 0, spf * 4);
          g_cmp.push((int16_t *) dout, spf);
          continue;
        }
        raw.frame_recover = ESP_AUDIO_DEC_RECOVERY_PLC;
        raw.len = 0;  // nothing arrived
      }
      int guard = 0;
      bool plc_call = raw.frame_recover == ESP_AUDIO_DEC_RECOVERY_PLC;
      while ((raw.len > 0 || plc_call) && guard++ < 8) {
        int64_t t2 = esp_timer_get_time();
        er = esp_audio_dec_process(dec, &raw, &dfr);
        int64_t t3 = esp_timer_get_time();
        t_dec += t3 - t2; m_dec = std::max(m_dec, t3 - t2);
        if (er == ESP_AUDIO_ERR_BUFF_NOT_ENOUGH) {
          uint8_t *nb = (uint8_t *) realloc(dout, dfr.needed_size);
          if (!nb) break;
          dout = nb; dec_cap = dfr.needed_size; dfr.buffer = dout; dfr.len = dec_cap;
          continue;
        }
        if (er != ESP_AUDIO_ERR_OK) { dec_err++; break; }
        if (dfr.decoded_size) g_cmp.push((int16_t *) dout, dfr.decoded_size / 4);
        raw.buffer += raw.consumed;
        raw.len -= raw.consumed;
        if (plc_call) break;
      }
      size_t hf = heap_caps_get_free_size(MALLOC_CAP_8BIT);
      if (hf < hmin) hmin = hf;
      if ((frames & 31) == 0) vTaskDelay(1);  // let the idle task feed the watchdog
    }
    double secs = (double) n / c.sr;
    double frame_ms = 1000.0 * spf / c.sr;
    double kbps = bytes * 8.0 / secs / 1000.0;
    UBaseType_t stack_free = uxTaskGetStackHighWaterMark(nullptr);
    ESP_LOGI(TAG,
             "RESULT %s sr=%u %s (%s) loss=%d%% | frame %.1f ms, %.0f B/frame, %.0f kbps | enc %.1f%% (max %lld us) | "
             "dec %.1f%% (max %lld us) | heap %u B, run min free %u B, stack free %u B | lag %d | SNR L %.1f dB, R %.1f dB | "
             "lost %u, err %u",
             kind_name(c.kind), (unsigned) c.sr, param, c.note, c.loss, frame_ms, frames ? (double) bytes / frames : 0.0, kbps,
             100.0 * t_enc / (secs * 1e6), (long long) m_enc, 100.0 * t_dec / (secs * 1e6), (long long) m_dec,
             (unsigned) (h0 - h1), (unsigned) hmin, (unsigned) stack_free, g_cmp.lag, g_cmp.snr(0), g_cmp.snr(1),
             (unsigned) lost, (unsigned) dec_err);
    if (ltc_left_) {
      uint32_t exp = g_cmp.count_expected();
      double n_e = g_cmp.edges ? g_cmp.edges : 1, mean = g_cmp.esum / n_e;
      double sd = sqrt(std::max(0.0, g_cmp.esq / n_e - mean * mean));
      double us = 1e6 / c.sr;
      ESP_LOGI(TAG, "LTC   %s sr=%u %s loss=%d%% | edges %u of %u (missed %u), extra %u | edge error: delay residual %.1f us, std %.1f us, range %.1f..%.1f us",
               kind_name(c.kind), (unsigned) c.sr, param, c.loss, (unsigned) g_cmp.edges, (unsigned) exp,
               (unsigned) (exp > g_cmp.edges ? exp - g_cmp.edges : 0), (unsigned) g_cmp.extra, mean * us, sd * us,
               (g_cmp.emin - mean) * us, (g_cmp.emax - mean) * us);
    }
    free(pcm); free(bits); free(dout);
    esp_audio_enc_close(enc);
    esp_audio_dec_close(dec);
    vTaskDelay(pdMS_TO_TICKS(200));
  }
  ESP_LOGI(TAG, "codec bench done");
}

}  // namespace codec_bench
}  // namespace esphome
