import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import esp32
from esphome.const import CONF_ID

ns = cg.esphome_ns.namespace("codec_bench")
Bench = ns.class_("CodecBench", cg.Component)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(Bench),
        cv.Optional("seconds", default=3): cv.int_range(1, 30),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_seconds(config["seconds"]))
    esp32.add_idf_component(name="espressif/esp_audio_codec", ref="2.6.2")
