// Audio reference track core: packet format, sample timeline, jitter buffer,
// loss concealment, rate-correcting resampler and the playout glue.
//
// Header-only, no ESP-IDF, no codec: everything works on int16 PCM frames
// (interleaved). The codec (SBC on the device) is plugged in around it:
//   sender:   PCM -> encoder -> Packetizer::make() -> ESP-NOW
//   receiver: packet_parse() -> ingest_packet(decoder) -> JitterBuffer
//             -> Concealer -> Resampler -> DAC   (all wired up in Playout)
// Design and defaults: docs/dev/audio-reference.md. Host tests: test/test_audio.cpp.
//
// Time model: the sender numbers samples on a common timeline, sample 0 is net
// time `origin` (the same net time as ltc_core::SyncClock). Sample i plays on
// every receiver at net time origin + i / rate + D, so the reference track is
// identical on all cameras and a known constant D behind the LTC.
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "ltc_core.h"

namespace audio_core {

// ---------------------------------------------------------------------------
// Configuration (all of this is a parameter; the defaults are the proposal in
// docs/dev/audio-reference.md "Recommended defaults")
// ---------------------------------------------------------------------------
enum class Codec : uint8_t { PCM16 = 0, SBC = 1, OPUS = 2, ADPCM = 3 };

static const int MAX_RED = 3;                    // redundant copies a packet can carry
static const size_t ESPNOW_V2_MAX = 1470;        // ESP-NOW v2 payload limit (ESP-IDF 5.4)
static const size_t SBC_FRAME_BYTES = 92;        // SBC 48k dual channel bitpool 20, 8 subbands, 16 blocks
static const size_t SBC_PACKET_BYTES = 7 * SBC_FRAME_BYTES;  // 644

struct Config {
  uint32_t rate_hz = 48000;
  uint8_t channels = 2;
  uint8_t frames_per_packet = 7;      // codec frames per packet
  uint16_t samples_per_frame = 128;   // samples per channel in one codec frame
  uint8_t redundancy = 1;             // previous packets carried in each packet (0..MAX_RED)
  int64_t delay_us = 60000;           // D: playout delay behind the common timeline (decided 2026-12-07)
  Codec codec = Codec::SBC;

  uint16_t samples_per_packet() const { return (uint16_t) (frames_per_packet * samples_per_frame); }
  double packet_period_us() const { return 1e6 * samples_per_packet() / rate_hz; }
};

// ---------------------------------------------------------------------------
// 1. Packet format (little endian, versioned like the ltc_core beacon)
// ---------------------------------------------------------------------------
// [PacketHeader 36 B][u16 red_len[red_count]][main payload][red 1][red 2]...
// Redundant copy k is the packet seq-k: its first sample is first_sample -
// k * samples. The payloads are opaque codec bytes (each copy is decodable on
// its own). Assumes a little-endian host (ESP32 and x86 both are).
// Version 2 (#2) adds the sync group hash: receivers drop other groups' audio;
// version 1 packets are rejected (old and new firmware do not mix).
static const uint32_t AUDIO_MAGIC = 0x3141544C;  // "LTA1" little endian
static const uint8_t AUDIO_VERSION = 2;
static const uint16_t FLAG_START = 1;  // first packet after a (re)start of the stream

#pragma pack(push, 1)
struct PacketHeader {
  uint32_t magic;
  uint8_t version;
  uint8_t codec;         // Codec
  uint16_t flags;
  uint32_t session;      // random per base boot / stream start
  uint32_t seq;
  uint64_t first_sample; // sample index of the first sample of this packet's main payload
  uint16_t samples;      // samples per channel in one packet (main and each copy)
  uint8_t nframes;       // codec frames in one packet
  uint8_t channels;
  uint8_t red_count;     // redundant copies that follow the main payload
  uint8_t reserved;
  uint16_t main_len;     // bytes of the main payload
  uint32_t group;        // hash of sync_group (v2)
};
#pragma pack(pop)
static_assert(sizeof(PacketHeader) == 36, "PacketHeader must be 36 bytes");

constexpr size_t packet_size(size_t red_count, size_t main_len, size_t red_len_each) {
  return sizeof(PacketHeader) + 2 * red_count + main_len + red_count * red_len_each;
}
// The default configuration must fit one ESP-NOW v2 frame (1326 B <= 1470 B)
static_assert(packet_size(1, SBC_PACKET_BYTES, SBC_PACKET_BYTES) <= ESPNOW_V2_MAX,
              "default SBC packet (7 frames + 1 redundant copy) must fit ESP-NOW v2");
// ...and this is why the redundancy is limited: 2 copies do not fit.
static_assert(packet_size(2, SBC_PACKET_BYTES, SBC_PACKET_BYTES) > ESPNOW_V2_MAX,
              "documented: 2 redundant copies of a 7-frame SBC packet do not fit");

inline bool fits_espnow(size_t red_count, size_t main_len, size_t red_len_each) {
  return packet_size(red_count, main_len, red_len_each) <= ESPNOW_V2_MAX;
}

struct PacketIn {
  Codec codec = Codec::SBC;
  uint16_t flags = 0;
  uint32_t session = 0;
  uint32_t group = 0;
  uint32_t seq = 0;
  uint64_t first_sample = 0;
  uint16_t samples = 896;
  uint8_t nframes = 7;
  uint8_t channels = 2;
  const uint8_t *main = nullptr;
  uint16_t main_len = 0;
  uint8_t red_count = 0;
  const uint8_t *red[MAX_RED] = {nullptr};  // red[k-1] = payload of packet seq-k
  uint16_t red_len[MAX_RED] = {0};
};

// Returns the packet size, or 0 if it does not fit `cap` / the arguments are invalid.
inline size_t packet_build(const PacketIn &in, uint8_t *out, size_t cap) {
  if (in.red_count > MAX_RED || in.samples == 0 || in.channels == 0 || in.nframes == 0) return 0;
  if (!in.main && in.main_len) return 0;
  if (in.first_sample < (uint64_t) in.red_count * in.samples) return 0;  // no such earlier packet
  size_t total = packet_size(in.red_count, in.main_len, 0);
  for (int k = 0; k < in.red_count; k++) {
    if (!in.red[k] && in.red_len[k]) return 0;
    total += in.red_len[k];
  }
  if (total > cap) return 0;
  PacketHeader h;
  memset(&h, 0, sizeof h);
  h.magic = AUDIO_MAGIC;
  h.version = AUDIO_VERSION;
  h.codec = (uint8_t) in.codec;
  h.flags = in.flags;
  h.session = in.session;
  h.seq = in.seq;
  h.first_sample = in.first_sample;
  h.samples = in.samples;
  h.nframes = in.nframes;
  h.channels = in.channels;
  h.red_count = in.red_count;
  h.main_len = in.main_len;
  h.group = in.group;
  memcpy(out, &h, sizeof h);
  size_t p = sizeof h;
  for (int k = 0; k < in.red_count; k++) {
    memcpy(out + p, &in.red_len[k], 2);
    p += 2;
  }
  if (in.main_len) memcpy(out + p, in.main, in.main_len);
  p += in.main_len;
  for (int k = 0; k < in.red_count; k++) {
    if (in.red_len[k]) memcpy(out + p, in.red[k], in.red_len[k]);
    p += in.red_len[k];
  }
  return p;
}

// Parsed view; the pointers point into the received buffer.
struct PacketView {
  PacketHeader hdr;
  const uint8_t *main = nullptr;
  uint16_t main_len = 0;
  const uint8_t *red[MAX_RED] = {nullptr};
  uint16_t red_len[MAX_RED] = {0};
  int64_t first_sample_of(int k) const {  // k = 0 main, k >= 1 copy of packet seq-k
    return (int64_t) hdr.first_sample - (int64_t) k * hdr.samples;
  }
};

// Strict: every length is checked against the buffer and the sizes must add up
// exactly. Returns false for anything that is not a well-formed audio packet.
inline bool packet_parse(const uint8_t *data, size_t len, PacketView &v) {
  if (!data || len < sizeof(PacketHeader)) return false;
  memcpy(&v.hdr, data, sizeof(PacketHeader));
  const PacketHeader &h = v.hdr;
  if (h.magic != AUDIO_MAGIC || h.version != AUDIO_VERSION) return false;
  if (h.red_count > MAX_RED || h.samples == 0 || h.channels == 0 || h.nframes == 0) return false;
  if (h.first_sample > (uint64_t) INT64_MAX / 2) return false;
  if (h.first_sample < (uint64_t) h.red_count * h.samples) return false;
  size_t p = sizeof(PacketHeader);
  if (len - p < (size_t) 2 * h.red_count) return false;
  size_t need = p + 2 * (size_t) h.red_count + h.main_len;
  for (int k = 0; k < h.red_count; k++) {
    memcpy(&v.red_len[k], data + p + 2 * k, 2);
    need += v.red_len[k];
  }
  if (need != len) return false;
  p += 2 * (size_t) h.red_count;
  v.main_len = h.main_len;
  v.main = data + p;
  p += h.main_len;
  for (int k = 0; k < h.red_count; k++) {
    v.red[k] = data + p;
    p += v.red_len[k];
  }
  for (int k = h.red_count; k < MAX_RED; k++) {
    v.red[k] = nullptr;
    v.red_len[k] = 0;
  }
  return true;
}

// Sender side: keeps the last MAX_RED payloads and builds each packet with its
// redundant copies. MAXPAY = largest encoded payload of one packet.
template<size_t MAXPAY = 1024>
class Packetizer {
 public:
  void start(const Config &cfg, uint32_t session, uint64_t first_sample = 0, uint32_t group = 0) {
    cfg_ = cfg;
    session_ = session;
    group_ = group;
    seq_ = 0;
    next_sample_ = first_sample;
    hist_n_ = 0;
  }
  // Wraps one encoded packet payload. Returns the packet size, 0 on error
  // (payload too large, does not fit `cap`).
  size_t make(const uint8_t *payload, size_t len, uint8_t *out, size_t cap) {
    if (len > MAXPAY || len > 0xFFFF) return 0;
    PacketIn in;
    in.codec = cfg_.codec;
    in.flags = seq_ == 0 ? FLAG_START : 0;
    in.session = session_;
    in.group = group_;
    in.seq = seq_;
    in.first_sample = next_sample_;
    in.samples = cfg_.samples_per_packet();
    in.nframes = cfg_.frames_per_packet;
    in.channels = cfg_.channels;
    in.main = payload;
    in.main_len = (uint16_t) len;
    int nred = cfg_.redundancy < MAX_RED ? cfg_.redundancy : MAX_RED;
    if (nred > hist_n_) nred = hist_n_;
    if (next_sample_ < (uint64_t) nred * in.samples) nred = 0;
    in.red_count = (uint8_t) nred;
    for (int k = 0; k < nred; k++) {
      const Hist &hh = hist_[(seq_ - 1 - k) % MAX_RED];  // packet seq-1-k
      in.red[k] = hh.data;
      in.red_len[k] = hh.len;
    }
    size_t n = packet_build(in, out, cap);
    if (!n) return 0;
    Hist &slot = hist_[seq_ % MAX_RED];
    memcpy(slot.data, payload, len);
    slot.len = (uint16_t) len;
    if (hist_n_ < MAX_RED) hist_n_++;
    seq_++;
    next_sample_ += in.samples;
    return n;
  }
  uint32_t seq() const { return seq_; }

 private:
  struct Hist {
    uint8_t data[MAXPAY];
    uint16_t len = 0;
  };
  Config cfg_;
  uint32_t session_ = 0, seq_ = 0, group_ = 0;
  uint64_t next_sample_ = 0;
  Hist hist_[MAX_RED];
  int hist_n_ = 0;
};

// ---------------------------------------------------------------------------
// 2. Sample timeline: sample index <-> net time (µs)
// ---------------------------------------------------------------------------
inline int64_t floor_div(int64_t a, int64_t b) {
  int64_t q = a / b;
  return (a % b != 0 && ((a < 0) != (b < 0))) ? q - 1 : q;
}

struct Timeline {
  int64_t origin_net_us = 0;  // net time of sample index 0
  uint32_t rate_hz = 48000;

  // Net time of sample `idx` (rounded to the nearest µs). Exact integer math,
  // no drift over any stream length.
  int64_t index_to_net(int64_t idx) const {
    int64_t q = floor_div(idx, rate_hz);
    int64_t r = idx - q * rate_hz;
    return origin_net_us + q * 1000000 + (r * 1000000 + rate_hz / 2) / rate_hz;
  }
  // Sample index being captured at net time `net_us` (floor).
  int64_t net_to_index(int64_t net_us) const {
    int64_t d = net_us - origin_net_us;
    int64_t q = floor_div(d, 1000000);
    int64_t r = d - q * 1000000;
    return q * rate_hz + (r * rate_hz) / 1000000;
  }
  // Fractional version (net time as ltc_core::SyncClock::to_net() returns it).
  double net_to_index_f(double net_us) const { return (net_us - (double) origin_net_us) * rate_hz * 1e-6; }
  double index_to_net_f(double idx) const { return (double) origin_net_us + idx * 1e6 / rate_hz; }
};

// Where a packet plays: net time at which its first sample leaves the DAC.
inline int64_t play_net_us(const Timeline &tl, int64_t first_sample, int64_t delay_us) {
  return tl.index_to_net(first_sample) + delay_us;
}

// ---------------------------------------------------------------------------
// 3. Jitter buffer
// ---------------------------------------------------------------------------
// Blocks are packets' worth of decoded PCM, keyed by block number =
// first_sample / BLOCK (the sender always starts packets on multiples of
// BLOCK). Copies from the primary and the redundant part of a packet go through
// the same put(); the first one wins. The reader asks for block after block
// (fetch); a block that is not there is reported missing and stays "pending":
// if it shows up later it is counted late (arrived after its play time), if it
// never shows up it is counted lost when it ages out of the window.
//
// Window: PAST blocks behind the read position are kept (duplicate / late
// detection, must be >= MAX_RED), the rest ahead.
struct JbStats {
  uint32_t received = 0;    // copies handed to put() and classified (primary + redundant)
  uint32_t stored = 0;      // distinct blocks stored
  uint32_t duplicates = 0;  // copies of a block already stored / played / pending-late
  uint32_t recovered = 0;   // blocks stored from a redundant copy (primary did not make it in time)
  uint32_t late = 0;        // blocks that arrived after they were fetched (= after their play time)
  uint32_t lost = 0;        // blocks that never arrived
  uint32_t stale = 0;       // copies older than the window (not classified)
  uint32_t overrun = 0;     // copies too far ahead of the read position (dropped)
  uint32_t invalid = 0;     // misaligned / wrong size / not started
  uint32_t primary_over_d = 0;  // primary copies that arrived after their play time (even if the redundant copy saved the block)
  uint32_t on_time = 0;     // fetches that returned audio
  uint32_t missing = 0;     // fetches that found nothing (concealed)
  int64_t margin_min_us = INT64_MAX;  // min (play time - arrival) over stored blocks
  int64_t late_max_us = 0;            // max (arrival - play time) over late blocks
};

template<int NSLOTS = 8, int BLOCK = 896, int CH = 2>
class JitterBuffer {
 public:
  static const int PAST = 3;  // blocks kept behind the read position
  static_assert(NSLOTS > PAST + 1, "NSLOTS too small");
  static_assert(PAST >= MAX_RED, "PAST must cover the redundancy depth");
  static const int AHEAD = NSLOTS - PAST;

  enum class Put : uint8_t { STORED, DUPLICATE, LATE, STALE, OVERRUN, INVALID };

  // Timeline + D only feed the margin statistics.
  void set_timeline(const Timeline &tl, int64_t delay_us) {
    tl_ = tl;
    delay_us_ = delay_us;
  }
  // (Re)start reading at `block`. Blocks already stored (also those that arrived
  // before the first seek, the buffer keeps the newest ones) are kept when they
  // fall into the new window.
  void seek(int64_t block) {
    for (int i = 0; i < NSLOTS; i++) {
      Slot &s = slot_[i];
      if (s.block < block || s.block >= block + AHEAD || s.state != READY) s.state = EMPTY, s.block = -1;
    }
    next_ = block;
    started_ = true;
  }
  bool started() const { return started_; }
  int64_t next_block() const { return next_; }
  void reset_stats() { stats_ = JbStats(); }
  const JbStats &stats() const { return stats_; }

  // Would a copy of this block be stored (i.e. is decoding it worth it)?
  bool wants(int64_t first_sample) const {
    if (first_sample < 0 || first_sample % BLOCK) return false;
    int64_t b = first_sample / BLOCK;
    if (started_ && (b < next_ || b >= next_ + AHEAD)) return false;
    const Slot &s = slot_[b % NSLOTS];
    return !(s.block == b && s.state != EMPTY);
  }

  // pcm = nsamples * CH interleaved int16 (may be nullptr when !wants()).
  Put put(int64_t first_sample, const int16_t *pcm, int nsamples, bool redundant, int64_t now_net_us) {
    if (first_sample < 0 || first_sample % BLOCK || (pcm && nsamples != BLOCK) || (!started_ && !pcm)) {
      stats_.invalid++;
      return Put::INVALID;
    }
    int64_t b = first_sample / BLOCK;
    if (started_ && !redundant && now_net_us > play_net_us(tl_, first_sample, delay_us_)) stats_.primary_over_d++;
    if (!started_) {  // before the first seek: just keep the newest blocks
      Slot &s = slot_[b % NSLOTS];
      if (s.state != EMPTY && s.block >= b) {
        if (s.block == b) stats_.duplicates++;
        return s.block == b ? Put::DUPLICATE : Put::STALE;
      }
      memcpy(s.pcm, pcm, sizeof(int16_t) * BLOCK * CH);
      s.block = b;
      s.state = READY;
      s.redundant = redundant;
      stats_.received++;
      stats_.stored++;
      if (redundant) stats_.recovered++;
      return Put::STORED;
    }
    if (b < next_ - PAST) {
      stats_.stale++;
      return Put::STALE;
    }
    if (b >= next_ + AHEAD) {
      stats_.overrun++;
      return Put::OVERRUN;
    }
    Slot &s = slot_[b % NSLOTS];
    stats_.received++;
    if (s.block == b && s.state != EMPTY) {
      if (s.state == MISSED) {  // concealed already: this is the late arrival
        s.state = LATE_SEEN;
        stats_.late++;
        int64_t over = now_net_us - play_net_us(tl_, first_sample, delay_us_);
        if (over > stats_.late_max_us) stats_.late_max_us = over;
        return Put::LATE;
      }
      stats_.duplicates++;
      return Put::DUPLICATE;
    }
    if (b < next_) {  // in the past window but never tracked (before the start)
      stats_.stale++;
      stats_.received--;
      return Put::STALE;
    }
    if (!pcm) {
      stats_.received--;
      stats_.invalid++;
      return Put::INVALID;
    }
    memcpy(s.pcm, pcm, sizeof(int16_t) * BLOCK * CH);
    s.block = b;
    s.state = READY;
    s.redundant = redundant;
    stats_.stored++;
    if (redundant) stats_.recovered++;
    int64_t margin = play_net_us(tl_, first_sample, delay_us_) - now_net_us;
    if (margin < stats_.margin_min_us) stats_.margin_min_us = margin;
    return Put::STORED;
  }

  // Next block in order. Returns true and fills out (BLOCK*CH samples) when it
  // is there; false when it is missing (the caller conceals).
  bool fetch(int16_t *out) {
    int64_t b = next_;
    Slot &s = slot_[b % NSLOTS];
    bool ok = false;
    if (s.block == b && s.state == READY) {
      memcpy(out, s.pcm, sizeof(int16_t) * BLOCK * CH);
      s.state = PLAYED;
      stats_.on_time++;
      ok = true;
    } else {
      s.block = b;
      s.state = MISSED;
      stats_.missing++;
    }
    next_++;
    // the block that just left the window: still pending -> it is lost
    int64_t old = next_ - PAST - 1;
    if (old >= 0) {
      Slot &o = slot_[old % NSLOTS];
      if (o.block == old && o.state == MISSED) {
        o.state = LOST;
        stats_.lost++;
      }
    }
    return ok;
  }

  // End of a measurement: count blocks still pending as lost.
  void finalize() {
    for (int i = 0; i < NSLOTS; i++) {
      if (slot_[i].state == MISSED) {
        slot_[i].state = LOST;
        stats_.lost++;
      }
    }
  }

 private:
  enum : uint8_t { EMPTY = 0, READY, PLAYED, MISSED, LATE_SEEN, LOST };
  struct Slot {
    int64_t block = -1;
    uint8_t state = EMPTY;
    bool redundant = false;
    int16_t pcm[BLOCK * CH];
  };
  Slot slot_[NSLOTS];
  JbStats stats_;
  Timeline tl_;
  int64_t delay_us_ = 0;
  int64_t next_ = 0;
  bool started_ = false;
};

// Packet -> jitter buffer. dec(const uint8_t *payload, size_t len, int16_t *pcm,
// int max_samples) decodes one payload and returns the samples per channel (0 =
// error). Copies are decoded oldest first (stateful decoders), and a redundant
// copy is only decoded when the buffer still wants that block. Returns the
// number of blocks stored.
template<class JB, class Decode>
int ingest_packet(const PacketView &pv, JB &jb, Decode &&dec, int64_t now_net_us, int16_t *scratch, int max_samples) {
  int stored = 0;
  for (int k = pv.hdr.red_count; k >= 0; k--) {
    const uint8_t *p = k == 0 ? pv.main : pv.red[k - 1];
    size_t len = k == 0 ? pv.main_len : pv.red_len[k - 1];
    int64_t first = pv.first_sample_of(k);
    if (first < 0) continue;
    if (!jb.wants(first)) {  // only classify: duplicate / late / stale
      jb.put(first, nullptr, 0, k > 0, now_net_us);
      continue;
    }
    int n = dec(p, len, scratch, max_samples);
    if (n <= 0) continue;
    if (jb.put(first, scratch, n, k > 0, now_net_us) == JB::Put::STORED) stored++;
  }
  return stored;
}

// ---------------------------------------------------------------------------
// 4. Loss concealment (never silence)
// ---------------------------------------------------------------------------
// The concealer sits between jitter buffer and resampler and works one block
// at a time: process(block or nullptr) -> one output block. It holds back the
// last `xfade` samples of every block (latency = xfade samples, see
// latency()), so a join between real and concealed audio can always be
// crossfaded and nothing is ever cut with a hard edge.
//
// A missing block is replaced by a repeat of the last real block:
//   REPEAT_XFADE: the first miss keeps full level; consecutive misses decay the
//                 level by `decay` per block down to `floor_gain` (never 0).
//   FADE_OUT_IN : short fade down to `floor_gain` right at the start of the
//                 gap, held there, then crossfaded up into the next real block.
// Both: joins are `xfade`-sample linear crossfades (real->repeat, repeat->
// repeat, repeat->real). The stream is never muted: the floor is
// `floor_gain` (default 0.03, about -30 dB), not zero.
enum class ConcealMode : uint8_t { REPEAT_XFADE = 0, FADE_OUT_IN = 1 };

struct ConcealConfig {
  ConcealMode mode = ConcealMode::REPEAT_XFADE;
  int xfade = 144;           // crossfade / fade length in samples (3 ms at 48 kHz); 96..240 = 2..5 ms
  float decay = 0.7f;        // REPEAT_XFADE: level factor per consecutive missing block
  float floor_gain = 0.03f;  // level never goes below this while concealing
};

template<int BLOCK = 896, int CH = 2>
class Concealer {
 public:
  static const int MAXX = 480;  // 10 ms at 48 kHz
  void configure(const ConcealConfig &c) {
    cfg_ = c;
    if (cfg_.xfade < 1) cfg_.xfade = 1;
    if (cfg_.xfade > MAXX) cfg_.xfade = MAXX;
    if (cfg_.xfade > BLOCK / 2) cfg_.xfade = BLOCK / 2;
    floor_q_ = q15(cfg_.floor_gain);
    reset();
  }
  void reset() {
    started_ = false;
    have_src_ = false;
    run_ = 0;
    g_end_ = 32768;
    level_ = 1.0f;
    memset(hold_, 0, sizeof hold_);
    concealed_samples = 0;
    concealed_blocks = 0;
  }
  int latency() const { return cfg_.xfade; }  // samples the output lags the input
  int run() const { return run_; }            // consecutive missing blocks right now

  // in == nullptr: block missing. out receives BLOCK*CH samples.
  void process(const int16_t *in, int16_t *out) {
    const int X = cfg_.xfade;
    if (!started_) {  // very first block: nothing to repeat yet, fade in from zero
      started_ = true;
      memset(out, 0, sizeof(int16_t) * X * CH);
      if (in) {
        memcpy(out + X * CH, in, sizeof(int16_t) * (BLOCK - X) * CH);
        memcpy(hold_, in + (BLOCK - X) * CH, sizeof(int16_t) * X * CH);
        memcpy(src_, in, sizeof src_);
        have_src_ = true;
      } else {
        memset(out + X * CH, 0, sizeof(int16_t) * (BLOCK - X) * CH);
        memset(hold_, 0, sizeof hold_);
        concealed_samples += BLOCK;
        concealed_blocks++;
      }
      return;
    }
    if (in) {
      if (run_ > 0) {
        // the repeat keeps playing for `xfade` more samples and is crossfaded into
        // the real block's first samples (same time slots, no timing shift)
        memcpy(out, hold_, sizeof(int16_t) * X * CH);
        for (int i = 0; i < X; i++) {
          int32_t w = (int32_t) ((i + 1) * 32768LL / (X + 1));
          int16_t e[CH];
          gen(g_end_, g_end_, 0, 1, e);
          for (int c = 0; c < CH; c++) out[(X + i) * CH + c] = mix(e[c], in[i * CH + c], w);
        }
        memcpy(out + 2 * X * CH, in + X * CH, sizeof(int16_t) * (BLOCK - 2 * X) * CH);
      } else {
        memcpy(out, hold_, sizeof(int16_t) * X * CH);
        memcpy(out + X * CH, in, sizeof(int16_t) * (BLOCK - X) * CH);
      }
      memcpy(hold_, in + (BLOCK - X) * CH, sizeof(int16_t) * X * CH);
      memcpy(src_, in, sizeof src_);
      have_src_ = true;
      run_ = 0;
      g_end_ = 32768;
      level_ = 1.0f;
      return;
    }
    // missing
    concealed_samples += BLOCK;
    concealed_blocks++;
    if (!have_src_) {  // nothing real yet: keep playing the (zero) hold
      memset(out, 0, sizeof(int16_t) * BLOCK * CH);
      return;
    }
    run_++;
    int32_t g0 = g_end_, g1;
    if (cfg_.mode == ConcealMode::REPEAT_XFADE) {
      level_ *= cfg_.decay;
      if (level_ < cfg_.floor_gain) level_ = cfg_.floor_gain;
      g1 = q15(level_);
    } else {
      g1 = floor_q_;
    }
    const int ramp = cfg_.mode == ConcealMode::REPEAT_XFADE ? BLOCK : X;
    if (run_ == 1) {
      // first miss: the held tail of the real block (not played yet) is crossfaded
      // into the start of the repeat, so there is no step where the real audio ends
      cur_ = BLOCK - X;
      for (int i = 0; i < X; i++) gen(g0, g0, 0, 1, out + i * CH);
    } else {
      memcpy(out, hold_, sizeof(int16_t) * X * CH);
    }
    for (int t = 0; t < BLOCK; t++) {
      int16_t v[CH];
      gen(g0, g1, t, ramp, v);
      int16_t *dst = t < BLOCK - X ? out + (X + t) * CH : hold_ + (t - (BLOCK - X)) * CH;
      for (int c = 0; c < CH; c++) dst[c] = v[c];
    }
    g_end_ = g1;
  }

  uint32_t concealed_samples = 0;  // samples (per channel) replaced by concealment
  uint32_t concealed_blocks = 0;

 private:
  static int32_t q15(float g) {
    int32_t v = (int32_t) lroundf(g * 32768.0f);
    return v < 0 ? 0 : (v > 32768 ? 32768 : v);
  }
  // a * (1 - w) + b * w, w in Q15
  static int16_t mix(int16_t a, int16_t b, int32_t w) {
    return (int16_t) (((int32_t) a * (32768 - w) + (int32_t) b * w) >> 15);
  }
  // One sample of the repeat: src_ played in a loop of period BLOCK - xfade, where
  // every wrap is an overlap-add of `xfade` samples (end of the loop fades out
  // while its start fades in), so the loop never has a hard edge. Gain ramps
  // linearly from g0 to g1 over `ramp` samples (t = position within the ramp).
  void gen(int32_t g0, int32_t g1, int t, int ramp, int16_t *v) {
    const int X = cfg_.xfade;
    int32_t g = t >= ramp ? g1 : g0 + (int32_t) (((int64_t) (g1 - g0) * t) / ramp);
    int32_t w = 0;
    int j = -1;
    if (cur_ >= BLOCK - X) {
      j = cur_ - (BLOCK - X);
      w = (int32_t) ((j + 1) * 32768LL / (X + 1));
    }
    for (int c = 0; c < CH; c++) {
      int16_t s = j < 0 ? src_[cur_ * CH + c] : mix(src_[cur_ * CH + c], src_[j * CH + c], w);
      v[c] = (int16_t) (((int32_t) s * g) >> 15);
    }
    cur_++;
    if (cur_ >= BLOCK) cur_ = X;
  }
  ConcealConfig cfg_;
  int cur_ = 0;
  int32_t floor_q_ = 983;
  bool started_ = false, have_src_ = false;
  int run_ = 0;
  int32_t g_end_ = 32768;
  float level_ = 1.0f;
  int16_t hold_[MAXX * CH];
  int16_t src_[BLOCK * CH];
};

// ---------------------------------------------------------------------------
// 5. Rate correction: streaming linear-interpolation resampler
// ---------------------------------------------------------------------------
// FIFO of frames with absolute stream indices; the read position advances by
// `ratio` input frames per output frame (ratio = 1 + a few tens of ppm). Q32
// fractional position, so it keeps its precision for hours.
template<int CAP = 4096, int CH = 2>
class Resampler {
 public:
  static_assert((CAP & (CAP - 1)) == 0, "CAP must be a power of two");
  void reset(int64_t head_index) {
    head_ = head_index;
    count_ = 0;
    ipos_ = head_index;
    frac_ = 0;
    step_ = 1ULL << 32;
    overflows = 0;
  }
  // ratio = input frames consumed per output frame. Limited to +-1 %.
  void set_ratio(double r) {
    if (r < 0.99) r = 0.99;
    if (r > 1.01) r = 1.01;
    step_ = (uint64_t) (r * 4294967296.0 + 0.5);
  }
  double ratio() const { return (double) step_ / 4294967296.0; }
  // Frames are appended at stream index end_index().
  bool push(const int16_t *frames, int n) {
    if (count_ + n > CAP) {
      overflows++;
      return false;
    }
    for (int i = 0; i < n; i++) {
      int64_t at = (head_ + count_ + i) & (CAP - 1);
      for (int c = 0; c < CH; c++) buf_[at * CH + c] = frames ? frames[i * CH + c] : 0;
    }
    count_ += n;
    return true;
  }
  int64_t end_index() const { return head_ + count_; }
  int level() const { return count_; }
  // Read position in stream frames (integer + fraction).
  double position() const { return (double) ipos_ + (double) frac_ / 4294967296.0; }
  // Produce up to n frames; stops early when the FIFO is empty (returns fewer).
  int pull(int16_t *out, int n) {
    int done = 0;
    while (done < n) {
      int64_t i0 = ipos_ - head_;
      if (i0 + 1 >= count_) break;
      int a = (int) ((head_ + i0) & (CAP - 1)), b = (int) ((head_ + i0 + 1) & (CAP - 1));
      int32_t f = (int32_t) (frac_ >> 17);  // 15 bits
      for (int c = 0; c < CH; c++) {
        int32_t x = buf_[a * CH + c], y = buf_[b * CH + c];
        out[done * CH + c] = (int16_t) (x + (((y - x) * f) >> 15));
      }
      done++;
      uint64_t acc = (uint64_t) frac_ + (step_ & 0xFFFFFFFFULL);
      frac_ = (uint32_t) acc;
      ipos_ += (int64_t) (step_ >> 32) + (int64_t) (acc >> 32);
      int64_t drop = ipos_ - head_;  // frames fully behind the read position
      if (drop > 0) {
        if (drop > count_) drop = count_;
        head_ += drop;
        count_ -= (int) drop;
      }
    }
    return done;
  }
  uint32_t overflows = 0;  // push() refused: FIFO too small

 private:
  int16_t buf_[CAP * CH];
  int64_t head_ = 0, ipos_ = 0;
  int count_ = 0;
  uint32_t frac_ = 0;
  uint64_t step_ = 1ULL << 32;
};

// ---------------------------------------------------------------------------
// 6. Playout: jitter buffer + concealer + resampler + phase control
// ---------------------------------------------------------------------------
// The output driver calls render(out, n, t_net_us) for every DAC chunk, with
// t_net_us = net time at which the first sample of the chunk leaves the DAC
// (ltc_core::SyncClock::to_net() of the local time + the output pipeline delay).
// The controller compares the stream index that is playing (resampler position
// minus the concealer latency) with the index that should be playing,
// net_to_index(t - D), and steers the resampler ratio with the PI controller of
// the LTC engine (ltc_core::PhaseController, used as a slew-limited PI).
struct PlayoutConfig {
  double loop_bw = 1.0;           // proportional gain a [1/s]: ratio change per second of phase error
  double max_ppm = 200;           // resampler ratio limit
  double resync_us = 10000;       // phase error beyond this: restart (seek) instead of slewing
  double start_lead_us = 20000;   // first block must still be this far away when starting
};

struct PlayoutStats {
  uint32_t resyncs = 0;
  double err_samples = 0;     // last phase error: playing - should-be-playing (samples)
  double ratio = 1.0;
};

template<int NSLOTS = 8, int BLOCK = 896, int CH = 2, int FIFO = 4096>
class Playout {
 public:
  JitterBuffer<NSLOTS, BLOCK, CH> jb;
  Concealer<BLOCK, CH> conceal;
  Resampler<FIFO, CH> rs;
  PlayoutStats stats;
  PlayoutConfig pc;

  void configure(const Config &cfg, const Timeline &tl, const ConcealConfig &cc) {
    cfg_ = cfg;
    tl_ = tl;
    tl_.rate_hz = cfg.rate_hz;
    conceal.configure(cc);
    jb.set_timeline(tl_, cfg.delay_us);
    started_ = false;
  }
  bool started() const { return started_; }
  // Optional: SyncClock::rate() (net µs per local µs). The output clock is the
  // local clock, so one output frame consumes exactly that many stream frames;
  // the PI loop then only has to trim the remainder.
  void set_feedforward(double r) { ff_ = r; }

  // Begin (or restart) playing so that the stream index that should be playing
  // at t_net_us is the one being output. The first block starts at least
  // pc.start_lead_us later; until then the output is silent (start of stream only).
  void start(double t_net_us) {
    const int X = conceal.latency();
    double T = tl_.net_to_index_f(t_net_us - (double) cfg_.delay_us);
    int64_t p0 = (int64_t) std::ceil(T + X);
    int64_t lead = (int64_t) (pc.start_lead_us * 1e-6 * cfg_.rate_hz);
    int64_t b0 = floor_div(p0 + lead + BLOCK - 1, BLOCK);
    rs.reset(p0);
    int64_t zeros = b0 * BLOCK - p0;
    int16_t z[CH] = {0};
    for (int64_t i = 0; i < zeros; i++) rs.push(z, 1);
    jb.seek(b0);
    conceal.reset();
    ctrl_.reset();
    ctrl_.max_frac = pc.max_ppm * 1e-6;
    started_ = true;
    stats.ratio = 1.0;
  }

  // Fill n frames. Returns n. Before start() the output is zeros.
  int render(int16_t *out, int n, double t_net_us) {
    if (!started_) {
      memset(out, 0, sizeof(int16_t) * n * CH);
      return n;
    }
    const double fs = cfg_.rate_hz;
    double tgt = tl_.net_to_index_f(t_net_us - (double) cfg_.delay_us);
    double act = rs.position() - conceal.latency();
    double err = act - tgt;
    stats.err_samples = err;
    if (std::fabs(err) * 1e6 / fs > pc.resync_us) {
      stats.resyncs++;
      start(t_net_us);
      tgt = tl_.net_to_index_f(t_net_us - (double) cfg_.delay_us);
      err = rs.position() - conceal.latency() - tgt;
    }
    // PI: err in µs, adjustment in µs of stream time per chunk -> ratio
    double period_us = n * 1e6 / fs, ps = period_us * 1e-6;
    ctrl_.kp = pc.loop_bw * ps;
    ctrl_.ki = (pc.loop_bw * pc.loop_bw / 4.0) * ps * ps;  // critically damped
    double adj = ctrl_.update(err * 1e6 / fs, period_us);
    double ratio = ff_ * (1.0 + adj / period_us);
    rs.set_ratio(ratio);
    stats.ratio = rs.ratio();
    int done = 0;
    int16_t blk[BLOCK * CH], cb[BLOCK * CH];
    while (done < n) {
      done += rs.pull(out + done * CH, n - done);
      if (done < n) {
        bool ok = jb.fetch(blk);
        conceal.process(ok ? blk : nullptr, cb);
        rs.push(cb, BLOCK);
      }
    }
    return n;
  }

 private:
  Config cfg_;
  Timeline tl_;
  ltc_core::PhaseController ctrl_;
  double ff_ = 1.0;
  bool started_ = false;
};

// ---------------------------------------------------------------------------
// 7. Step 2 helpers: test signal, output (DAC) clock, click marker
// ---------------------------------------------------------------------------
// The base's test signal (no line-in yet) is a pure function of the sample
// index on the common timeline, so every packet is reproducible and the click
// marks known net times: L = sine (1 kHz, -12 dBFS), R = sine (440 Hz,
// -12 dBFS), and on both channels a short full-scale pulse at every index that
// is a multiple of `click_every` (48000 = once per second of net time).
struct TestSignalConfig {
  uint32_t rate_hz = 48000;
  uint32_t l_hz = 1000;
  uint32_t r_hz = 440;
  double level = 0.25118864;  // -12 dBFS
  int64_t click_every = 48000;
  int click_len = 4;          // samples at full scale (83 µs at 48 kHz)
};

class TestSignal {
 public:
  static const int MAXT = 2400;  // longest table: one exact period of each tone
  // false: a tone does not repeat within MAXT samples (frequency not supported)
  bool init(const TestSignalConfig &c) {
    cfg_ = c;
    if (c.rate_hz == 0 || c.click_every <= 0 || c.click_len < 0) return false;
    for (int ch = 0; ch < 2; ch++) {
      uint32_t f = ch == 0 ? c.l_hz : c.r_hz;
      uint32_t g = gcd_(c.rate_hz, f);
      uint32_t period = f == 0 ? 1 : c.rate_hz / g;
      if (period > (uint32_t) MAXT) return false;
      len_[ch] = (int) period;
      for (uint32_t i = 0; i < period; i++) {
        double ph = 2.0 * 3.14159265358979323846 * (double) ((uint64_t) i * f % c.rate_hz) / c.rate_hz;
        tab_[ch][i] = (int16_t) std::lround(std::sin(ph) * c.level * 32767.0);
      }
    }
    return true;
  }
  bool is_click(int64_t idx) const {
    int64_t m = idx % cfg_.click_every;
    if (m < 0) m += cfg_.click_every;
    return m < cfg_.click_len;
  }
  int16_t sample(int64_t idx, int ch) const {
    if (is_click(idx)) return 32767;
    int64_t m = idx % len_[ch];
    if (m < 0) m += len_[ch];
    return tab_[ch][m];
  }
  // n interleaved stereo frames starting at stream index `first`
  void fill(int64_t first, int n, int16_t *out) const {
    for (int i = 0; i < n; i++) {
      out[2 * i] = sample(first + i, 0);
      out[2 * i + 1] = sample(first + i, 1);
    }
  }
  // First click index >= idx
  int64_t next_click(int64_t idx) const { return floor_div(idx + cfg_.click_every - 1, cfg_.click_every) * cfg_.click_every; }
  const TestSignalConfig &config() const { return cfg_; }

 private:
  static uint32_t gcd_(uint32_t a, uint32_t b) {
    while (b) {
      uint32_t t = a % b;
      a = b;
      b = t;
    }
    return a;
  }
  TestSignalConfig cfg_;
  int len_[2] = {1, 1};
  int16_t tab_[2][MAXT] = {{0}};
};

// A chunk of n output frames starts at stream position pos0 (fractional) and
// advances `ratio` stream frames per output frame. Returns the output frame
// offset (fractional, 0 <= off < n) at which the first stream index that is a
// multiple of `every` plays, or -1 if none falls in this chunk. Used for the
// click marker pin.
inline double click_in_chunk(double pos0, double ratio, int n, int64_t every) {
  if (every <= 0 || ratio <= 0 || n <= 0) return -1;
  double k = std::ceil(pos0 / (double) every);
  double idx = k * (double) every;
  if (idx >= pos0 + n * ratio) return -1;
  return (idx - pos0) / ratio;
}

// Output sample clock measured against the local clock (esp_timer): the DMA
// reports "frames output so far" with a local timestamp at every finished
// buffer. The rate comes from the longest span seen (both clocks come from the
// same crystal, so it is a constant ratio, but the I2S divider is fractional),
// the time anchor is low-pass filtered against interrupt-latency jitter.
// time_of(frame) = local µs at which output frame `frame` leaves the DAC.
class DacClock {
 public:
  void reset(double nominal_hz, int64_t t0_us, int64_t frames0 = 0) {
    nominal_ = fs_ = nominal_hz;
    a_t_ = (double) t0_us;
    a_f_ = frames0;
    n_ = 0;
  }
  void on_done(int64_t t_us, int64_t frames) {
    if (n_ == 0) {
      ref_t_ = t_us;
      ref_f_ = frames;
    }
    n_++;
    double span = (double) (t_us - ref_t_);
    if (span >= min_span_us && frames > ref_f_) {
      double fs = (double) (frames - ref_f_) * 1e6 / span;
      double lim = nominal_ * max_ppm * 1e-6;
      if (fs > nominal_ - lim && fs < nominal_ + lim) fs_ = fs;
    }
    if (n_ <= 2) {  // the first callbacks: take the timestamps as they are
      a_t_ = (double) t_us;
      a_f_ = frames;
      return;
    }
    double pred = time_of(frames);
    a_t_ = pred + gain * ((double) t_us - pred);
    a_f_ = frames;
  }
  double time_of(int64_t frame) const { return a_t_ + (double) (frame - a_f_) * 1e6 / fs_; }
  double rate_hz() const { return fs_; }
  double ppm() const { return (fs_ / nominal_ - 1.0) * 1e6; }
  uint32_t updates() const { return n_; }

  double min_span_us = 2e6;  // rate estimate only over at least this span
  double max_ppm = 2000;     // estimates further off than this are ignored
  double gain = 0.02;        // anchor filter (time constant ~50 buffers)

 private:
  double nominal_ = 48000, fs_ = 48000;
  double a_t_ = 0;
  int64_t a_f_ = 0;
  int64_t ref_t_ = 0, ref_f_ = 0;
  uint32_t n_ = 0;
};

}  // namespace audio_core
