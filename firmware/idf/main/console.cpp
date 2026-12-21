#include "console.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>

#include "esp_console.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "native_check.h"
#include "settings_file.h"

using namespace ltc_params;

static const char *TAG = "ltc_console";

static ltc_device::LtcDevice *g_dev = nullptr;
static const NativeHost *g_host = nullptr;
// network settings (net_settings.h): in use, saved in NVS, edited; the password is never printed
static NetSettings g_net_running, g_net_saved, g_net_pending;
static Settings g_running;  // what the device started with
static Settings g_saved;    // effective settings file (defaults + file)
static Settings g_pending;  // edits of the console, not saved yet
static std::string g_file_status;
static QueueHandle_t g_queue = nullptr;

// ---------------------------------------------------------------------------
// requests to the main loop
// ---------------------------------------------------------------------------
namespace {
struct Job {
  std::function<void()> fn;
  SemaphoreHandle_t done = nullptr;
  ~Job() {
    if (done != nullptr) vSemaphoreDelete(done);
  }
};
}  // namespace

// Runs fn in the main loop task and waits for it. Results go through captured references
// (the console task waits, so they stay valid).
static bool run_in_main(std::function<void()> fn) {
  if (g_queue == nullptr) return false;
  auto job = std::make_shared<Job>();
  job->fn = std::move(fn);
  job->done = xSemaphoreCreateBinary();
  if (job->done == nullptr) return false;
  auto *holder = new std::shared_ptr<Job>(job);
  if (xQueueSend(g_queue, &holder, portMAX_DELAY) != pdTRUE) {
    delete holder;
    return false;
  }
  return xSemaphoreTake(job->done, portMAX_DELAY) == pdTRUE;
}

void console_poll(uint32_t wait_ms) {
  if (g_queue == nullptr) {
    vTaskDelay(pdMS_TO_TICKS(wait_ms));
    return;
  }
  std::shared_ptr<Job> *holder = nullptr;
  TickType_t wait = pdMS_TO_TICKS(wait_ms);
  while (xQueueReceive(g_queue, &holder, wait) == pdTRUE) {
    std::shared_ptr<Job> job = *holder;
    delete holder;
    job->fn();
    xSemaphoreGive(job->done);
    wait = 0;  // drain what is queued, then return
  }
}

// ---------------------------------------------------------------------------
// helpers
// ---------------------------------------------------------------------------
static const char *scope_name(Scope s) {
  switch (s) {
    case Scope::BUILD: return "build";
    case Scope::SYNCED: return "synced";
    case Scope::NODE: return "node";
    default: return "board";
  }
}

// Rest of the line from argv[from], joined by single spaces (quote the value to keep
// double spaces).
static std::string join_args(int argc, char **argv, int from) {
  std::string s;
  for (int i = from; i < argc; i++) {
    if (i > from) s += ' ';
    s += argv[i];
  }
  return s;
}

struct DevView {
  std::string fps, level;
  float resync_min = 0, online_min = 0;
  std::string power_mode;
  bool hybrid = false;
  bool time_of_day = false;
  std::string utc_offset;
  std::string start_timecode;
  uint32_t after_change_ms = 0;
};

static DevView read_device() {
  DevView v;
  run_in_main([&v] {
    v.fps = g_dev->get_fps();
    v.level = g_dev->get_output_level();
    v.resync_min = g_dev->get_resync_minutes();
    v.online_min = g_dev->get_online_minutes();
    v.power_mode = g_dev->get_power_mode();
    v.hybrid = g_dev->hybrid();
    v.time_of_day = g_dev->get_time_of_day();
    v.utc_offset = g_dev->get_utc_offset();
    v.start_timecode = g_dev->get_start_timecode();
    v.after_change_ms = g_dev->after_change_ms();
  });
  return v;
}

// The device's current value of a live parameter as the settings text; "" = not a live one.
static std::string device_value(const std::string &key, const DevView &v) {
  if (key == "fps") return v.fps;
  if (key == "output_level") return v.level;
  if (key == "resync_interval") return format_duration_ms(minutes_to_ms(v.resync_min));
  if (key == "online_timeout") return format_duration_ms(minutes_to_ms(v.online_min));
  if (key == "power_mode") return v.power_mode;
  if (key == "time_of_day") return v.time_of_day ? "true" : "false";
  if (key == "utc_offset") return v.utc_offset;
  if (key == "start_timecode") return v.start_timecode;
  if (key == "online_after_change") return format_duration_ms(v.after_change_ms);
  return "";
}

// Applies a live parameter of `s` to the running device. nullptr = ok, otherwise the reason.
static const char *apply_live(const std::string &key, const Settings &s) {
  bool ok = true;
  run_in_main([&] {
    if (key == "fps") ok = g_dev->set_fps(fps_name(s.cfg.rate));
    else if (key == "output_level") ok = g_dev->set_output_level(level_name(s.cfg.output_level));
    else if (key == "resync_interval") g_dev->set_resync_minutes(s.cfg.resync_ms / 60000.0f);
    else if (key == "online_timeout") g_dev->set_online_minutes(s.cfg.online_timeout_ms / 60000.0f);
    else if (key == "power_mode") ok = g_dev->set_power_mode(power_mode_name(s.cfg.power_mode));
    else if (key == "time_of_day") g_dev->set_time_of_day(s.cfg.time_of_day);
    else if (key == "utc_offset") ok = g_dev->set_utc_offset(utc_offset_name(s.cfg.utc_offset_min));
    else if (key == "start_timecode") ok = g_dev->set_start_timecode(s.start_timecode);
    else if (key == "online_after_change") g_dev->set_after_change_minutes(s.cfg.after_change_ms / 60000.0f);
    else ok = false;
  });
  return ok ? nullptr
            : "the device refused the value (output_level line needs line_pin; power_mode needs the hybrid Wi-Fi mode; "
              "start_timecode must exist at the group's running fps)";
}

// finalize + native_check on a copy (the copy gets start_frames / has_line_pin). nullptr = ok.
static const char *check(Settings *s) {
  const char *e = finalize(*s);
  return e != nullptr ? e : native_check(*s, g_net_pending.wifi());
}

static const char *ENDL = "\n";

// ---------------------------------------------------------------------------
// commands
// ---------------------------------------------------------------------------
static int cmd_show(int, char **) {
  DevView dv = read_device();
  printf("settings file: %s%s", g_file_status.c_str(), ENDL);
  for (const auto &p : PARAMS) {
    std::string sv = p.get(g_saved), pv = p.get(g_pending);
    bool dirty = sv != pv;
    printf("%c %-26s = %s", dirty ? '*' : ' ', p.key, sv.c_str());
    if (dirty) printf("  -> %s (unsaved)", pv.c_str());
    if (p.live) {
      std::string d = device_value(p.key, dv);
      if (!d.empty() && d != (dirty ? pv : sv)) printf("  [running: %s]", d.c_str());
    }
    printf("  (%s%s) %s%s", scope_name(p.scope), p.live ? ", live" : "", p.help, ENDL);
  }
  printf("network (native only, not exported):%s", ENDL);
  for (const auto &p : NET_PARAMS) {
    std::string sv = net_display(p, g_net_saved), pv = net_display(p, g_net_pending);
    bool dirty = p.get(g_net_saved) != p.get(g_net_pending);
    printf("%c %-26s = %s", dirty ? '*' : ' ', p.key, sv.c_str());
    if (dirty) printf("  -> %s (unsaved)", pv.c_str());
    printf("  (node) %s%s", p.help, ENDL);
  }
  if (!dv.hybrid) printf("power_mode and online_timeout only apply to a hybrid receiver (wifi_ssid set).%s", ENDL);
  printf("start_frames are derived from start_timecode and fps when saved.%s", ENDL);
  return 0;
}

static int cmd_get(int argc, char **argv) {
  if (argc != 2) {
    printf("usage: get <key>%s", ENDL);
    return 1;
  }
  if (const NetParamDef *np = find_net_param(argv[1])) {
    std::string sv = net_display(*np, g_net_saved), pv = net_display(*np, g_net_pending);
    printf("%s = %s", np->key, pv.c_str());
    if (np->get(g_net_saved) != np->get(g_net_pending)) printf("  (unsaved; saved: %s)", sv.c_str());
    printf("  (node) %s%s", np->help, ENDL);
    return 0;
  }
  const ParamDef *p = find_param(argv[1]);
  if (p == nullptr) {
    printf("unknown parameter \"%s\" (type show for the list)%s", argv[1], ENDL);
    return 1;
  }
  std::string sv = p->get(g_saved), pv = p->get(g_pending);
  printf("%s = %s", p->key, pv.c_str());
  if (sv != pv) printf("  (unsaved; file has %s)", sv.c_str());
  if (p->live) {
    std::string d = device_value(p->key, read_device());
    if (!d.empty() && d != pv) printf("  [running: %s]", d.c_str());
  }
  printf("  (%s%s) %s%s", scope_name(p->scope), p->live ? ", live" : "", p->help, ENDL);
  return 0;
}

static int cmd_set(int argc, char **argv) {
  if (argc < 2) {
    printf("usage: set <key> <value...>   (the rest of the line is the value)%s", ENDL);
    return 1;
  }
  if (const NetParamDef *np = find_net_param(argv[1])) {
    // "set wifi_password" with no value clears it (open network); likewise the others
    std::string value = argc >= 3 ? join_args(argc, argv, 2) : "";
    const char *e = np->set(g_net_pending, value);
    if (e != nullptr) {
      printf("error: %s%s", e, ENDL);
      return 1;
    }
    printf("%s = %s%s", np->key, net_display(*np, g_net_pending).c_str(), ENDL);
    Settings trial = g_pending;
    const char *why = check(&trial);
    if (why != nullptr) printf("note: the pending settings are not valid yet: %s (fix before save)%s", why, ENDL);
    printf("needs a restart to take effect.%s", ENDL);
    printf("type save to keep it across reboots.%s", ENDL);
    return 0;
  }
  if (argc < 3) {
    printf("usage: set <key> <value...>   (the rest of the line is the value)%s", ENDL);
    return 1;
  }
  if (const RetiredParam *r = find_retired(argv[1])) {
    printf("warning: %s is no longer a setting (%s); ignored%s", r->key, r->why, ENDL);
    return 0;
  }
  const ParamDef *p = find_param(argv[1]);
  if (p == nullptr) {
    printf("unknown parameter \"%s\" (type show for the list)%s", argv[1], ENDL);
    return 1;
  }
  std::string value = join_args(argc, argv, 2);
  const char *e = p->set(g_pending, value);
  if (e != nullptr) {
    printf("error: %s%s", e, ENDL);
    return 1;
  }
  printf("%s = %s%s", p->key, p->get(g_pending).c_str(), ENDL);
  if (!strcmp(p->key, "source") && g_pending.source_was_wifi)
    printf("note: wifi is now ap with power_mode always_online (power_mode = %s)%s",
           power_mode_name(g_pending.cfg.power_mode), ENDL);
  if (!strcmp(p->key, "source") && g_pending.cfg.role == Role::BASE)
    printf("warning: a base has no time source; source only applies as a receiver%s", ENDL);
  Settings trial = g_pending;
  const char *why = check(&trial);
  if (why != nullptr) printf("note: the pending settings are not valid yet: %s (fix before save)%s", why, ENDL);
  if (p->live) {
    if (why != nullptr) {
      printf("not applied to the running device yet.%s", ENDL);
    } else if ((!strcmp(p->key, "power_mode") || !strcmp(p->key, "online_timeout")) && !read_device().hybrid) {
      printf("note: only a hybrid receiver (wifi_ssid set) uses this; no effect on this device now.%s", ENDL);
    } else {
      const char *ae = apply_live(p->key, g_pending);
      if (ae != nullptr) printf("error: %s%s", ae, ENDL);
      else printf("applied to the running device now.%s", ENDL);
    }
  } else {
    printf("needs a restart to take effect.%s", ENDL);
  }
  printf("type save to keep it across reboots.%s", ENDL);
  return 0;
}

static int cmd_save(int, char **) {
  Settings t = g_pending;
  const char *why = check(&t);
  if (why != nullptr) {
    printf("not saved, settings invalid: %s%s", why, ENDL);
    return 1;
  }
  esp_err_t err = settings_file_write(to_json(t));
  if (err == ESP_OK) err = net_settings_write(g_net_pending);
  if (err != ESP_OK) {
    printf("not saved, NVS error: %s%s", esp_err_to_name(err), ENDL);
    return 1;
  }
  g_saved = t;
  g_pending = t;
  g_net_saved = g_net_pending;
  g_file_status = "saved from the console";
  printf("saved.%s", ENDL);
  std::string need;
  for (const auto &p : PARAMS)
    if (!p.live && p.get(t) != p.get(g_running)) need += (need.empty() ? "" : ", ") + std::string(p.key);
  for (const auto &p : NET_PARAMS)
    if (p.get(g_net_saved) != p.get(g_net_running)) need += (need.empty() ? "" : ", ") + std::string(p.key);
  if (need.empty()) printf("no restart needed.%s", ENDL);
  else printf("restart to apply: %s%s", need.c_str(), ENDL);
  return 0;
}

// Text that can be pasted after "import ": quoted, with \ and " escaped for the console.
static std::string console_quote(const std::string &j) {
  std::string o = "\"";
  for (char c : j) {
    if (c == '"' || c == '\\') o += '\\';
    o += c;
  }
  return o + "\"";
}

static int cmd_export(int, char **) {
  if (to_json(g_saved) != to_json(g_pending)) printf("(unsaved edits are not included; save first)%s", ENDL);
  printf("%s%s", to_json(g_saved, true).c_str(), ENDL);
  printf("--- paste this line into another device ---%s", ENDL);
  printf("import %s%s", console_quote(to_json(g_saved)).c_str(), ENDL);
  return 0;
}

static int cmd_import(int argc, char **argv) {
  if (argc != 2) {
    printf("usage: import \"<json>\"  (double quotes inside escaped as \\\"; export prints a ready line)%s", ENDL);
    return 1;
  }
  Settings t = g_pending;
  std::string warn, bad;
  const char *e = from_json(t, argv[1], &warn, &bad);
  if (e != nullptr) {
    printf("error: %s%s%s%s", e, bad.empty() ? "" : " (key: ", bad.empty() ? "" : bad.c_str(), bad.empty() ? ENDL : ")\n");
    printf("nothing imported.%s", ENDL);
    return 1;
  }
  if (!warn.empty()) printf("warning: keys ignored: %s%s", warn.c_str(), ENDL);
  Settings f = t;
  const char *why = check(&f);
  if (why != nullptr) {
    printf("error: %s%s", why, ENDL);
    printf("nothing imported.%s", ENDL);
    return 1;
  }
  DevView dv = read_device();
  int live = 0;
  for (const auto &p : PARAMS) {
    if (!p.live) continue;
    std::string d = device_value(p.key, dv);
    if (!dv.hybrid && (!strcmp(p.key, "power_mode") || !strcmp(p.key, "online_timeout"))) continue;
    if (!d.empty() && d != p.get(f)) {
      if (apply_live(p.key, f) == nullptr) live++;
    }
  }
  g_pending = f;
  printf("imported into the pending settings (%d live value(s) applied).%s", live, ENDL);
  printf("type show to review, save to keep.%s", ENDL);
  return 0;
}

static int cmd_reset(int, char **) {
  esp_err_t err = settings_file_erase();
  if (err == ESP_OK) err = net_settings_erase();
  if (err != ESP_OK) {
    printf("NVS error: %s%s", esp_err_to_name(err), ENDL);
    return 1;
  }
  g_file_status = "erased (Kconfig defaults after restart)";
  printf("settings file and network settings erased. Restart to boot with the Kconfig defaults.%s", ENDL);
  return 0;
}

static int cmd_restart(int, char **) {
  printf("restarting...%s", ENDL);
  fflush(stdout);
  vTaskDelay(pdMS_TO_TICKS(100));
  esp_restart();
  return 0;
}

static int cmd_status(int, char **) {
  ltc_device::Snapshot sn;
  std::string tc;
  uint32_t rev = 0;
  run_in_main([&] {
    sn = g_dev->snapshot();
    tc = g_dev->timecode();
    rev = g_dev->settings_rev();
  });
  printf("state:       %s%s", sn.state.c_str(), ENDL);
  printf("timecode:    %s%s", tc.c_str(), ENDL);
  printf("reference AP: %s%s", sn.reference_ap.empty() ? "unknown" : sn.reference_ap.c_str(), ENDL);
  printf("locked:      %s%s", sn.locked ? "yes" : "no", ENDL);
  printf("ppm:         %.2f%s", sn.stats.ppm, ENDL);
  printf("sync error:  %.1f us%s", sn.stats.sync_residual_us, ENDL);
  if (!std::isnan(sn.temperature)) printf("temperature: %.1f C%s", sn.temperature, ENDL);
  else printf("temperature: unknown%s", ENDL);
  if (!std::isnan(sn.battery_v)) printf("battery:     %.2f V%s", sn.battery_v, ENDL);
  printf("settings rev: %u%s", (unsigned) rev, ENDL);
  if (g_host != nullptr && g_host->owns_wifi())
    printf("wifi:        %s%s", g_host->wifi_connected() ? "connected" : g_host->enabled() ? "connecting" : "off (low power)", ENDL);
  else
    printf("wifi:        not configured (own radio only)%s", ENDL);
  printf("time of day: %s%s", g_host != nullptr && g_host->time_valid() ? "valid (SNTP)" : "not set", ENDL);
  return 0;
}

static int cmd_jam(int, char **) {
  run_in_main([] { g_dev->jam(); });
  printf("jam requested.%s", ENDL);
  return 0;
}

static int cmd_sync(int, char **) {
  run_in_main([] { g_dev->sync_now(); });
  printf("sync window requested.%s", ENDL);
  return 0;
}

// ---------------------------------------------------------------------------
bool console_start(ltc_device::LtcDevice *dev, const NativeHost *host, const Settings &running, const Settings &saved,
                   const NetSettings &net, const std::string &file_status) {
  g_dev = dev;
  g_host = host;
  g_net_running = net;
  g_net_saved = net;
  g_net_pending = net;
  g_running = running;
  g_saved = saved;
  g_pending = saved;
  g_file_status = file_status;
  g_queue = xQueueCreate(4, sizeof(void *));
  if (g_queue == nullptr) {
    ESP_LOGE(TAG, "queue creation failed");
    return false;
  }

  esp_console_repl_t *repl = nullptr;
  esp_console_repl_config_t rc = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
  rc.prompt = "ltc> ";
  rc.task_stack_size = 6144;
  rc.task_priority = 1;  // far below the device's real-time task (configMAX_PRIORITIES - 3)
  rc.max_cmdline_length = 1024;  // an exported settings line is about 800 bytes
  rc.max_cmdline_args = 16;
  esp_console_dev_usb_serial_jtag_config_t dc = ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();
  esp_err_t err = esp_console_new_repl_usb_serial_jtag(&dc, &rc, &repl);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "console init: %s", esp_err_to_name(err));
    return false;
  }
  esp_console_register_help_command();

  struct Cmd {
    const char *name, *help, *hint;
    esp_console_cmd_func_t fn;
  };
  static const Cmd cmds[] = {
      {"show", "List every parameter: settings file value, unsaved edits, running value", nullptr, cmd_show},
      {"get", "Show one parameter", "<key>", cmd_get},
      {"set", "Edit a parameter (live ones apply at once); rest of the line is the value", "<key> <value...>", cmd_set},
      {"save", "Check the edits and write the settings file to NVS", nullptr, cmd_save},
      {"export", "Print the settings file as JSON and a line to import elsewhere", nullptr, cmd_export},
      {"import", "Load settings JSON (as printed by export) into the edits; then save", "\"<json>\"", cmd_import},
      {"reset", "Erase the settings file and network settings (Kconfig defaults after restart)", nullptr, cmd_reset},
      {"restart", "Restart the device", nullptr, cmd_restart},
      {"status", "State, timecode, lock, ppm, sync error, temperature, battery, Wi-Fi, time of day", nullptr, cmd_status},
      {"jam", "Re-take the time (base) / restart the timecode everywhere (synced node)", nullptr, cmd_jam},
      {"sync", "Open a sync window now", nullptr, cmd_sync},
  };
  for (const Cmd &c : cmds) {
    esp_console_cmd_t cmd = {};
    cmd.command = c.name;
    cmd.help = c.help;
    cmd.hint = c.hint;
    cmd.func = c.fn;
    err = esp_console_cmd_register(&cmd);
    if (err != ESP_OK) ESP_LOGW(TAG, "register %s: %s", c.name, esp_err_to_name(err));
  }
  err = esp_console_start_repl(repl);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "console start: %s", esp_err_to_name(err));
    return false;
  }
  return true;
}
