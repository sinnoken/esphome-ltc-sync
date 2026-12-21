#pragma once
// LTC device on ESP-IDF, without ESPHome: RMT output, radio (beacon capture,
// ESP-NOW), the real-time task, the sync schedule, hybrid power management,
// settings sync and the temperature model in flash.
//
// Used by the ESPHome component (ltc_gen.{h,cpp}: YAML, entities, wifi
// component) and by the native ESP-IDF firmware (firmware/idf). What only a
// host can provide goes through Host; storage through ltc_params::Store.
#include <atomic>
#include <cmath>
#include <string>

#include <driver/rmt_tx.h>
#include <esp_idf_version.h>
#include <esp_now.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <soc/soc_caps.h>

#if SOC_TEMP_SENSOR_SUPPORTED
#include <driver/temperature_sensor.h>
#endif
#include <esp_adc/adc_cali.h>
#include <esp_adc/adc_oneshot.h>

#include "ltc_audio.h"
#include "ltc_core.h"
#include "ltc_params.h"
#include "ltc_sched.h"

namespace ltc_device {

using Role = ltc_params::Role;
using Source = ltc_params::Source;

using Hardware = ltc_params::Board;  // GPIO numbers, -1 = not connected

// What the surrounding firmware provides. The defaults describe a device that
// drives the radio itself (native firmware, or ESPHome without wifi:).
class Host {
 public:
  virtual ~Host() = default;
  // true: a Wi-Fi stack (ESPHome's wifi component) owns the radio. Enables
  // the hybrid mode of a receiver and the hosted base.
  virtual bool owns_wifi() const { return false; }
  virtual void wifi_enable() {}
  virtual void wifi_disable() {}
  virtual bool wifi_connected() const { return false; }
  // Base: the system clock holds the time of day (SNTP / home assistant);
  // the timecode is then anchored to it.
  virtual bool time_valid() const { return false; }
  // a client (Home Assistant API) is connected: keeps a hybrid node online
  virtual bool client_connected() const { return false; }
  // last chance before deep sleep (low battery): save state, close connections
  virtual void before_deep_sleep() {}
};

// Everything the real-time task receives goes through one queue so it can
// block on a single object.
struct Event {
  enum Type : uint8_t { FRAME_DONE, BEACON, TSF_SAMPLE, WINDOW_BEGIN, WINDOW_END, TEMPERATURE, TIMEBASE, JAM, SET_LEVEL, BASE_FOLLOW, BASE_OWN, BASE_PROBE };
  Type type;
  int64_t local_us;
  int64_t aux;  // TSF_SAMPLE: the AP's TSF
  double value;
  ltc_core::Beacon beacon;
};

// Values for entities / a display, taken once per second.
struct Snapshot {
  ltc_core::Stats stats;
  bool synced;
  bool locked;     // stats.locked && synced
  float temperature;  // NAN if unknown
  float battery_v;    // NAN if no battery_pin / not read yet
  uint32_t battery_readings;  // counts up with every new battery value
  bool low_battery;           // below low_battery_warning
  std::string state;  // Sync State text
  std::string reference_ap;  // "SSID (aa:bb:cc:dd:ee:ff)", "" if unknown
};

class LtcDevice : private ltc_audio::Link {
 public:
  // Validates cfg (ltc_params::validate) and starts output, radio and task.
  // false: invalid configuration or a driver failed (see the log).
  bool start(const ltc_params::Config &cfg, const Hardware &hw, ltc_params::Store &store, Host *host);
  // Call often (every few ms; the ESPHome loop, or a 10 ms task).
  void loop();

  // --- runtime API ---
  bool set_fps(const std::string &fps);  // "24", "25", "29.97df", "30"
  std::string get_fps() const { return ltc_params::fps_name(rate_); }
  void jam();  // base: re-take the time of day (or restart at start_timecode); synced node: restart everywhere
  void sync_now() { sync_now_ = true; }
  void enter_low_power();
  void go_online();
  void set_charging(bool c) { charging_ = c; }
  void set_ota_active(bool a) { ota_active_ = a; }
  // hybrid: online_; otherwise online while the host's Wi-Fi runs the radio
  // (hosted base); a stand-alone device is never online
  bool is_online() const { return hybrid_ ? online_() : (!own_wifi_ && !base_own_radio_()); }
  float get_resync_minutes() const { return resync_ms_ / 60000.0f; }
  void set_resync_minutes(float m);
  float get_online_minutes() const { return online_timeout_ms_ / 60000.0f; }
  void set_online_minutes(float m);
  // Group settings (#2): online_after_change (hybrid: low power this long after
  // a change) and start_timecode ("HH:MM:SS:FF" at the group's fps: the
  // timecode a Jam restarts at, and a base's timecode at boot; applies at the
  // next Jam). false: not a valid timecode at the current fps.
  float get_after_change_minutes() const { return after_change_ms_ / 60000.0f; }
  void set_after_change_minutes(float m);
  std::string get_start_timecode() const;
  bool set_start_timecode(const std::string &tc);
  uint32_t settings_rev() const { return settings_.rev; }
  void reset_settings();
  bool set_power_mode(const std::string &mode);  // "hybrid", "low_power", "always_online"
  std::string get_power_mode() const { return ltc_params::power_mode_name(power_mode_); }
  // older API: always online on / off (off = hybrid)
  void set_always_online(bool v) { set_power_mode(v ? "always_online" : "hybrid"); }
  bool get_always_online() const { return always_online_(); }
  // Role "receiver" / "base" and time source "ap" / "auto" (old values
  // "espnow" = auto, "wifi" = ap + always_online): saved per node, applied at
  // the next boot (the caller restarts).
  bool set_role(const std::string &role);
  std::string get_role() const { return ltc_params::role_name(cfg_.role); }
  bool set_source(const std::string &source);
  std::string get_source() const { return ltc_params::source_name(cfg_.source); }
  // Audio reference track "off" / "on" (base: send, receiver: play), saved
  // per node, applied at the next boot (the caller restarts).
  bool set_audio(const std::string &audio);
  std::string get_audio() const { return ltc_params::audio_name(cfg_.audio); }
  bool set_output_level(const std::string &level);
  std::string get_output_level() const { return ltc_params::level_name(level_); }
  // Group settings (synced like fps): timecode = time of day on / off (off
  // keeps the last origin), and the group's UTC offset "+08:00" (15-min steps).
  void set_time_of_day(bool on);
  bool get_time_of_day() const { return tod_.on; }
  bool set_utc_offset(const std::string &offset);
  std::string get_utc_offset() const { return ltc_params::utc_offset_name(tod_.offset_min); }
  std::string timecode() const;
  bool is_locked() const;
  Snapshot snapshot();

  // --- for a config dump ---
  const ltc_params::Config &config() const { return cfg_; }
  const std::string &ap_ssid() const { return ap_ssid_; }
  uint8_t channel() const { return channel_; }
  uint32_t resync_ms() const { return resync_ms_; }
  uint32_t online_timeout_ms() const { return online_timeout_ms_; }
  uint32_t after_change_ms() const { return after_change_ms_; }
  bool hybrid() const { return hybrid_; }
  bool own_wifi() const { return own_wifi_; }

 protected:
  static uint32_t now_ms_() { return (uint32_t) (esp_timer_get_time() / 1000); }
  void apply_config_();

  // radio
  void radio_init_();
  // --- radio executor (ltc_device_radio.cpp, #58): the one place that changes
  // the radio. radio_enter_() changes the owner (RadioState); the window radio
  // (receiver: radio_on_/off_, base: capture) runs on top of it. ---
  using RadioState = ltc_sched::RadioState;
  RadioState radio_state_{RadioState::STANDALONE};
  void radio_enter_(RadioState next);
  void radio_boot_wifi_off_();  // hybrid booted to low power: the host's Wi-Fi from boot goes off
  void base_radio_boot_();      // base at boot: (stand-alone: start the radio), channel, ESP-NOW
  void set_channel_(uint8_t ch);
  bool host_ap_info_(uint8_t *channel, std::string *ssid);  // hosted: the connected AP
  bool online_() const { return radio_state_ == RadioState::ONLINE; }
  bool base_own_radio_() const { return radio_state_ == RadioState::BASE_OWN_RADIO; }
  void radio_on_();   // receiver window radio
  void radio_off_();
  static void recv_cb_(const esp_now_recv_info_t *info, const uint8_t *data, int len);
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 0)
  static void send_cb_(const esp_now_send_info_t *info, esp_now_send_status_t status);
#else
  static void send_cb_(const uint8_t *mac, esp_now_send_status_t status);
#endif
  static void promisc_cb_(void *buf, wifi_promiscuous_pkt_type_t type);
  bool ap_find_channel_();  // passive scan for ap_ssid_, blocks ~2 s (finding 21): only radio_on_() and the base SCAN probe
  static void beacon_timer_cb_(void *arg);
  void send_beacon_();

  // real-time task
  static void task_entry_(void *arg);
  void task_();
  void start_stream_();
  void queue_frame_();
  static bool rmt_done_cb_(rmt_channel_handle_t ch, const rmt_tx_done_event_data_t *ed, void *ctx);
  void post_(const Event &e);
  bool build_channel_(uint8_t level);

  // loop helpers
  void node_schedule_();
  void hop_for_base_();
  void base_timebase_();
  void read_temperature_();
  std::string state_text_(const ltc_core::Stats &st, bool synced, int64_t anchor);
  void log_stats_(const ltc_core::Stats &st, bool synced, int64_t anchor);
  void note_window_progress_();
  void forget_bssid_();
  void save_model_();
  void battery_init_();
  void read_battery_();
  void update_led_();
  void battery_check_(float v);
  void low_battery_shutdown_();
  void tod_check_();  // timecode = time of day on the AP timeline (synced origin)
  // the one writer of shared_origin_ (#48): precedence and side effects per
  // source in ltc_device_settings.cpp
  enum class OriginSource : uint8_t { START, SETTINGS, TOD_OWN, JAM_OWN, OWN_CLOCK, AP_FOLLOW };
  void set_origin_(OriginSource src, int64_t origin = 0);

  // audio reference track (ltc_audio.h): the device is its Link
  bool net_time(int64_t local_us, double *net_us, double *rate) override;
  uint32_t timeline_id() override;
  uint32_t group_id() override { return group_hash_; }
  bool send(const uint8_t *data, size_t len) override;
  void audio_start_();
  void audio_rate_();  // ESP-NOW broadcast at 11M (base with audio)
  // One ESP-NOW frame in flight at a time while the base sends audio, so the
  // send callback can be matched to the beacon (two-step timestamps).
  enum TxKind : uint8_t { TX_BEACON, TX_AUDIO, TX_OTHER };
  bool tx_acquire_(TxKind kind, int wait_ms);
  void tx_release_();
  bool espnow_send_(TxKind kind, const uint8_t *data, size_t len, int wait_ms);
  ltc_audio::AudioEngine *audio_{nullptr};
  bool audio_rx_{false};  // receiver with audio on: radio stays on, frequent windows
  bool audio_tx_{false};  // base with audio on
  bool tx_busy_{false};   // guarded by lock_
  int64_t tx_busy_since_{0};
  TxKind tx_kind_{TX_OTHER};
  uint32_t last_audio_log_ms_{0};

  // config
  ltc_params::Config cfg_;
  Hardware hw_;
  ltc_params::Store *store_{nullptr};
  Host *host_{nullptr};
  uint8_t level_{0};
  volatile int pending_level_{-1};
  std::string ap_ssid_;
  // copy of ap_ssid_ for promisc_cb_ (Wi-Fi task), written by publish_ssid_ (lock_)
  char ap_ssid_raw_[32] = {0};
  uint8_t ap_ssid_raw_len_{0};
  void publish_ssid_();
  ltc_core::Rate rate_{ltc_core::Rate::FPS_30};
  uint8_t channel_{1};
  std::atomic<uint32_t> resync_ms_{600000};  // also read by the task
  uint32_t last_stats_ms_{0};
  // window progress, written by the real-time task
  int win_samples_{0};
  int64_t win_span_us_{0};
  bool win_needs_span_{true};
  uint32_t win_start_ms_{0};

  // real-time state (owned by the task)
  ltc_core::Engine engine_{10e6};
  ltc_core::BeaconPairer pairer_;
  bool streaming_{false};
  static const int RING = ltc_core::Engine::RING;
  rmt_symbol_word_t buf_[RING][ltc_core::MAX_SEGMENTS / 2];
  uint32_t queued_tx_{0};
  volatile uint8_t pps_flag_[RING] = {0};
  volatile uint32_t isr_done_{0};

  // handles
  rmt_channel_handle_t chan_{nullptr};
  rmt_encoder_handle_t enc_{nullptr};
  QueueHandle_t q_{nullptr};
  TaskHandle_t task_handle_{nullptr};
  esp_timer_handle_t beacon_timer_{nullptr};
  bool radio_ready_{false};
  // window radio on: receiver radio_on_() done (also between windows with
  // audio), base capture on (window or listen probe); loop only
  bool win_radio_{false};
  bool own_wifi_{true};  // false when the host's Wi-Fi stack owns the radio
  std::string last_ref_ap_;  // for the "Reference AP changed" warning (loop only)
  uint8_t ap_bssid_[6] = {0};  // written by loop and promisc_cb_ under lock_
  volatile bool ap_bssid_known_{false};
  bool ap_channel_known_{false};
#if SOC_TEMP_SENSOR_SUPPORTED
  temperature_sensor_handle_t tsens_{nullptr};
#endif
  float last_temp_{NAN};
  // battery ADC and locked LED
  adc_oneshot_unit_handle_t adc_{nullptr};
  adc_channel_t adc_ch_{};
  adc_cali_handle_t cali_{nullptr};
  float battery_v_{NAN};
  uint32_t battery_readings_{0};
  uint32_t last_battery_ms_{0};
  uint32_t last_led_ms_{0};
  int led_state_{-1};
  bool low_battery_{false};
  uint8_t low_count_{0};      // consecutive readings below the cutoff
  uint32_t last_tod_ms_{0};

  // shared between task / callbacks / loop (guarded by lock_)
  portMUX_TYPE lock_ = portMUX_INITIALIZER_UNLOCKED;
  ltc_core::Stats stats_;
  bool synced_{false};
  int64_t last_anchor_local_{0};
  double model_c_[3] = {0, 0, 0};
  double model_range_[2] = {0, 0};
  int model_points_{0};
  double model_spread_{0};
  bool model_learned_{false};
  int window_result_{0};  // 0 pending, 1 ok, -1 failed
  // a window on the AP timeline succeeded (task) and the step of its clock (#11)
  bool tsf_win_pending_{false};
  int64_t tsf_jump_us_{0};
  ltc_core::Rate shared_rate_{ltc_core::Rate::FPS_30};
  int64_t shared_origin_{0};  // written only by set_origin_() (#48)
  // origin from start_timecode (= -settings_.start_us, group setting since #2),
  // kept in µs across fps changes; loop-owned
  int64_t base_origin_{0};
  uint32_t session_{0};
  uint32_t seq_{0};
  uint32_t last_sent_seq_{0};
  uint32_t tx_stamp_seq_{UINT32_MAX};
  int64_t tx_stamp_{0};

  // loop state
  using WinState = ltc_sched::WinState;
  WinState win_state_{WinState::IDLE};
  uint32_t boot_ms_{0};
  uint32_t win_end_ms_{0};
  uint32_t next_win_ms_{0};
  ltc_core::NodeSchedule sched_;
  bool ever_synced_{false};
  bool sync_now_{false};
  bool time_anchored_{false};
  uint32_t last_temp_ms_{0};
  uint32_t last_save_ms_{0};
  bool started_{false};
  bool wifi_off_pending_{false};  // hybrid started in LOW_POWER: the host's Wi-Fi from boot is still on (one-shot)

  // hybrid mode (AP source + the host's Wi-Fi)
  void power_manager_();
  void go_low_power_();
  void go_online_(uint32_t until_ms);
  void power_boot_step_(uint32_t now);  // hybrid booted to low power: host Wi-Fi off once
  bool usb_host_connected_();
  void settings_changed_();
  void start_beacon_capture_();
  // the receiver's radio belongs to the host's Wi-Fi (associated with the AP)
  bool wifi_phase_() const { return hybrid_ && online_(); }
  // the source can be used without going online first (AP: name known)
  bool source_ready_() const { return cfg_.source != Source::AP || !ap_ssid_.empty(); }
  // AUTO: what the last good window followed (task-owned; copy in following_shared_)
  enum class Follow : uint8_t { NONE, AP, BASE };
  Follow following_{Follow::NONE};
  std::atomic<Follow> following_shared_{Follow::NONE};  // written by the task under lock_, read by loop
  bool win_tsf_{false};  // this window has AP samples (task-owned)
  std::atomic<bool> follow_changed_{false};  // set by the task, logged by loop()
  // --- base: follows the AP timeline when there is one, else is the clock ---
  void base_manager_();
  void base_start_tsf_(bool measured = false);
  void base_own_clock_();  // back to the own clock (first AP window never succeeded)
  void base_probe_(bool on);  // base on its own clock: measure the AP in the background
  void base_follow_ap_();     // the AP is there: measure it (in the background if possible), then follow
  void base_espnow_down_();
  bool net_now_(int64_t *net);  // AP-timeline time now, from the task's snapshot
  void base_radio_up_();   // own radio: STA started, channel, ESP-NOW
  void base_espnow_up_();  // ESP-NOW broadcast peer, send / receive callbacks
  void win_radio_on_();    // sync window radio: receivers switch the radio, a base only captures
  void win_radio_off_();
  bool win_radio_active_() const { return win_radio_; }
  bool base_on_ap_{false};        // loop-owned: the base disciplines its clock to the AP
  volatile bool base_on_ap_shared_{false};  // for the beacon timer
  bool espnow_up_{false};       // written under lock_; senders check it under lock_
  int espnow_sending_{0};       // esp_now_send() calls in progress (lock_); deinit waits for 0
  uint32_t base_lost_ms_{0};    // last time the host's Wi-Fi was connected (or boot)
  uint32_t last_probe_ms_{0};
  // base broadcasting audio: probe for the AP by listening on the current
  // channel (a channel scan would leave it for ~2 s and cut the stream)
  volatile bool probe_listen_{false};  // capture only notes the AP, no samples
  uint32_t probe_until_ms_{0};
  int64_t own_origin_{0};       // the base's origin on its own clock, kept for a fallback
  uint8_t base_fail_{0};        // failed first windows after starting to follow
  // base on its own clock: sync windows measure the AP into probe_clock_
  // while the output and broadcast stay on the own clock (#55, #57)
  bool base_probing_{false};    // loop-owned
  uint8_t probe_channel_{1};    // own radio: broadcast channel to return to if measuring fails
  bool probing_{false};         // task-owned: window samples go to probe_clock_
  ltc_core::SyncClock *probe_clock_{nullptr};  // base only, allocated in begin()
  uint8_t rearm_{0};            // AUTO receiver: re-armed first windows (rescan every 3rd)
  // net time = nm_net_ + nm_rate_ * (local - nm_local_), published by the task (lock_)
  int64_t nm_local_{0};
  double nm_net_{0};
  double nm_rate_{1.0};
  bool nm_valid_{false};
  void follow_(Follow f);
  uint8_t scan_skip_{0};  // AUTO following a base: scan for the AP every few windows
  uint8_t hop_ch_{0};     // AUTO without an AP name: channel searched for a base (0 = channel:, #17)
  bool hybrid_{false};
  bool want_online_{false};
  bool keep_bssid_{false};
  bool charging_{false};
  bool ota_active_{false};
  ltc_sched::OnlineTimer online_timer_;  // online period: until, since, last connected, client seen
  uint32_t online_timeout_ms_{1800000};
  uint32_t after_change_ms_{120000};  // group setting (#2)
  ltc_params::PowerMode power_mode_{ltc_params::PowerMode::HYBRID};
  bool always_online_() const { return power_mode_ == ltc_params::PowerMode::ALWAYS_ONLINE; }
  bool low_power_mode_() const { return power_mode_ == ltc_params::PowerMode::LOW_POWER; }
  std::string learned_ssid_;
  bool ssid_configured_{false};  // ap_ssid configured (wins over the learned one)
  wifi_ps_type_t saved_ps_{WIFI_PS_NONE};

  // settings sync (always on, #56)
  // Every device is a member of its sync group. A receiver exchanges settings
  // all the time -- an auto receiver too while it follows a base (it keeps
  // adopting / sending the group's settings; its TIMEBASE is ignored then).
  // A base exchanges settings only while it follows the AP
  // (settings_enabled_); on its own clock it still records local changes in
  // settings_ (rev + 1, saved) but keeps its own origin.
  bool settings_enabled_() const { return cfg_.role == Role::RECEIVER || base_on_ap_; }
  void load_settings_();
  void apply_settings_(const ltc_core::SettingsPacket &s, bool save);
  void local_change_(ltc_core::SettingsPacket s, uint32_t min_rev = 0);
  void receive_settings_(const uint8_t *body);
  void settings_loop_();
  void espnow_online_start_();
  void espnow_online_stop_();
  uint32_t group_hash_{0};
  uint32_t my_id_{0};
  // group time_of_day + UTC offset (SettingsPacket::tod); applied by apply_settings_
  ltc_core::TodSettings tod_{};
  void set_tod_(const ltc_core::TodSettings &t);
  void tod_changed_(const ltc_core::TodSettings &t);
  ltc_core::SettingsPacket settings_{};
  // AP restart (#11): which AP timeline this clock is on (loop-owned); copy of
  // ahead() for the task (the task then leaves the engine's origin to the loop)
  ltc_core::OriginEpoch epoch_;
  std::atomic<bool> origin_ahead_{false};
  void tsf_window_();  // a window on the AP timeline: re-anchor on a TSF step
  ltc_core::SettingsPacket inbox_{};
  bool inbox_flag_{false};
  bool jam_pending_{false};
  int64_t jam_net_{0};  // net time of a Jam (task); settings_loop_ adds base_origin_
  bool espnow_online_{false};
  uint32_t last_settings_tx_ms_{0};

  static LtcDevice *instance_;
};

}  // namespace ltc_device
