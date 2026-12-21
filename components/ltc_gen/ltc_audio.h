#pragma once
// Audio reference track on the device (step 2, docs/dev/audio-reference.md):
// the base sends a test signal (SBC over ESP-NOW), a receiver decodes it and
// plays it through I2S PDM. Only ESP-IDF + esp_audio_codec; the timing logic
// is in audio_core.h (host-tested), the time base comes from LtcDevice
// through Link. Runs in its own task, below the LTC real-time task.
#include <cstddef>
#include <cstdint>

#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <soc/soc_caps.h>

#include "audio_core.h"

namespace ltc_audio {

// What the device provides.
class Link {
 public:
  virtual ~Link() = default;
  // Net time (common timeline, µs) at local esp_timer time `local_us`, and the
  // rate (net µs per local µs). false: no timeline yet.
  virtual bool net_time(int64_t local_us, double *net_us, double *rate) = 0;
  // Changes whenever the net timeline changes (base: new beacon session).
  virtual uint32_t timeline_id() { return 0; }
  // Hash of the sync group: sent in every packet, other groups' packets are dropped (#2).
  virtual uint32_t group_id() { return 0; }
  // ESP-NOW broadcast (one frame in flight at a time). false: not sent.
  virtual bool send(const uint8_t *data, size_t len) = 0;
};

// Stream format (docs/dev/audio-reference.md "Recommended defaults"): SBC 48 kHz dual
// channel, bitpool 20, 8 subbands, 16 blocks (128 samples / frame), 7 frames
// per packet (896 samples = 18.7 ms), 1 redundant copy, D = 60 ms.
constexpr int CH = 2;
constexpr int FRAME_SAMPLES = 128;
constexpr int FRAMES = 7;
constexpr int BLOCK = FRAMES * FRAME_SAMPLES;  // 896
constexpr uint32_t RATE = 48000;
constexpr int BITPOOL = 20;
constexpr int NSLOTS = 8;      // jitter buffer: 3 behind + 5 ahead (D = 60 ms needs ~3.3 ahead)
constexpr int FIFO = 2048;     // resampler FIFO (frames); start-up needs < 1856
constexpr int CHUNK = 240;     // output frames per DMA buffer (5 ms)
constexpr int DMA_BUFS = 6;    // 30 ms of output queued
constexpr int RX_QUEUE = 4;    // received packets waiting for the decoder
constexpr int TASK_PRIO = 10;  // below the LTC task (configMAX_PRIORITIES - 3), Wi-Fi, lwIP; above the main loop
constexpr int64_t OUTPUT_LATENCY_US = 0;  // DMA "sent" -> pin; constant, calibrate in step 3

typedef audio_core::Playout<NSLOTS, BLOCK, CH, FIFO> Player;

struct TxStats {
  uint32_t sent = 0, send_fail = 0, restarts = 0, encode_err = 0;
  uint32_t enc_frames = 0;
  int64_t enc_sum_us = 0, enc_max_us = 0;  // since the last log line
  uint16_t last_size = 0;
  uint32_t session = 0;
};

struct RxStats {
  audio_core::JbStats jb;
  uint32_t packets = 0, queue_drops = 0, invalid = 0, no_clock = 0, sessions = 0, dec_err = 0;
  uint32_t dec_frames = 0;
  int64_t dec_sum_us = 0, dec_max_us = 0;  // since the last log line
  double err_samples = 0, ratio = 1.0;
  uint32_t resyncs = 0, fifo_overflows = 0, underruns = 0, clicks_marked = 0;
  double dac_ppm = 0;
  int click_offset = 0;  // decoded click position - expected index (samples): codec delay
  bool click_seen = false;
  bool playing = false, have_stream = false, output = false;
  uint32_t session = 0;
};

class AudioEngine {
 public:
  // Base: test signal -> SBC -> packets -> link->send(), paced by net time.
  bool start_sender(Link *link);
  // Receiver: packets -> jitter buffer -> concealment -> resampler -> PDM on
  // audio_pin (-1: no output, everything else runs on a simulated DAC).
  // click_pin: 1 ms pulse when the click sample is output (-1 = none).
  bool start_receiver(Link *link, int audio_pin, int click_pin);
  // From the ESP-NOW receive callback (Wi-Fi task): copy and queue.
  void on_packet(const uint8_t *data, int len, int64_t local_us);
  // One status line (INFO or DEBUG); resets the per-interval decode / encode times.
  void log(bool info);
  bool is_sender() const { return tx_; }

 private:
  static void task_entry_(void *arg);
  void tx_task_();
  void rx_task_();
  bool output_start_();
  void output_restart_();
  void render_chunk_();
  void ingest_(const uint8_t *data, int len, int64_t local_us);
  void new_stream_(uint32_t session);
  int decode_(const uint8_t *p, size_t len, int16_t *pcm, int max);
  void schedule_click_(double local_us);
  void publish_rx_();
  static void click_rise_cb_(void *arg);
  static void click_fall_cb_(void *arg);

  Link *link_{nullptr};
  bool tx_{false};
  TaskHandle_t task_{nullptr};
  portMUX_TYPE lock_ = portMUX_INITIALIZER_UNLOCKED;
  TxStats txs_, txs_pub_;
  RxStats rxs_, rxs_pub_;
  size_t heap_free_{0}, heap_min_{0};

  // sender
  audio_core::TestSignal *sig_{nullptr};
  audio_core::Packetizer<1024> *pk_{nullptr};
  void *enc_{nullptr};
  int16_t *pcm_{nullptr};
  uint8_t *payload_{nullptr}, *pkt_{nullptr};

  // receiver
  struct RxItem {
    int64_t local_us;
    uint16_t len;
    uint8_t data[audio_core::ESPNOW_V2_MAX];
  };
  QueueHandle_t q_{nullptr};
  RxItem *item_{nullptr};  // taken from the queue (audio task)
  RxItem *in_{nullptr};    // copied into the queue (Wi-Fi task)
  Player *po_{nullptr};
  void *dec_{nullptr};
  int16_t *scratch_{nullptr};  // BLOCK * CH decoded samples
  int16_t stereo_[CHUNK * CH];
  int16_t mono_[CHUNK];
  uint32_t session_{0};
  bool session_active_{false};
  audio_core::DacClock dac_;
  int64_t written_{0};  // output frames handed to the DMA (or to the simulated DAC)
  int audio_pin_{-1}, click_pin_{-1};
  void *chan_{nullptr};  // i2s_chan_handle_t
  volatile bool underrun_{false};
  // written by the I2S ISR (lock_)
  int64_t isr_t_{0}, isr_frames_{0};
  uint32_t isr_seq_{0}, seen_seq_{0};
  esp_timer_handle_t rise_{nullptr}, fall_{nullptr};
  uint32_t publish_count_{0};

 public:  // for the ISR trampolines
  void isr_sent_(size_t bytes);
  void isr_underrun_() { underrun_ = true; }
};

}  // namespace ltc_audio
