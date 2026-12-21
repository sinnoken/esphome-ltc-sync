#include "ltc_log.h"  // first: ESPHome's log macros when built inside ESPHome
#include "ltc_audio.h"

#include <cinttypes>
#include <cmath>
#include <cstring>
#include <new>

#include <driver/gpio.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#if SOC_I2S_SUPPORTS_PDM_TX && SOC_I2S_HW_VERSION_2
#include <driver/i2s_pdm.h>
#define LTC_AUDIO_PDM 1
#else
#define LTC_AUDIO_PDM 0
#endif

#include "esp_sbc_dec.h"
#include "esp_sbc_enc.h"

namespace ltc_audio {

static const char *const TAG = "ltc_audio";
using namespace audio_core;

static Config stream_config() {
  Config c;
  c.rate_hz = RATE;
  c.channels = CH;
  c.frames_per_packet = FRAMES;
  c.samples_per_frame = FRAME_SAMPLES;
  c.redundancy = 1;
  c.delay_us = 60000;
  c.codec = Codec::SBC;
  return c;
}

static void track_heap(size_t *now, size_t *min) {
  *now = heap_caps_get_free_size(MALLOC_CAP_8BIT);
  *min = heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT);
}

void AudioEngine::task_entry_(void *arg) {
  AudioEngine *self = static_cast<AudioEngine *>(arg);
  if (self->tx_)
    self->tx_task_();
  else
    self->rx_task_();
}

// ---------------------------------------------------------------------------
// sender (base)
// ---------------------------------------------------------------------------
bool AudioEngine::start_sender(Link *link) {
  link_ = link;
  tx_ = true;
  // everything on the heap: nothing is reserved while audio is off
  sig_ = new (std::nothrow) TestSignal;
  pk_ = new (std::nothrow) Packetizer<1024>;
  pcm_ = new (std::nothrow) int16_t[BLOCK * CH];
  payload_ = new (std::nothrow) uint8_t[1024];
  pkt_ = new (std::nothrow) uint8_t[ESPNOW_V2_MAX];
  if (sig_ == nullptr || pk_ == nullptr || pcm_ == nullptr || payload_ == nullptr || pkt_ == nullptr ||
      !sig_->init(TestSignalConfig())) {
    ESP_LOGE(TAG, "Audio sender: out of memory");
    return false;
  }
  esp_sbc_enc_config_t ec = {};
  ec.sbc_mode = ESP_SBC_MODE_STD;
  ec.allocation_method = ESP_SBC_ALLOC_LOUDNESS;  // as measured in A1 / A2
  ec.ch_mode = ESP_SBC_CH_MODE_DUAL;              // two independent tracks
  ec.sample_rate = RATE;
  ec.bits_per_sample = 16;
  ec.bitpool = BITPOOL;
  ec.block_length = 16;
  ec.sub_bands_num = 8;
  if (esp_sbc_enc_open(&ec, sizeof(ec), &enc_) != ESP_AUDIO_ERR_OK) {
    ESP_LOGE(TAG, "SBC encoder open failed");
    return false;
  }
  int in_size = 0, out_size = 0;
  esp_sbc_enc_get_frame_size(enc_, &in_size, &out_size);
  if (in_size != FRAME_SAMPLES * CH * 2 || out_size <= 0 || out_size * FRAMES > 1024) {
    ESP_LOGE(TAG, "SBC encoder: unexpected frame size %d -> %d", in_size, out_size);
    return false;
  }
  track_heap(&heap_free_, &heap_min_);
  if (xTaskCreate(task_entry_, "ltc_audio_tx", 6144, this, TASK_PRIO, &task_) != pdPASS) return false;
  ESP_LOGI(TAG, "Audio: sending the test signal (SBC 48 kHz dual, bitpool %d, %d frames per packet, 1 redundant, 11M)",
           BITPOOL, FRAMES);
  return true;
}

void AudioEngine::tx_task_() {
  int16_t *pcm = pcm_;
  uint8_t *payload = payload_;
  uint8_t *pkt = pkt_;
  const Config cfg = stream_config();
  Timeline tl;
  tl.origin_net_us = 0;  // sample 0 = net time 0 of the base's timeline
  tl.rate_hz = RATE;
  bool running = false;
  uint32_t tl_id = 0;
  int64_t next_first = 0;  // first sample of the next packet
  for (;;) {
    int64_t now = esp_timer_get_time();
    double net, rate;
    if (!link_->net_time(now, &net, &rate)) {  // base on the AP timeline, not measured yet
      running = false;
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }
    int64_t cur = tl.net_to_index((int64_t) llround(net));  // sample being "captured" now
    uint32_t id = link_->timeline_id();
    if (!running || id != tl_id || cur - next_first > 4 * BLOCK || next_first - cur > 4 * BLOCK) {
      // (re)start on a block boundary: new session, receivers start over
      next_first = (floor_div(cur, BLOCK) + 1) * BLOCK;
      uint32_t session = esp_random();
      pk_->start(cfg, session, (uint64_t) next_first, link_->group_id());
      esp_sbc_enc_reset(enc_);
      if (running) {
        portENTER_CRITICAL(&lock_);
        txs_.restarts++;
        portEXIT_CRITICAL(&lock_);
      }
      portENTER_CRITICAL(&lock_);
      txs_.session = session;
      portEXIT_CRITICAL(&lock_);
      running = true;
      tl_id = id;
    }
    // a packet goes out once its last sample has been "captured" (as with a line input)
    int64_t end = next_first + BLOCK;
    if (cur < end) {
      double wait_us = ((double) tl.index_to_net(end) - net) / rate;
      int ms = (int) std::ceil(wait_us / 1000.0);
      vTaskDelay(pdMS_TO_TICKS(ms < 1 ? 1 : ms));
      continue;
    }
    sig_->fill(next_first, BLOCK, pcm);
    size_t len = 0;
    bool ok = true;
    int64_t t0 = esp_timer_get_time(), tmax = 0;
    for (int f = 0; f < FRAMES && ok; f++) {
      int64_t a = esp_timer_get_time();
      esp_audio_enc_in_frame_t in = {(uint8_t *) (pcm + f * FRAME_SAMPLES * CH), (uint32_t) (FRAME_SAMPLES * CH * 2)};
      esp_audio_enc_out_frame_t out = {payload + len, (uint32_t) (1024 - len), 0, 0};
      ok = esp_sbc_enc_process(enc_, &in, &out) == ESP_AUDIO_ERR_OK;
      len += out.encoded_bytes;
      int64_t d = esp_timer_get_time() - a;
      if (d > tmax) tmax = d;
    }
    int64_t t1 = esp_timer_get_time();
    next_first += BLOCK;
    if (!ok) {
      portENTER_CRITICAL(&lock_);
      txs_.encode_err++;
      portEXIT_CRITICAL(&lock_);
      running = false;  // restart the stream cleanly
      continue;
    }
    size_t n = pk_->make(payload, len, pkt, ESPNOW_V2_MAX);
    bool sent = n > 0 && link_->send(pkt, n);
    portENTER_CRITICAL(&lock_);
    if (sent) txs_.sent++;
    else txs_.send_fail++;
    txs_.enc_frames += FRAMES;
    txs_.enc_sum_us += t1 - t0;
    if (tmax > txs_.enc_max_us) txs_.enc_max_us = tmax;
    txs_.last_size = (uint16_t) n;
    portEXIT_CRITICAL(&lock_);
  }
}

// ---------------------------------------------------------------------------
// receiver
// ---------------------------------------------------------------------------
bool AudioEngine::start_receiver(Link *link, int audio_pin, int click_pin) {
  link_ = link;
  tx_ = false;
  audio_pin_ = audio_pin;
  click_pin_ = click_pin;
  q_ = xQueueCreate(RX_QUEUE, sizeof(RxItem));
  item_ = new (std::nothrow) RxItem;
  in_ = new (std::nothrow) RxItem;
  po_ = new (std::nothrow) Player;
  scratch_ = new (std::nothrow) int16_t[BLOCK * CH];
  if (q_ == nullptr || item_ == nullptr || in_ == nullptr || po_ == nullptr || scratch_ == nullptr) {
    ESP_LOGE(TAG, "Audio receiver: out of memory (needs about %u KB)",
             (unsigned) ((sizeof(Player) + RX_QUEUE * sizeof(RxItem) + 2 * sizeof(RxItem)) / 1024));
    return false;
  }
  esp_sbc_dec_cfg_t dc = {};
  dc.sbc_mode = ESP_SBC_MODE_STD;
  dc.ch_num = CH;
  dc.enable_plc = 0;  // concealment is ours (REPEAT_XFADE)
  if (esp_sbc_dec_open(&dc, sizeof(dc), &dec_) != ESP_AUDIO_ERR_OK) {
    ESP_LOGE(TAG, "SBC decoder open failed");
    return false;
  }
  if (click_pin_ >= 0) {
    gpio_reset_pin((gpio_num_t) click_pin_);
    gpio_set_direction((gpio_num_t) click_pin_, GPIO_MODE_OUTPUT);
    gpio_set_level((gpio_num_t) click_pin_, 0);
    esp_timer_create_args_t a = {};
    a.arg = this;
    a.callback = click_rise_cb_;
    a.name = "audio_click";
    esp_timer_create(&a, &rise_);
    a.callback = click_fall_cb_;
    a.name = "audio_click_end";
    esp_timer_create(&a, &fall_);
  }
  track_heap(&heap_free_, &heap_min_);
  // 7 KB of the stack is Playout::render()'s two block buffers
  if (xTaskCreate(task_entry_, "ltc_audio_rx", 12288, this, TASK_PRIO, &task_) != pdPASS) return false;
  ESP_LOGI(TAG, "Audio: receiving (D = 60 ms, jitter buffer %d blocks, playout %u B), PDM output GPIO %d, click pin %d",
           NSLOTS, (unsigned) sizeof(Player), LTC_AUDIO_PDM ? audio_pin_ : -1, click_pin_);
  return true;
}

void AudioEngine::on_packet(const uint8_t *data, int len, int64_t local_us) {
  if (q_ == nullptr || len <= 0 || len > (int) ESPNOW_V2_MAX) return;
  RxItem &tmp = *in_;  // used by the Wi-Fi task only
  tmp.local_us = local_us;
  tmp.len = (uint16_t) len;
  memcpy(tmp.data, data, len);
  if (xQueueSend(q_, &tmp, 0) != pdTRUE) {
    portENTER_CRITICAL(&lock_);
    rxs_.queue_drops++;
    portEXIT_CRITICAL(&lock_);
  }
}

#if LTC_AUDIO_PDM
static bool i2s_sent_cb(i2s_chan_handle_t, i2s_event_data_t *ev, void *ctx) {
  static_cast<AudioEngine *>(ctx)->isr_sent_(ev->size);
  return false;
}
static bool i2s_ovf_cb(i2s_chan_handle_t, i2s_event_data_t *, void *ctx) {
  static_cast<AudioEngine *>(ctx)->isr_underrun_();
  return false;
}
#endif

void AudioEngine::isr_sent_(size_t bytes) {
  int64_t t = esp_timer_get_time();
  portENTER_CRITICAL_ISR(&lock_);
  isr_frames_ += (int64_t) (bytes / 2);  // mono, 16 bit
  isr_t_ = t;
  isr_seq_++;
  portEXIT_CRITICAL_ISR(&lock_);
}

bool AudioEngine::output_start_() {
#if LTC_AUDIO_PDM
  if (audio_pin_ >= 0) {
    i2s_chan_handle_t ch = nullptr;
    i2s_chan_config_t cc = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
    cc.dma_desc_num = DMA_BUFS;
    cc.dma_frame_num = CHUNK;
    cc.auto_clear = true;  // an underrun plays silence, not old data
    if (i2s_new_channel(&cc, &ch, nullptr) != ESP_OK) {
      ESP_LOGE(TAG, "i2s_new_channel failed");
      return false;
    }
    // DAC line mode, one line, mono: the pin feeds an RC low-pass (no PDM clock)
    i2s_pdm_tx_config_t pc = {};
    pc.clk_cfg = I2S_PDM_TX_CLK_DAC_DEFAULT_CONFIG(RATE);
    pc.slot_cfg = I2S_PDM_TX_SLOT_DAC_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO);
    pc.gpio_cfg.clk = I2S_GPIO_UNUSED;
    pc.gpio_cfg.dout = (gpio_num_t) audio_pin_;
#if SOC_I2S_PDM_MAX_TX_LINES > 1
    pc.gpio_cfg.dout2 = I2S_GPIO_UNUSED;
#endif
    if (i2s_channel_init_pdm_tx_mode(ch, &pc) != ESP_OK) {
      ESP_LOGE(TAG, "i2s_channel_init_pdm_tx_mode failed (GPIO%d)", audio_pin_);
      i2s_del_channel(ch);
      return false;
    }
    i2s_event_callbacks_t cbs = {};
    cbs.on_sent = i2s_sent_cb;
    cbs.on_send_q_ovf = i2s_ovf_cb;
    i2s_channel_register_event_callback(ch, &cbs, this);
    chan_ = ch;
    output_restart_();
    rxs_.output = true;
    return true;
  }
#else
  if (audio_pin_ >= 0) ESP_LOGW(TAG, "This chip has no PDM DAC output: audio statistics only");
#endif
  // no output: a simulated DAC paced by esp_timer, so the whole receive path runs
  dac_.reset(RATE, esp_timer_get_time(), 0);
  written_ = 0;
  return true;
}

// (Re)start the DMA with silence: frame 0 plays at enable, the first frame we
// write is frame `written_` (after the preloaded silence).
void AudioEngine::output_restart_() {
#if LTC_AUDIO_PDM
  i2s_chan_handle_t ch = (i2s_chan_handle_t) chan_;
  static bool enabled = false;  // one receiver per device
  if (enabled) i2s_channel_disable(ch);
  enabled = true;
  memset(mono_, 0, sizeof(mono_));  // silence
  size_t total = 0;
  for (int i = 0; i < DMA_BUFS; i++) {
    size_t n = 0;
    if (i2s_channel_preload_data(ch, mono_, sizeof(mono_), &n) != ESP_OK || n == 0) break;
    total += n;
  }
  portENTER_CRITICAL(&lock_);
  isr_frames_ = 0;
  isr_seq_ = 0;
  seen_seq_ = 0;
  portEXIT_CRITICAL(&lock_);
  underrun_ = false;
  int64_t t = esp_timer_get_time();
  i2s_channel_enable(ch);
  dac_.reset(RATE, t, 0);
  written_ = (int64_t) (total / 2);
#endif
}

void AudioEngine::new_stream_(uint32_t session) {
  // a new sender session (base restarted / timeline changed): start over
  po_->~Player();
  new (po_) Player();
  Timeline tl;
  tl.origin_net_us = 0;
  tl.rate_hz = RATE;
  ConcealConfig cc;  // REPEAT_XFADE, 3 ms crossfade (decided 2026-12-07)
  po_->configure(stream_config(), tl, cc);
  esp_sbc_dec_reset(dec_);
  session_ = session;
  session_active_ = true;
  portENTER_CRITICAL(&lock_);
  rxs_.sessions++;
  rxs_.session = session;
  rxs_.click_seen = false;
  portEXIT_CRITICAL(&lock_);
  ESP_LOGI(TAG, "Audio: stream %08" PRIX32, session);
}

int AudioEngine::decode_(const uint8_t *p, size_t len, int16_t *pcm, int max) {
  esp_audio_dec_in_raw_t raw = {(uint8_t *) p, (uint32_t) len, 0, ESP_AUDIO_DEC_RECOVERY_NONE};
  int total = 0, frames = 0;
  int64_t tmax = 0, t0 = esp_timer_get_time();
  while (raw.len > 0 && total < max) {
    esp_audio_dec_out_frame_t out = {(uint8_t *) (pcm + total * CH), (uint32_t) ((max - total) * CH * 2), 0, 0};
    esp_audio_dec_info_t info;
    int64_t a = esp_timer_get_time();
    esp_audio_err_t er = esp_sbc_dec_decode(dec_, &raw, &out, &info);
    int64_t d = esp_timer_get_time() - a;
    if (er != ESP_AUDIO_ERR_OK || raw.consumed == 0) {
      portENTER_CRITICAL(&lock_);
      rxs_.dec_err++;
      portEXIT_CRITICAL(&lock_);
      return 0;
    }
    if (d > tmax) tmax = d;
    raw.buffer += raw.consumed;
    raw.len -= raw.consumed;
    total += (int) (out.decoded_size / (CH * 2));
    frames++;
  }
  int64_t t1 = esp_timer_get_time();
  portENTER_CRITICAL(&lock_);
  rxs_.dec_frames += frames;
  rxs_.dec_sum_us += t1 - t0;
  if (tmax > rxs_.dec_max_us) rxs_.dec_max_us = tmax;
  portEXIT_CRITICAL(&lock_);
  return total;
}

void AudioEngine::ingest_(const uint8_t *data, int len, int64_t local_us) {
  PacketView pv;
  if (!packet_parse(data, len, pv) || pv.hdr.codec != (uint8_t) Codec::SBC || pv.hdr.channels != CH ||
      pv.hdr.samples != BLOCK || pv.hdr.nframes != FRAMES || pv.hdr.group != link_->group_id()) {  // other group: dropped
    portENTER_CRITICAL(&lock_);
    rxs_.invalid++;
    portEXIT_CRITICAL(&lock_);
    return;
  }
  double now_net, rate;
  if (!link_->net_time(local_us, &now_net, &rate)) {  // receiver not synced yet
    portENTER_CRITICAL(&lock_);
    rxs_.no_clock++;
    portEXIT_CRITICAL(&lock_);
    return;
  }
  if (!session_active_ || pv.hdr.session != session_) new_stream_(pv.hdr.session);
  portENTER_CRITICAL(&lock_);
  rxs_.packets++;
  portEXIT_CRITICAL(&lock_);
  int64_t now = (int64_t) llround(now_net);
  auto &jb = po_->jb;
  // oldest copy first (the SBC decoder has state), like audio_core::ingest_packet
  for (int k = pv.hdr.red_count; k >= 0; k--) {
    const uint8_t *p = k == 0 ? pv.main : pv.red[k - 1];
    size_t n = k == 0 ? pv.main_len : pv.red_len[k - 1];
    int64_t first = pv.first_sample_of(k);
    if (first < 0) continue;
    if (!jb.wants(first)) {  // only classify: duplicate / late / stale
      jb.put(first, nullptr, 0, k > 0, now);
      continue;
    }
    int got = decode_(p, n, scratch_, BLOCK);
    if (got != BLOCK) continue;
    // where is the click in the decoded audio? (expected at multiples of 48000;
    // the difference is the codec delay, the same on every receiver)
    for (int i = 0; i < BLOCK; i++) {
      if (scratch_[i * CH] > 20000) {
        int64_t idx = first + i;
        int64_t off = idx - floor_div(idx + (int64_t) RATE / 2, RATE) * RATE;
        portENTER_CRITICAL(&lock_);
        if (!rxs_.click_seen) {
          rxs_.click_offset = (int) off;
          rxs_.click_seen = true;
        }
        portEXIT_CRITICAL(&lock_);
        break;
      }
    }
    jb.put(first, scratch_, BLOCK, k > 0, now);
  }
}

void AudioEngine::click_rise_cb_(void *arg) {
  AudioEngine *self = static_cast<AudioEngine *>(arg);
  gpio_set_level((gpio_num_t) self->click_pin_, 1);
  esp_timer_start_once(self->fall_, 1000);
}
void AudioEngine::click_fall_cb_(void *arg) {
  gpio_set_level((gpio_num_t) static_cast<AudioEngine *>(arg)->click_pin_, 0);
}

void AudioEngine::schedule_click_(double local_us) {
  if (rise_ == nullptr || esp_timer_is_active(rise_)) return;
  int64_t d = (int64_t) llround(local_us) - esp_timer_get_time();
  if (d <= 0) return;
  esp_timer_start_once(rise_, (uint64_t) d);
  portENTER_CRITICAL(&lock_);
  rxs_.clicks_marked++;
  portEXIT_CRITICAL(&lock_);
}

// One output chunk: the playout gets the net time at which its first frame
// leaves the DAC, measured on the DAC's own clock (DacClock).
void AudioEngine::render_chunk_() {
  double play_local = dac_.time_of(written_) + (double) OUTPUT_LATENCY_US;
  double net, rate;
  bool have_clock = link_->net_time((int64_t) llround(play_local), &net, &rate);
  if (have_clock && session_active_) {
    if (!po_->started()) po_->start(net);
    // one output frame = 1 / fs_dac local seconds = rate * 48000 / fs_dac stream frames
    po_->set_feedforward(rate * (double) RATE / dac_.rate_hz());
    po_->render(stereo_, CHUNK, net);
    if (click_pin_ >= 0) {
      double ratio = po_->rs.ratio();
      double pos0 = po_->rs.position() - po_->conceal.latency() - CHUNK * ratio;
      double off = click_in_chunk(pos0, ratio, CHUNK, (int64_t) RATE);
      if (off >= 0) schedule_click_(play_local + off * 1e6 / dac_.rate_hz());
    }
  } else {
    memset(stereo_, 0, sizeof(stereo_));
  }
  // one PDM line: track 1 (left) for now; track selection comes with the analog step
  for (int i = 0; i < CHUNK; i++) mono_[i] = stereo_[i * CH];
  written_ += CHUNK;
}

void AudioEngine::publish_rx_() {
  size_t hf, hm;
  track_heap(&hf, &hm);
  portENTER_CRITICAL(&lock_);
  heap_free_ = hf;
  heap_min_ = hm;
  rxs_.jb = po_->jb.stats();
  rxs_.err_samples = po_->stats.err_samples;
  rxs_.ratio = po_->stats.ratio;
  rxs_.resyncs = po_->stats.resyncs;
  rxs_.fifo_overflows = po_->rs.overflows;
  rxs_.dac_ppm = dac_.ppm();
  rxs_.playing = po_->started();
  rxs_.have_stream = session_active_;
  portEXIT_CRITICAL(&lock_);
}

void AudioEngine::rx_task_() {
  // the output starts here, so the DMA never runs before its writer exists
  if (!output_start_()) {
    ESP_LOGE(TAG, "Audio output failed: statistics only");
    chan_ = nullptr;
    dac_.reset(RATE, esp_timer_get_time(), 0);
    written_ = 0;
  }
  for (;;) {
    bool pdm = chan_ != nullptr;
    // packets: decode into the jitter buffer (without PDM, wait here instead of in the DMA write)
    if (xQueueReceive(q_, item_, pdm ? 0 : pdMS_TO_TICKS(5)) == pdTRUE) {
      do {
        ingest_(item_->data, item_->len, item_->local_us);
      } while (xQueueReceive(q_, item_, 0) == pdTRUE);
    }
#if LTC_AUDIO_PDM
    if (pdm) {
      if (underrun_) {
        portENTER_CRITICAL(&lock_);
        rxs_.underruns++;
        portEXIT_CRITICAL(&lock_);
        output_restart_();
      }
      portENTER_CRITICAL(&lock_);
      uint32_t seq = isr_seq_;
      int64_t t = isr_t_, f = isr_frames_;
      portEXIT_CRITICAL(&lock_);
      if (seq != seen_seq_) {
        seen_seq_ = seq;
        dac_.on_done(t, f);
      }
      render_chunk_();
      size_t w = 0;
      // blocks until a DMA buffer is free (every 5 ms)
      i2s_channel_write((i2s_chan_handle_t) chan_, mono_, sizeof(mono_), &w, 100);
    }
#endif
    if (!pdm) {
      int64_t now = esp_timer_get_time();
      while (dac_.time_of(written_) < (double) now + DMA_BUFS * CHUNK * 1e6 / RATE) render_chunk_();
    }
    if (++publish_count_ % 20 == 0) publish_rx_();
  }
}

// ---------------------------------------------------------------------------
// statistics
// ---------------------------------------------------------------------------
void AudioEngine::log(bool info) {
  char line[400];
  if (tx_) {
    portENTER_CRITICAL(&lock_);
    TxStats s = txs_;
    txs_.enc_frames = 0;
    txs_.enc_sum_us = 0;
    txs_.enc_max_us = 0;
    portEXIT_CRITICAL(&lock_);
    size_t hf, hm;
    track_heap(&hf, &hm);
    snprintf(line, sizeof line,
             "audio tx: sent %" PRIu32 ", failed %" PRIu32 ", restarts %" PRIu32 ", encode errors %" PRIu32
             " | packet %u B | encode %.0f us/frame avg, %" PRId64 " max | heap free %u, min %u",
             s.sent, s.send_fail, s.restarts, s.encode_err, (unsigned) s.last_size,
             s.enc_frames ? (double) s.enc_sum_us / s.enc_frames : 0.0, s.enc_max_us,
             (unsigned) hf, (unsigned) hm);
  } else {
    portENTER_CRITICAL(&lock_);
    RxStats s = rxs_;
    rxs_.dec_frames = 0;
    rxs_.dec_sum_us = 0;
    rxs_.dec_max_us = 0;
    size_t hf = heap_free_, hm = heap_min_;
    portEXIT_CRITICAL(&lock_);
    const JbStats &j = s.jb;
    uint32_t blocks = j.on_time + j.missing;
    const char *state = !s.have_stream ? "waiting for stream" : s.playing ? "playing" : "waiting for clock";
    char click[24] = "-";
    if (s.click_seen) snprintf(click, sizeof click, "%+d smp", s.click_offset);
    snprintf(line, sizeof line,
             "audio rx: %s | packets %" PRIu32 " (queue drop %" PRIu32 ", bad %" PRIu32 ", before sync %" PRIu32 ") | blocks %" PRIu32
             " played, %" PRIu32 " concealed (%.2f%%), recovered %" PRIu32 ", late %" PRIu32 ", lost %" PRIu32
             ", primary>D %" PRIu32 " | margin min %.1f ms | decode %.0f us/frame avg, %" PRId64
             " max | phase %+.2f smp, ratio %+.1f ppm, resync %" PRIu32 " | dac %+.2f ppm, underrun %" PRIu32
             " | click %s | heap free %u, min %u",
             state, s.packets, s.queue_drops, s.invalid, s.no_clock, j.on_time, j.missing, blocks ? 100.0 * j.missing / blocks : 0.0,
             j.recovered, j.late, j.lost, j.primary_over_d, j.margin_min_us == INT64_MAX ? 0.0 : j.margin_min_us / 1000.0,
             s.dec_frames ? (double) s.dec_sum_us / s.dec_frames : 0.0, s.dec_max_us, s.err_samples,
             (s.ratio - 1.0) * 1e6, s.resyncs, s.dac_ppm, s.underruns, click, (unsigned) hf, (unsigned) hm);
  }
  if (info)
    ESP_LOGI(TAG, "%s", line);
  else
    ESP_LOGD(TAG, "%s", line);
}

}  // namespace ltc_audio
