import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import text_sensor, uart
from esphome.const import CONF_ID, CONF_RX_PIN, CONF_TX_PIN

CODEOWNERS = ["@rubenbe"]
DEPENDENCIES = ["uart"]

m5rfid_ns = cg.esphome_ns.namespace("m5rfid")
M5RFIDTextSensor = m5rfid_ns.class_(
    "M5RFIDTextSensor", text_sensor.TextSensor, cg.Component, uart.UARTDevice
)

_MOVED_TO_UART = "Set this on the 'uart:' component instead"

CONFIG_SCHEMA = (
    text_sensor.text_sensor_schema(M5RFIDTextSensor)
    .extend(
        {
            cv.Optional(CONF_RX_PIN): cv.invalid(_MOVED_TO_UART),
            cv.Optional(CONF_TX_PIN): cv.invalid(_MOVED_TO_UART),
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(uart.UART_DEVICE_SCHEMA)
)

FINAL_VALIDATE_SCHEMA = uart.final_validate_device_schema(
    "m5rfid", baud_rate=115200, require_rx=True, require_tx=True
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await text_sensor.register_text_sensor(var, config)
    await uart.register_uart_device(var, config)
