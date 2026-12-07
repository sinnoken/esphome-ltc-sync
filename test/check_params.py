"""Check that ltc_params.h PARAMS and the ESPHome schema list the same options."""
import re
import sys
from pathlib import Path

comp = Path(__file__).resolve().parent.parent / "components" / "ltc_gen"
params = set(re.findall(r'\{"(\w+)", Scope::', (comp / "ltc_params.h").read_text()))
init = (comp / "__init__.py").read_text()
consts = dict(re.findall(r'^(CONF_\w+) = "(\w+)"', init, re.M))
consts.update({"CONF_CHANNEL": "channel", "CONF_PIN": "pin", "CONF_TEMPERATURE": "temperature", "CONF_TIME_ID": "time_id"})
schema = {consts[c] for c in re.findall(r"cv\.(?:Optional|Required)\((CONF_\w+)", init)}
wiring = {"pin", "pps_pin", "line_pin", "time_id", "timecode", "sync_state", "locked", "ppm", "sync_error",
          "phase_error", "temperature"}
yaml_params = schema - wiring
missing, extra = yaml_params - params, params - yaml_params
if missing or extra:
    print(f"check_params: only in __init__.py: {sorted(missing)}; only in ltc_params.h: {sorted(extra)}")
    sys.exit(1)
print(f"check_params: {len(params)} parameters match")
