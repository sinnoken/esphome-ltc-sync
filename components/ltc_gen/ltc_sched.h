#pragma once
// Decisions of the radio / power scheduler, without ESP-IDF (#49): when a
// sync window opens / ends / what a closed window leads to, when a hybrid
// receiver goes online or to low power, what a base does next (follow the AP,
// own radio, probe). Inputs are plain values (times in ms since boot or
// esp_timer ms, wrap-safe); the result is an action. The device layer
// (ltc_device_*.cpp) gathers the inputs, calls these functions and performs
// the actions (radio, host Wi-Fi, events to the task), so the decisions can be
// tested on a PC.
#include <cstdint>

#include "ltc_core.h"
#include "ltc_params.h"

namespace ltc_sched {

static const uint32_t AUDIO_RESYNC_MS = 10000;   // receiver with audio: radio stays on, a window every 10 s
static const uint32_t OFFLINE_GRACE_MS = 120000;  // online without a connection: low power after this
static const uint32_t HOLD_ONLINE_MS = 60000;     // online while held (USB, charging, OTA), and at least this long
static const uint32_t BASE_NO_WIFI_MS = 30000;    // hosted base: run the radio itself after this long without Wi-Fi
static const uint32_t BASE_PROBE_MS = 60000;      // base on its own clock / radio: look for the AP this often
static const uint32_t PROBE_LISTEN_MS = 500;      // audio base: listen this long on its channel (~5 beacons)
static const uint8_t BASE_TRIES = 3;              // base: failed first windows before giving up on the AP
static const uint32_t BOOT_WIFI_OFF_MS = 100;     // hybrid booting to low power: host Wi-Fi off after this
static const uint32_t BOOT_WIFI_OFF_MARGIN_MS = 500;  // ... and the first window not before this much later

// ---------------------------------------------------------------------------
// Radio owner (#58): one state per device. A sync window (or an audio
// receiver's stream) runs on top of it with the window radio on, and so does
// a base's listen probe; neither changes the owner.
// ---------------------------------------------------------------------------
enum class RadioState : uint8_t {
  STANDALONE,       // receiver without host Wi-Fi: the device starts its radio per window
  ONLINE,           // hybrid receiver: host Wi-Fi associated; windows capture on its channel
  LOW_POWER,        // hybrid receiver: host Wi-Fi off; the device radio per window (audio: stays on)
  BASE_HOSTED,      // base: host Wi-Fi owns the radio; ESP-NOW on its channel
  BASE_OWN_RADIO,   // hosted base without Wi-Fi: the device runs STA + ESP-NOW on the broadcast channel
  BASE_STANDALONE,  // base without host Wi-Fi: the device radio since boot
};

// state at boot (`online`: a hybrid receiver starts online)
inline RadioState boot_radio_state(bool base, bool own_wifi, bool online) {
  if (base) return own_wifi ? RadioState::BASE_STANDALONE : RadioState::BASE_HOSTED;
  if (own_wifi) return RadioState::STANDALONE;
  return online ? RadioState::ONLINE : RadioState::LOW_POWER;
}

// the transitions after boot: online <-> low power, hosted <-> own radio
inline bool radio_transition_ok(RadioState from, RadioState to) {
  switch (to) {
    case RadioState::ONLINE: return from == RadioState::LOW_POWER;
    case RadioState::LOW_POWER: return from == RadioState::ONLINE;
    case RadioState::BASE_OWN_RADIO: return from == RadioState::BASE_HOSTED;
    case RadioState::BASE_HOSTED: return from == RadioState::BASE_OWN_RADIO;
    default: return false;
  }
}

inline const char *radio_state_name(RadioState s) {
  switch (s) {
    case RadioState::STANDALONE: return "stand-alone";
    case RadioState::ONLINE: return "online";
    case RadioState::LOW_POWER: return "low power";
    case RadioState::BASE_HOSTED: return "base hosted";
    case RadioState::BASE_OWN_RADIO: return "base own radio";
    case RadioState::BASE_STANDALONE: return "base stand-alone";
  }
  return "?";
}

// ---------------------------------------------------------------------------
// Sync windows
// ---------------------------------------------------------------------------
enum class WinState : uint8_t { IDLE, OPEN, CLOSING };

// Times since boot wrap after 49.7 days: compared modulo 2^32 (#59), so a
// planned time must be less than 24.8 days ahead (resync is at most 24 h).
inline bool time_reached(uint32_t t, uint32_t at) { return (int32_t) (t - at) >= 0; }
using ltc_core::NodeSchedule;

// IDLE: open a window now? Not while a base's listen probe owns the capture.
inline bool window_due(uint32_t t, bool sync_now, uint32_t next_win_ms, bool probe_listen) {
  if (probe_listen) return false;
  return sync_now || (next_win_ms != NodeSchedule::NEVER && time_reached(t, next_win_ms));
}

// window length: regular after the first sync, else the long initial window
inline uint32_t window_length(bool ever_synced, uint32_t window_ms, uint32_t initial_window_ms) {
  return ever_synced ? window_ms : initial_window_ms;
}

// OPEN: end the window (planned end reached, or enough samples)?
inline bool window_should_end(uint32_t t, uint32_t start_ms, uint32_t end_ms, int samples, int64_t span_us,
                              bool needs_rate_span) {
  bool early = ltc_core::window_can_end_early(samples, span_us, t - start_ms, needs_rate_span);
  return time_reached(t, end_ms) || early;
}

// CLOSING: what the task's result leads to
enum class WinClose : uint8_t {
  PENDING,       // no result yet
  OK,            // success: plan the next window
  AP_NOT_FOUND,  // receiver, source ap, AP channel unknown: radio off, rescan later
  BASE_RETRY,    // base, never synced: another initial window
  BASE_GIVE_UP,  // base, BASE_TRIES failed: stop measuring / back to the own clock
  REARM,         // receiver, never synced: keep listening (new initial window)
  FAILED,        // synced before: radio off, retry later
};

struct WinCloseIn {
  int result;  // 0 pending, 1 ok, -1 failed
  bool base;   // role base
  bool source_ap;
  bool ap_channel_known;
  bool ever_synced;
};

// base_fail counts the base's failed first windows (incremented here).
inline WinClose window_close(const WinCloseIn &in, uint8_t *base_fail) {
  if (in.result == 0) return WinClose::PENDING;
  if (in.result > 0) return WinClose::OK;
  if (!in.base && in.source_ap && !in.ap_channel_known) return WinClose::AP_NOT_FOUND;
  if (!in.ever_synced && in.base) return ++*base_fail >= BASE_TRIES ? WinClose::BASE_GIVE_UP : WinClose::BASE_RETRY;
  if (!in.ever_synced) return WinClose::REARM;
  return WinClose::FAILED;
}

// REARM of an auto receiver with an AP name in low power: every 3rd re-arm
// turns the radio off so the next window scans for the AP again.
inline bool rearm_rescan(bool source_auto, bool ssid_known, bool online, uint8_t *rearm) {
  return source_auto && ssid_known && !online && ++*rearm % 3 == 0;
}

// An auto receiver without an AP name (no Wi-Fi, none configured) hears only
// a base, and cannot learn its channel (a base follows its AP's channel): a
// window that heard nothing moves it to the next channel, from the configured
// one (#17). Online, the host's connection decides the channel.
inline bool hop_for_base(bool receiver, bool source_auto, bool ssid_known, bool online) {
  return receiver && source_auto && !ssid_known && !online;
}
inline uint8_t next_channel(uint8_t ch) { return ch >= 1 && ch < 13 ? ch + 1 : 1; }

// OK: next window after `planned` (from NodeSchedule::after_success); audio
// keeps the clock fresh from the beacons (its radio is on anyway).
inline uint32_t next_window_ok(uint32_t t, uint32_t planned, bool audio_rx) {
  if (audio_rx && (planned == NodeSchedule::NEVER || planned - t > AUDIO_RESYNC_MS))
    return NodeSchedule::at(t + AUDIO_RESYNC_MS);
  return planned;
}

// AP_NOT_FOUND: retry soon before the first sync, else in a minute
inline uint32_t retry_ap_not_found_ms(bool ever_synced) { return ever_synced ? 60000 : 5000; }

// FAILED: retry in a minute (audio: sooner)
inline uint32_t retry_failed_ms(bool audio_rx) { return audio_rx ? AUDIO_RESYNC_MS : 60000; }

// ---------------------------------------------------------------------------
// Hybrid receiver: online (host Wi-Fi: HA, OTA) <-> low power
// ---------------------------------------------------------------------------
// The online period, ms on the esp_timer clock.
struct OnlineTimer {
  uint32_t until_ms = 0;           // planned end of the online period
  uint32_t since_ms = 0;           // start of the online period
  uint32_t last_connected_ms = 0;  // last time the host's Wi-Fi was connected
  bool client_seen = false;        // a client (HA API) connected during this period

  void start(uint32_t now, uint32_t until) {
    until_ms = until;
    since_ms = now;
    client_seen = false;
  }
  // held online (USB, charging, OTA, always_online): at least HOLD_ONLINE_MS more
  void hold(uint32_t now) {
    if ((int32_t) (until_ms - (now + HOLD_ONLINE_MS)) < 0) until_ms = now + HOLD_ONLINE_MS;
  }
};

enum class OnlineStep : uint8_t {
  STAY,
  NO_CLIENT,   // nobody (Home Assistant) used the online time: low power now
  NO_NETWORK,  // no connection for OFFLINE_GRACE_MS before the online time ended: low power now
  TIME_UP,     // online time over: low power
};

// Online, not held. Low power only between windows and once the node can sync
// on its own (can_sleep).
inline OnlineStep online_step(OnlineTimer &o, uint32_t now, bool connected, bool client, uint32_t online_idle_ms,
                              bool win_idle, bool can_sleep) {
  if (connected) o.last_connected_ms = now;
  if (client) o.client_seen = true;
  if (online_idle_ms > 0 && !o.client_seen && now - o.since_ms >= online_idle_ms &&
      (int32_t) (now - o.until_ms) < 0 && win_idle && can_sleep)
    return OnlineStep::NO_CLIENT;
  uint32_t since = (int32_t) (o.last_connected_ms - o.since_ms) > 0 ? o.last_connected_ms : o.since_ms;
  bool no_network = now - since >= OFFLINE_GRACE_MS;
  bool time_up = (int32_t) (now - o.until_ms) >= 0;
  if ((time_up || no_network) && win_idle && can_sleep) return time_up ? OnlineStep::TIME_UP : OnlineStep::NO_NETWORK;
  return OnlineStep::STAY;
}

// Low power: go online (held, or asked: Go Online / power mode), between windows
inline bool should_go_online(bool hold, bool want_online, bool win_idle) { return (hold || want_online) && win_idle; }

// How long to stay online: asked = the regular online time (at least a
// minute); only held = a minute, which the hold keeps extending.
inline uint32_t online_stay_ms(bool want_online, uint32_t online_timeout_ms) {
  return want_online ? (online_timeout_ms > HOLD_ONLINE_MS ? online_timeout_ms : HOLD_ONLINE_MS) : HOLD_ONLINE_MS;
}

// Power mode changed at run time
enum class ModeChange : uint8_t { NONE, WANT_ONLINE, LEAVE_AFTER_GRACE };
inline ModeChange power_mode_change(ltc_params::PowerMode m, bool online) {
  if (m == ltc_params::PowerMode::ALWAYS_ONLINE) return online ? ModeChange::NONE : ModeChange::WANT_ONLINE;
  if (m == ltc_params::PowerMode::HYBRID) return online ? ModeChange::LEAVE_AFTER_GRACE : ModeChange::WANT_ONLINE;
  return online ? ModeChange::LEAVE_AFTER_GRACE : ModeChange::NONE;
}

// Hybrid booted to low power: the host's Wi-Fi (started at boot) goes off
// BOOT_WIFI_OFF_MS after boot; the first window not before a margin later.
inline bool boot_wifi_off_due(uint32_t since_boot_ms) { return since_boot_ms >= BOOT_WIFI_OFF_MS; }
inline uint32_t first_window_after_wifi_off(uint32_t t, uint32_t planned) {
  uint32_t first = NodeSchedule::at(t + BOOT_WIFI_OFF_MARGIN_MS);
  if (planned == NodeSchedule::NEVER) return planned;
  return (int32_t) (planned - first) < 0 ? first : planned;
}

// Entering low power at t: the next window (NodeSchedule::on_low_power);
// audio turns its own radio back on for the stream a second later.
inline uint32_t low_power_next_window(uint32_t t, uint32_t planned, bool audio_rx) {
  return audio_rx ? NodeSchedule::at(t + 1000) : planned;
}

// ---------------------------------------------------------------------------
// Base: hosted (host Wi-Fi) / own radio / stand-alone, probes for the AP
// ---------------------------------------------------------------------------
enum class BaseStep : uint8_t {
  NONE,
  CONNECTED,     // hosted and connected: AP info, ESP-NOW up, maybe follow (base_connected_follow)
  OWN_RADIO,     // hosted without Wi-Fi for BASE_NO_WIFI_MS: switch to the own radio
  LISTEN_END,    // listen probe over: heard the AP?
  RECONNECT,     // own radio, the windows hear the AP: back to the host's Wi-Fi
  LISTEN_START,  // probe by listening on the current channel (audio)
  SCAN,          // probe by a (blocking) channel scan
};

struct BaseIn {
  uint32_t now;
  bool hosted;     // host Wi-Fi owns the radio (not stand-alone, not own radio)
  bool connected;  // host Wi-Fi connected (only meaningful when hosted)
  bool own_wifi;   // stand-alone build
  bool ssid_known;
  bool channel_set;  // `channel:` configured
  bool win_idle;
  bool probe_listen;
  bool probing;      // measuring the AP in the background
  bool on_ap;        // following the AP timeline
  bool ap_channel_known;
  bool audio_tx;
  uint32_t lost_ms;        // last time hosted and connected (or boot)
  uint32_t probe_until_ms;
  uint32_t last_probe_ms;  // 0 = never
};

// RECONNECT, LISTEN_START and SCAN are probes: the caller notes the time
// (last_probe_ms = now) before performing them.
inline BaseStep base_step(const BaseIn &in) {
  if (in.hosted && in.connected) return BaseStep::CONNECTED;
  if (in.hosted) {
    // no network: run the radio on the broadcast channel. With an AP name it
    // is looked for now and then; without one only with `channel:` (#57)
    bool own_radio_ok = in.ssid_known || in.channel_set;
    if (own_radio_ok && in.now - in.lost_ms >= BASE_NO_WIFI_MS && in.win_idle) return BaseStep::OWN_RADIO;
    return BaseStep::NONE;
  }
  if (in.probe_listen) return (int32_t) (in.now - in.probe_until_ms) < 0 ? BaseStep::NONE : BaseStep::LISTEN_END;
  if (!in.ssid_known || !in.win_idle || in.probing) return BaseStep::NONE;
  if (in.own_wifi && in.on_ap && in.ap_channel_known) return BaseStep::NONE;  // following it: the windows keep track
  if (in.last_probe_ms != 0 && in.now - in.last_probe_ms < BASE_PROBE_MS) return BaseStep::NONE;
  if (!in.own_wifi && in.on_ap && in.ap_channel_known) return BaseStep::RECONNECT;
  if (in.audio_tx) return BaseStep::LISTEN_START;
  return BaseStep::SCAN;
}

// CONNECTED: start following (measure the AP) unless following or measuring,
// and not within BASE_PROBE_MS of a failed attempt
inline bool base_connected_follow(uint32_t now, bool on_ap, bool probing, uint32_t last_probe_ms) {
  return !on_ap && !probing && (last_probe_ms == 0 || now - last_probe_ms >= BASE_PROBE_MS);
}

// A probe heard / found the AP
enum class BaseFound : uint8_t { NOTHING, RECONNECT, FOLLOW };
inline BaseFound base_found(bool own_wifi, bool on_ap) {
  if (!own_wifi) return BaseFound::RECONNECT;  // back to the network (Home Assistant, OTA); follows once connected
  return on_ap ? BaseFound::NOTHING : BaseFound::FOLLOW;
}

}  // namespace ltc_sched
