import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import esp32
from esphome.const import CONF_ID

ns = cg.esphome_ns.namespace("espnow_proto")
Ts = ns.class_("EspnowProto", cg.Component)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(Ts),
        cv.Required("role"): cv.one_of("tx", "rx", lower=True),
        cv.Optional("channel", default=1): cv.int_range(1, 13),
        cv.Optional("suite", default=3): cv.one_of(3, 4, int=True),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_tx(config["role"] == "tx"))
    cg.add(var.set_channel(config["channel"]))
    cg.add(var.set_suite(config["suite"]))
    for c in ("esp_wifi", "esp_phy", "esp_event", "esp_netif"):
        esp32.include_builtin_idf_component(c)
