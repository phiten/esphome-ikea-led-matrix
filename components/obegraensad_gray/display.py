import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import display
from esphome.const import CONF_ID, CONF_LAMBDA, CONF_PAGES

DEPENDENCIES = ["esp32"]

CONF_LATCH_PIN = "latch_pin"
CONF_CLOCK_PIN = "clock_pin"
CONF_DATA_PIN = "data_pin"
CONF_BIT_DEPTH = "bit_depth"
CONF_UNIT_US = "unit_us"
CONF_GAMMA = "gamma"
CONF_SPI_FREQUENCY = "spi_frequency"

obegraensad_gray_ns = cg.esphome_ns.namespace("obegraensad_gray")
GrayPanel = obegraensad_gray_ns.class_("GrayPanel", display.DisplayBuffer)


def _validate_timing(config):
    # The next plane is shifted in while the current one is lit, so the
    # shortest plane must outlast one shift (256 bits) plus ISR overhead.
    shift_us = 256 * 1_000_000 / config[CONF_SPI_FREQUENCY]
    if config[CONF_UNIT_US] < shift_us + 8:
        raise cv.Invalid(
            f"unit_us must be at least {int(shift_us + 8)} us at "
            f"spi_frequency {config[CONF_SPI_FREQUENCY]} Hz"
        )
    return config


CONFIG_SCHEMA = cv.All(
    display.FULL_DISPLAY_SCHEMA.extend(
        {
            cv.GenerateID(): cv.declare_id(GrayPanel),
            cv.Required(CONF_LATCH_PIN): cv.int_range(0, 39),
            cv.Required(CONF_CLOCK_PIN): cv.int_range(0, 39),
            cv.Required(CONF_DATA_PIN): cv.int_range(0, 39),
            # Grey levels = 2^bit_depth
            cv.Optional(CONF_BIT_DEPTH, default=6): cv.int_range(1, 8),
            # On-time of the least significant bit plane in microseconds.
            # Refresh rate = 1e6 / (unit_us * (2^bit_depth - 1)).
            cv.Optional(CONF_UNIT_US, default=50): cv.int_range(20, 2000),
            cv.Optional(CONF_GAMMA, default=2.2): cv.float_range(1.0, 3.5),
            cv.Optional(CONF_SPI_FREQUENCY, default=10_000_000): cv.int_range(
                1_000_000, 20_000_000
            ),
        }
    ).extend(cv.polling_component_schema("50ms")),
    cv.has_at_most_one_key(CONF_PAGES, CONF_LAMBDA),
    _validate_timing,
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await display.register_display(var, config)

    cg.add(
        var.set_pins(
            config[CONF_LATCH_PIN], config[CONF_CLOCK_PIN], config[CONF_DATA_PIN]
        )
    )
    cg.add(var.set_bit_depth(config[CONF_BIT_DEPTH]))
    cg.add(var.set_unit_us(config[CONF_UNIT_US]))
    cg.add(var.set_gamma(config[CONF_GAMMA]))
    cg.add(var.set_spi_frequency(config[CONF_SPI_FREQUENCY]))
    cg.add_library("SPI", None)

    if CONF_LAMBDA in config:
        lambda_ = await cg.process_lambda(
            config[CONF_LAMBDA], [(display.DisplayRef, "it")], return_type=cg.void
        )
        cg.add(var.set_writer(lambda_))
