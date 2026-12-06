import os
import shutil

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import esp32
from esphome.const import CONF_ID

# The LTC test signal uses the product encoder: copy ltc_core.h next to this
# component so it is compiled with it (the copy is git-ignored).
_HERE = os.path.dirname(os.path.abspath(__file__))
_CORE = os.path.join(_HERE, "..", "..", "..", "..", "..", "components", "ltc_gen", "ltc_core.h")
shutil.copyfile(_CORE, os.path.join(_HERE, "ltc_core.h"))

ns = cg.esphome_ns.namespace("codec_bench")
Bench = ns.class_("CodecBench", cg.Component)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(Bench),
        cv.Optional("seconds", default=3): cv.int_range(1, 30),
        cv.Optional("ltc_left", default=False): cv.boolean,
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_seconds(config["seconds"]))
    cg.add(var.set_ltc_left(config["ltc_left"]))
    esp32.add_idf_component(name="espressif/esp_audio_codec", ref="2.6.2")
