"""Check that ltc_params.h PARAMS and the ESPHome schema list the same options."""
import re
import sys
from pathlib import Path

comp = Path(__file__).resolve().parent.parent / "components" / "ltc_gen"
params = set(re.findall(r'\{"(\w+)", Scope::', (comp / "ltc_settings.h").read_text()))
# keys that are no longer settings (#56): the settings file and the YAML schema still accept them
retired = set(re.findall(r'^    \{"(\w+)", "', (comp / "ltc_settings.h").read_text(), re.M))
init = (comp / "__init__.py").read_text()
consts = dict(re.findall(r'^(CONF_\w+) = "(\w+)"', init, re.M))
consts.update({"CONF_CHANNEL": "channel", "CONF_PIN": "pin", "CONF_TEMPERATURE": "temperature", "CONF_TIME_ID": "time_id"})
schema = {consts[c] for c in re.findall(r"cv\.(?:Optional|Required)\((CONF_\w+)", init)}
# entities and the time component are ESPHome wiring, not parameters
wiring = {"time_id", "timecode", "sync_state", "reference_ap", "locked", "ppm", "sync_error", "phase_error", "temperature",
          "battery_voltage", "low_battery", "time_source_select",
          "always_online",  # older form of power_mode, still accepted by the YAML schema
          "hotspot_ssid"}  # compat-alias: old name of ap_ssid
yaml_params = schema - wiring
if retired & params:
    print(f"check_params: retired and still a parameter: {sorted(retired & params)}")
    sys.exit(1)
params |= retired
missing, extra = yaml_params - params, params - yaml_params
if missing or extra:
    print(f"check_params: only in __init__.py: {sorted(missing)}; only in ltc_settings.h: {sorted(extra)}")
    sys.exit(1)
print(f"check_params: {len(params)} parameters match")
