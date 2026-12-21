"""ESPHome external component: SMPTE LTC generator synchronised to the beacon
TSF of an AP (e.g. a phone hotspot) or to an ESP-NOW base."""

import logging
import re

from esphome import pins
import esphome.codegen as cg
from esphome.components import binary_sensor, esp32, sensor, text_sensor
from esphome.components import time as time_
import esphome.config_validation as cv
from esphome.const import (
    CONF_CHANNEL,
    CONF_ID,
    CONF_PIN,
    CONF_TEMPERATURE,
    CONF_TIME_ID,
    DEVICE_CLASS_TEMPERATURE,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT,
    UNIT_CELSIUS,
)
import esphome.final_validate as fv

_LOGGER = logging.getLogger(__name__)

CODEOWNERS = []
DEPENDENCIES = ["esp32"]
AUTO_LOAD = ["sensor", "text_sensor", "binary_sensor"]

ltc_gen_ns = cg.esphome_ns.namespace("ltc_gen")
LtcGen = ltc_gen_ns.class_("LtcGen", cg.Component)
Role = ltc_gen_ns.enum("Role", is_class=True)
Source = ltc_gen_ns.enum("Source", is_class=True)

CONF_ROLE = "role"
CONF_FPS = "fps"
CONF_INVERT = "invert"
CONF_PPS_PIN = "pps_pin"
CONF_LINE_PIN = "line_pin"
CONF_LED_PIN = "led_pin"
CONF_BATTERY_PIN = "battery_pin"
CONF_BATTERY_DIVIDER = "battery_divider"
CONF_BATTERY_VOLTAGE = "battery_voltage"
CONF_OUTPUT_LEVEL = "output_level"
CONF_INITIAL_WINDOW = "initial_window"
CONF_WINDOW = "window"
CONF_LOG_STATS = "log_stats"
CONF_RESYNC_INTERVAL = "resync_interval"
CONF_TEMPERATURE_COMPENSATION = "temperature_compensation"  # retired (#56): automatic
CONF_PERSIST_MODEL = "persist_temperature_model"  # retired (#56): always on
CONF_OUTPUT_OFFSET = "output_offset_us"
CONF_START_TIMECODE = "start_timecode"
CONF_PPM = "ppm"
CONF_SYNC_ERROR = "sync_error"
CONF_PHASE_ERROR = "phase_error"
CONF_TIMECODE = "timecode"
CONF_SOURCE = "source"
CONF_SYNC_STATE = "sync_state"
CONF_REFERENCE_AP = "reference_ap"
CONF_AP_SSID = "ap_ssid"
CONF_HOTSPOT_SSID = "hotspot_ssid"  # compat-alias: old name of ap_ssid, still accepted
CONF_ONLINE_TIMEOUT = "online_timeout"
CONF_ONLINE_AFTER_CHANGE = "online_after_change"
CONF_USB_KEEPS_ONLINE = "usb_keeps_online"
CONF_ALWAYS_ONLINE = "always_online"  # before power_mode; still accepted
CONF_POWER_MODE = "power_mode"
POWER_MODES = {"hybrid": 0, "low_power": 1, "always_online": 2}
CONF_SYNC_GROUP = "sync_group"
CONF_SETTINGS_SYNC = "settings_sync"  # retired (#56): always on
CONF_TIME_SOURCE_SELECT = "time_source_select"
CONF_LOCKED = "locked"
CONF_LOW_BATTERY = "low_battery"
CONF_LOW_BATTERY_WARNING = "low_battery_warning"
CONF_LOW_BATTERY_CUTOFF = "low_battery_cutoff"
CONF_LED_MODE = "led_mode"
CONF_ONLINE_IDLE_TIMEOUT = "online_idle_timeout"
CONF_TIME_OF_DAY = "time_of_day"
CONF_UTC_OFFSET = "utc_offset"
CONF_AUDIO = "audio"
CONF_AUDIO_PIN = "audio_pin"
CONF_AUDIO_CLICK_PIN = "audio_click_pin"

# receiver / base; node / master are the older names
ROLES = {"receiver": Role.RECEIVER, "base": Role.BASE, "node": Role.RECEIVER, "master": Role.BASE}


def _is_base(config):
    return config[CONF_ROLE] in ("base", "master")
# receiver's time source: ap | auto. Old values stay accepted (#56): espnow = auto,
# wifi = ap + power_mode: always_online
SOURCES = {"ap": Source.AP, "auto": Source.AUTO}
SOURCES["hotspot"] = Source.AP  # compat-alias: old name of source ap
SOURCES["espnow"] = Source.AUTO  # compat-alias: merged into auto (#56)
SOURCES["wifi"] = Source.AP  # compat-alias: ap + power_mode: always_online (#56)
# retired options (#56): still accepted, with a warning, and ignored
RETIRED = {
    CONF_SETTINGS_SYNC: "settings sync is always on",
    CONF_PERSIST_MODEL: "the temperature model is always saved",
    CONF_TEMPERATURE_COMPENSATION: "automatic: on when the chip has a temperature sensor",
}
# value = ltc_core::Rate enum
FPS = {"24": 0, "25": 1, "29.97df": 2, "29.97": 2, "30": 3}
NOMINAL = {0: 24, 1: 25, 2: 30, 3: 30}


def _fps(value):
    value = cv.string(value).lower().replace(" ", "")
    if value not in FPS:
        raise cv.Invalid(f"fps must be one of 24, 25, 29.97df, 30 (got {value})")
    return value


def _timecode(value):
    value = cv.string(value)
    m = re.fullmatch(r"(\d{1,2}):(\d{2}):(\d{2})[:;.](\d{2})", value)
    if not m:
        raise cv.Invalid("timecode must look like HH:MM:SS:FF")
    h, mi, s, f = (int(x) for x in m.groups())
    if h > 23 or mi > 59 or s > 59 or f > 29:
        raise cv.Invalid("timecode out of range")
    return [h, mi, s, f]


def _tc_to_frames(tc, rate):
    h, m, s, f = tc
    nom = NOMINAL[rate]
    frames = ((h * 60 + m) * 60 + s) * nom + f
    if rate == 2:  # drop frame
        total_min = h * 60 + m
        frames -= 2 * (total_min - total_min // 10)
    return frames


# Ranges of the duration options in ms (ltc_params.h `limits`, the table in
# ltc_settings.h; test/check_parity.py checks both). ZERO_OK: 0 is allowed too.
DAY_MS = 86400000
LIMITS_MS = {
    CONF_INITIAL_WINDOW: (9000, 120000),
    CONF_WINDOW: (1000, 60000),
    CONF_RESYNC_INTERVAL: (60000, DAY_MS),
    CONF_ONLINE_TIMEOUT: (0, DAY_MS),
    CONF_ONLINE_AFTER_CHANGE: (0, DAY_MS),
    CONF_LOG_STATS: (0, DAY_MS),
    CONF_ONLINE_IDLE_TIMEOUT: (0, DAY_MS),
}
ZERO_OK = {CONF_RESYNC_INTERVAL}
SYNC_GROUP_MAX = 32


def _check_ms(key, ms):
    """Raises cv.Invalid when `ms` is outside the range of option `key`."""
    lo, hi = LIMITS_MS[key]
    if (ms == 0 and key in ZERO_OK) or lo <= ms <= hi:
        return ms
    zero = "0 or " if key in ZERO_OK else ""
    raise cv.Invalid(f"{key} must be {zero}{lo} ms .. {hi} ms")


def _duration(key):
    def validator(value):
        value = cv.positive_time_period_milliseconds(value)
        _check_ms(key, value.total_milliseconds)
        return value

    return validator


def _utc_offset(value):
    """"+08:00" / "-03:30" / "+8" -> minutes; -12:00 .. +14:00 in 15-minute steps (ltc_params.h)."""
    if isinstance(value, int) and not isinstance(value, bool):
        value = f"{value:+d}"  # YAML reads a bare +8 as a number
    value = cv.string(value).strip()
    m = re.fullmatch(r"([+-]?)(\d{1,2})(?::(\d{2}))?", value)
    if not m or (m.group(3) and int(m.group(3)) > 59):
        raise cv.Invalid("utc_offset must look like +08:00 or -03:30")
    minutes = (-1 if m.group(1) == "-" else 1) * (int(m.group(2)) * 60 + int(m.group(3) or 0))
    if minutes % 15 or not -720 <= minutes <= 840:
        raise cv.Invalid("utc_offset must be -12:00 .. +14:00 in steps of 15 minutes")
    return minutes


def _audio(value):
    """off / on (YAML turns a bare off / on into a boolean); receive / send = on."""
    if isinstance(value, bool):
        return "on" if value else "off"
    value = cv.string(value).lower()
    if value in ("on", "true", "receive", "send"):
        return "on"
    if value in ("off", "false"):
        return "off"
    raise cv.Invalid("audio must be off or on")


def _validate_config(config):
    if _is_base(config) and CONF_SOURCE in config:
        raise cv.Invalid(
            "source: a base has no time source (it is the group's clock, or follows the AP it is "
            "connected to); remove source: from a base"
        )
    for key, why in RETIRED.items():
        if key in config:
            _LOGGER.warning("ltc_gen: %s is no longer an option (%s); ignored", key, why)
    if config.get(CONF_SOURCE) == "espnow":
        _LOGGER.info("ltc_gen: source: espnow is now source: auto (an AP is used when heard, else the base)")
    if CONF_TIME_OF_DAY in config and config[CONF_TIME_OF_DAY] and CONF_TIME_ID not in config:
        raise cv.Invalid("time_of_day needs time_id (a time source such as sntp or homeassistant)")
    w, c = float(config[CONF_LOW_BATTERY_WARNING]), float(config[CONF_LOW_BATTERY_CUTOFF])
    if w > 0 and c > 0 and w < c:
        raise cv.Invalid("low_battery_warning must be at least low_battery_cutoff")
    if CONF_LOW_BATTERY in config and CONF_BATTERY_PIN not in config:
        raise cv.Invalid("low_battery needs battery_pin")
    if CONF_POWER_MODE in config and CONF_ALWAYS_ONLINE in config:
        raise cv.Invalid("use power_mode only (always_online is the older form of power_mode: always_online)")
    if config.get(CONF_SOURCE) == "wifi":  # compat-alias: ap + always_online
        _LOGGER.info("ltc_gen: source: wifi is now source: ap with power_mode: always_online")
        config.pop(CONF_ALWAYS_ONLINE, None)
        config[CONF_POWER_MODE] = "always_online"
    if CONF_BATTERY_VOLTAGE in config and CONF_BATTERY_PIN not in config:
        raise cv.Invalid("battery_voltage needs battery_pin")
    _check_pins({k: v["number"] for k, v in config.items() if k in PIN_KEYS})
    if config[CONF_OUTPUT_LEVEL] == "line" and CONF_LINE_PIN not in config:
        raise cv.Invalid("output_level: line needs line_pin (the line-level resistor tap)")
    _start_frames(config[CONF_START_TIMECODE], config[CONF_FPS])
    return config


PIN_KEYS = (CONF_PIN, CONF_LINE_PIN, CONF_PPS_PIN, CONF_LED_PIN, CONF_BATTERY_PIN, CONF_AUDIO_PIN, CONF_AUDIO_CLICK_PIN)


def _check_pins(pins_by_key):
    """{option: GPIO number}: no GPIO used twice (ltc_settings.h finalize())."""
    used = {}
    for key in PIN_KEYS:
        if key in pins_by_key:
            num = pins_by_key[key]
            if num in used:
                raise cv.Invalid(f"{key} and {used[num]} use the same GPIO{num}")
            used[num] = key


def _start_frames(tc, fps):
    """[h, m, s, f] from _timecode at `fps` -> frames; the label must exist (ltc_params.h parse_timecode())."""
    rate = FPS[fps]
    _h, m, s, f = tc
    if f >= NOMINAL[rate]:
        raise cv.Invalid(f"start_timecode frame {f:02d} does not exist at {fps} fps")
    if rate == 2 and s == 0 and f < 2 and m % 10 != 0:
        raise cv.Invalid("start_timecode uses a label skipped by drop-frame (frames 00/01 of most minutes)")
    return _tc_to_frames(tc, rate)


def _drop_absent_pins(config):
    """An optional pin set to none (or -1) is not connected: drop it, so one YAML
    with substitutions can build boards without that part (boards/*.json -1).
    Without battery_pin the battery entities are dropped too."""
    if not isinstance(config, dict):
        return config
    config = dict(config)
    for key in (CONF_LINE_PIN, CONF_PPS_PIN, CONF_LED_PIN, CONF_BATTERY_PIN, CONF_AUDIO_PIN, CONF_AUDIO_CLICK_PIN):
        v = config.get(key)
        if v == -1 or (isinstance(v, str) and v.strip().lower() in ("none", "-1")):
            del config[key]
            if key == CONF_BATTERY_PIN:
                config.pop(CONF_BATTERY_VOLTAGE, None)
                config.pop(CONF_LOW_BATTERY, None)
    return config


CONFIG_SCHEMA = cv.All(
    _drop_absent_pins,
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(LtcGen),
            cv.Required(CONF_PIN): pins.internal_gpio_output_pin_schema,
            cv.Optional(CONF_PPS_PIN): pins.internal_gpio_output_pin_schema,
            # second resistor tap for line level (docs/manual/hardware.md); `pin` is the mic tap
            cv.Optional(CONF_LINE_PIN): pins.internal_gpio_output_pin_schema,
            # "locked" LED (on = locked), driven by the component (same on the native firmware)
            cv.Optional(CONF_LED_PIN): pins.internal_gpio_output_pin_schema,
            # battery: ADC pin of a divider (carrier PCB: VBAT/2 on GPIO3), read every 60 s
            cv.Optional(CONF_BATTERY_PIN): pins.internal_gpio_input_pin_schema,
            cv.Optional(CONF_BATTERY_DIVIDER, default=2.0): cv.float_range(min=1.0, max=10.0),
            cv.Optional(CONF_OUTPUT_LEVEL, default="mic"): cv.one_of("mic", "line", lower=True),
            cv.Optional(CONF_INVERT, default=False): cv.boolean,
            # first-boot default; changed at run time with set_role() ("Role" select)
            cv.Optional(CONF_ROLE, default="receiver"): cv.one_of(*ROLES, lower=True),
            cv.Optional(CONF_FPS, default="30"): _fps,
            # receiver's time source (default auto, #10), first-boot default; set_source()
            # ("Time Source" select). Not allowed on a base.
            cv.Optional(CONF_SOURCE): cv.one_of(*SOURCES, lower=True),
            # the "Time Source" select: hidden from Home Assistant on a base
            cv.Optional(CONF_TIME_SOURCE_SELECT): cv.use_id(cg.EntityBase),
            cv.Optional(CONF_AP_SSID): cv.ssid,
            cv.Optional(CONF_HOTSPOT_SSID): cv.ssid,  # compat-alias: old name of ap_ssid
            # hybrid (source: ap + wifi: component): stay online this long after boot
            cv.Optional(CONF_ONLINE_TIMEOUT, default="30min"): _duration(CONF_ONLINE_TIMEOUT),
            # ... and go to low power this long after the last setting change
            cv.Optional(CONF_ONLINE_AFTER_CHANGE, default="2min"): _duration(CONF_ONLINE_AFTER_CHANGE),
            # stay online while plugged into a computer (USB data connection)
            cv.Optional(CONF_USB_KEEPS_ONLINE, default=True): cv.boolean,
            # hybrid: never go to low power (first-boot default; HA switch saves per node)
            # hybrid: online after boot (online_timeout), then low power; low_power: no
            # online phase; always_online: never low power (first-boot default, saved per node)
            cv.Optional(CONF_POWER_MODE): cv.one_of(*POWER_MODES, lower=True),
            cv.Optional(CONF_ALWAYS_ONLINE): cv.boolean,  # older: true = power_mode: always_online
            # nodes with the same sync_group share fps / jam / intervals over ESP-NOW
            cv.Optional(CONF_SETTINGS_SYNC): cv.boolean,  # retired: always on
            cv.Optional(CONF_SYNC_GROUP, default="ltc"): cv.All(
                cv.string_strict, cv.Length(min=1, max=SYNC_GROUP_MAX)
            ),
            # AP: optional (scanned when omitted); espnow: must match the base;
            # base without an AP name: set = stand-alone on this channel. 0 = not set
            cv.Optional(CONF_CHANNEL): cv.int_range(min=0, max=13),
            cv.Optional(CONF_INITIAL_WINDOW, default="12s"): _duration(CONF_INITIAL_WINDOW),
            cv.Optional(CONF_WINDOW, default="3s"): _duration(CONF_WINDOW),
            # one INFO line with the sensor values every N (serial log); 0s = off
            cv.Optional(CONF_LOG_STATS, default="0s"): _duration(CONF_LOG_STATS),
            # 0s = calibrate at boot (+ 1, 5, 15 min) and then free-run forever
            # (online, a receiver syncs every minute anyway); else 1min .. 24h
            cv.Optional(CONF_RESYNC_INTERVAL, default="10min"): _duration(CONF_RESYNC_INTERVAL),
            cv.Optional(CONF_TEMPERATURE_COMPENSATION): cv.boolean,  # retired: automatic by chip
            cv.Optional(CONF_PERSIST_MODEL): cv.boolean,  # retired: always on
            # constant correction in µs (measure once with a scope, see docs)
            cv.Optional(CONF_OUTPUT_OFFSET, default=0): cv.int_range(min=-100000, max=100000),
            cv.Optional(CONF_START_TIMECODE, default="00:00:00:00"): _timecode,
            cv.Optional(CONF_TIME_ID): cv.use_id(time_.RealTimeClock),
            cv.Optional(CONF_TIMECODE): text_sensor.text_sensor_schema(icon="mdi:timer-outline"),
            cv.Optional(CONF_SYNC_STATE): text_sensor.text_sensor_schema(
                icon="mdi:sync", entity_category=ENTITY_CATEGORY_DIAGNOSTIC
            ),
            # the AP whose TSF is the time reference: "SSID (bssid)"
            cv.Optional(CONF_REFERENCE_AP): text_sensor.text_sensor_schema(
                icon="mdi:wifi", entity_category=ENTITY_CATEGORY_DIAGNOSTIC
            ),
            cv.Optional(CONF_LOCKED): binary_sensor.binary_sensor_schema(
                icon="mdi:lock-clock", entity_category=ENTITY_CATEGORY_DIAGNOSTIC
            ),
            # on while the battery is below low_battery_warning
            cv.Optional(CONF_LOW_BATTERY): binary_sensor.binary_sensor_schema(
                device_class="battery", entity_category=ENTITY_CATEGORY_DIAGNOSTIC
            ),
            # battery: warn below, and below the cutoff stop LTC and deep sleep (0 = off)
            cv.Optional(CONF_LOW_BATTERY_WARNING, default=3.5): cv.Any(
                cv.one_of(0, 0.0), cv.float_range(min=2.5, max=4.5)
            ),
            cv.Optional(CONF_LOW_BATTERY_CUTOFF, default=3.3): cv.Any(
                cv.one_of(0, 0.0), cv.float_range(min=2.5, max=4.5)
            ),
            # locked LED: blink (a short flash every 2 s, ~0.1 mA) or steady (~4 mA)
            cv.Optional(CONF_LED_MODE, default="blink"): cv.one_of("blink", "steady", lower=True),
            # hybrid: low power this long after power-on if no Home Assistant client connected; 0s = off
            cv.Optional(CONF_ONLINE_IDLE_TIMEOUT, default="5min"): _duration(CONF_ONLINE_IDLE_TIMEOUT),
            # timecode = time of day (group setting, first-boot default; "Time of Day" switch):
            # an online node or base with time_id sets the group's origin
            cv.Optional(CONF_TIME_OF_DAY, default=False): cv.boolean,
            # time of day = UTC + this, for the whole group (synced; "UTC Offset" select). No DST.
            cv.Optional(CONF_UTC_OFFSET, default="+08:00"): _utc_offset,
            # audio reference track (first-boot default, "Audio" select saves per node):
            # base: sends (a test signal for now), receiver: plays it on audio_pin. LTC unchanged.
            cv.Optional(CONF_AUDIO, default="off"): _audio,
            # receiver: I2S PDM output of the reference track (XIAO ESP32C3: GPIO7 = D5)
            cv.Optional(CONF_AUDIO_PIN): pins.internal_gpio_output_pin_schema,
            # test: 1 ms pulse whenever the receiver outputs the click (once per second)
            cv.Optional(CONF_AUDIO_CLICK_PIN): pins.internal_gpio_output_pin_schema,
            cv.Optional(CONF_PPM): sensor.sensor_schema(
                unit_of_measurement="ppm",
                accuracy_decimals=3,
                icon="mdi:sine-wave",
                state_class=STATE_CLASS_MEASUREMENT,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            cv.Optional(CONF_SYNC_ERROR): sensor.sensor_schema(
                unit_of_measurement="µs",
                accuracy_decimals=0,
                icon="mdi:timer-sand",
                state_class=STATE_CLASS_MEASUREMENT,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            cv.Optional(CONF_PHASE_ERROR): sensor.sensor_schema(
                unit_of_measurement="µs",
                accuracy_decimals=1,
                icon="mdi:chart-bell-curve",
                state_class=STATE_CLASS_MEASUREMENT,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            cv.Optional(CONF_BATTERY_VOLTAGE): sensor.sensor_schema(
                unit_of_measurement="V",
                accuracy_decimals=2,
                device_class="voltage",
                state_class=STATE_CLASS_MEASUREMENT,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            cv.Optional(CONF_TEMPERATURE): sensor.sensor_schema(
                unit_of_measurement=UNIT_CELSIUS,
                accuracy_decimals=1,
                device_class=DEVICE_CLASS_TEMPERATURE,
                state_class=STATE_CLASS_MEASUREMENT,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on_esp32,
    _validate_config,
)


def _final_validate(config):
    full = fv.full_config.get()
    if CONF_AP_SSID in config and CONF_HOTSPOT_SSID in config:  # compat-alias
        raise cv.Invalid("use ap_ssid only (hotspot_ssid is its old name)")  # compat-alias
    if not _is_base(config):
        source = config.get(CONF_SOURCE, "auto")
        if source == "wifi" and "wifi" not in full:  # compat-alias
            raise cv.Invalid("ltc_gen source: wifi needs the 'wifi:' component (connect to the AP / router)")
        if source in ("ap", "hotspot") and "wifi" not in full and CONF_AP_SSID not in config and CONF_HOTSPOT_SSID not in config:  # compat-alias
            raise cv.Invalid("source: ap without wifi needs ap_ssid (the name of your phone's hotspot)")
    if "wifi" in full:
        # Hybrid nodes switch wifi off in low-power mode; online nodes and bases
        # run on set without Home Assistant or with the AP coming and going.
        # A reboot would interrupt LTC (and, for a base, make every node jump).
        api = full.get("api")
        if api is not None and api.get("reboot_timeout") and api["reboot_timeout"].total_milliseconds != 0:
            raise cv.Invalid("ltc_gen with wifi: set 'api: reboot_timeout: 0s' (a reboot interrupts LTC)")
        if full["wifi"].get("reboot_timeout") and full["wifi"]["reboot_timeout"].total_milliseconds != 0:
            raise cv.Invalid("ltc_gen with wifi: set 'wifi: reboot_timeout: 0s' (a reboot interrupts LTC)")
    if "espnow" in full:
        raise cv.Invalid(
            "ltc_gen drives ESP-NOW directly; it cannot be combined with the 'espnow:' component."
        )
    for s in full.get("sensor", []):
        if s.get("platform") == "adc" and CONF_BATTERY_PIN in config:
            raise cv.Invalid(
                "ltc_gen reads the battery itself (battery_pin / battery_voltage); "
                "remove the adc sensor (both would claim the same ADC unit)."
            )
        if s.get("platform") == "internal_temperature":
            raise cv.Invalid(
                "ltc_gen uses the internal temperature sensor itself; use its 'temperature:' "
                "option instead of the internal_temperature platform."
            )
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config):
    esp32.include_builtin_idf_component("esp_driver_rmt")
    esp32.include_builtin_idf_component("esp_driver_tsens")
    esp32.include_builtin_idf_component("esp_driver_gpio")
    esp32.include_builtin_idf_component("esp_wifi")
    esp32.include_builtin_idf_component("esp_phy")
    esp32.include_builtin_idf_component("esp_event")
    esp32.include_builtin_idf_component("esp_netif")
    esp32.include_builtin_idf_component("esp_driver_usb_serial_jtag")
    esp32.include_builtin_idf_component("esp_adc")
    esp32.include_builtin_idf_component("esp_driver_i2s")
    # audio reference track: SBC encoder / decoder (only SBC is linked)
    esp32.add_idf_component(name="espressif/esp_audio_codec", ref="2.6.2")

    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)

    pin = await cg.gpio_pin_expression(config[CONF_PIN])
    cg.add(var.set_pin(pin))
    if CONF_LINE_PIN in config:
        lp = await cg.gpio_pin_expression(config[CONF_LINE_PIN])
        cg.add(var.set_line_pin(lp))
    cg.add(var.set_initial_level(1 if config[CONF_OUTPUT_LEVEL] == "line" else 0))
    if CONF_LED_PIN in config:
        led = await cg.gpio_pin_expression(config[CONF_LED_PIN])
        cg.add(var.set_led_pin(led))
    if CONF_BATTERY_PIN in config:
        bat = await cg.gpio_pin_expression(config[CONF_BATTERY_PIN])
        cg.add(var.set_battery_pin(bat))
    cg.add(var.set_battery_divider(config[CONF_BATTERY_DIVIDER]))
    if CONF_PPS_PIN in config:
        pps = await cg.gpio_pin_expression(config[CONF_PPS_PIN])
        cg.add(var.set_pps_pin(pps))
    cg.add(var.set_invert(config[CONF_INVERT]))
    cg.add(var.set_role(ROLES[config[CONF_ROLE]]))
    rate = FPS[config[CONF_FPS]]
    cg.add(var.set_rate(rate))
    cg.add(var.set_source(SOURCES[config.get(CONF_SOURCE, "auto")]))
    if CONF_TIME_SOURCE_SELECT in config:
        sel = await cg.get_variable(config[CONF_TIME_SOURCE_SELECT])
        cg.add(var.set_source_select(sel))
    cg.add(var.set_online_timeout(config[CONF_ONLINE_TIMEOUT].total_milliseconds))
    cg.add(var.set_after_change(config[CONF_ONLINE_AFTER_CHANGE].total_milliseconds))
    cg.add(var.set_usb_keeps_online(config[CONF_USB_KEEPS_ONLINE]))
    mode = config.get(CONF_POWER_MODE)
    if mode is None:
        mode = "always_online" if config.get(CONF_ALWAYS_ONLINE, False) else "hybrid"
    cg.add(var.set_power_mode_default(POWER_MODES[mode]))
    cg.add(var.set_sync_group(config[CONF_SYNC_GROUP]))
    ap_ssid = config.get(CONF_AP_SSID, config.get(CONF_HOTSPOT_SSID))  # compat-alias: old key
    if ap_ssid is not None:
        cg.add(var.set_ap_ssid(ap_ssid))
    if CONF_CHANNEL in config:
        cg.add(var.set_channel(config[CONF_CHANNEL]))
    cg.add(var.set_initial_window(config[CONF_INITIAL_WINDOW].total_milliseconds))
    cg.add(var.set_window(config[CONF_WINDOW].total_milliseconds))
    cg.add(var.set_log_stats(config[CONF_LOG_STATS].total_milliseconds))
    cg.add(var.set_resync_interval(config[CONF_RESYNC_INTERVAL].total_milliseconds))
    cg.add(var.set_output_offset(config[CONF_OUTPUT_OFFSET]))
    cg.add(var.set_start_timecode_frames(_tc_to_frames(config[CONF_START_TIMECODE], rate)))

    if CONF_TIME_ID in config:
        cg.add_define("LTC_GEN_USE_TIME")
        t = await cg.get_variable(config[CONF_TIME_ID])
        cg.add(var.set_time(t))

    if CONF_TIMECODE in config:
        s = await text_sensor.new_text_sensor(config[CONF_TIMECODE])
        cg.add(var.set_timecode_sensor(s))
    if CONF_SYNC_STATE in config:
        s = await text_sensor.new_text_sensor(config[CONF_SYNC_STATE])
        cg.add(var.set_state_sensor(s))
    if CONF_REFERENCE_AP in config:
        s = await text_sensor.new_text_sensor(config[CONF_REFERENCE_AP])
        cg.add(var.set_reference_ap_sensor(s))
    if CONF_LOCKED in config:
        s = await binary_sensor.new_binary_sensor(config[CONF_LOCKED])
        cg.add(var.set_locked_sensor(s))
    if CONF_LOW_BATTERY in config:
        s = await binary_sensor.new_binary_sensor(config[CONF_LOW_BATTERY])
        cg.add(var.set_low_battery_sensor(s))
    cg.add(var.set_low_battery(float(config[CONF_LOW_BATTERY_WARNING]), float(config[CONF_LOW_BATTERY_CUTOFF])))
    cg.add(var.set_led_mode(1 if config[CONF_LED_MODE] == "blink" else 0))
    cg.add(var.set_online_idle(config[CONF_ONLINE_IDLE_TIMEOUT].total_milliseconds))
    cg.add(var.set_time_of_day_default(config[CONF_TIME_OF_DAY]))
    cg.add(var.set_utc_offset_default(config[CONF_UTC_OFFSET]))
    cg.add(var.set_audio_default(1 if config[CONF_AUDIO] == "on" else 0))
    if CONF_AUDIO_PIN in config:
        ap = await cg.gpio_pin_expression(config[CONF_AUDIO_PIN])
        cg.add(var.set_audio_pin(ap))
    if CONF_AUDIO_CLICK_PIN in config:
        cp = await cg.gpio_pin_expression(config[CONF_AUDIO_CLICK_PIN])
        cg.add(var.set_audio_click_pin(cp))
    for key, setter in (
        (CONF_PPM, "set_ppm_sensor"),
        (CONF_SYNC_ERROR, "set_sync_error_sensor"),
        (CONF_PHASE_ERROR, "set_phase_error_sensor"),
        (CONF_TEMPERATURE, "set_temperature_sensor"),
        (CONF_BATTERY_VOLTAGE, "set_battery_sensor"),
    ):
        if key in config:
            s = await sensor.new_sensor(config[key])
            cg.add(getattr(var, setter)(s))
