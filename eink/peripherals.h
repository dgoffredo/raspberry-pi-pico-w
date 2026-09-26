#pragma once

#include <adafruit/EPD.h>

#include <hardware/i2c.h>

struct Peripherals {
  struct I2CBus {
    unsigned i2c_index;
    unsigned sda_gpio;
    unsigned scl_gpio;
    unsigned baud_rate_hz;
  };

  adafruit::EPD::Pins display;

  I2CBus sht45_ds3231_scd41_bus;

  unsigned ds3231_alarm_gpio;
  // TODO unsigned temperature_unit_button_gpio;
  // TODO unsigned font_button_gpio;
  unsigned vbus_sense_gpio;
  unsigned vbat_sense_gpio;
};

inline constexpr Peripherals peripherals = {
    // The Feather RP2040 ThinkInk wires the panel to its own 24-pin connector,
    // and these six GPIOs go nowhere else -- they are not brought out to the
    // headers -- so this is the only pinout the panel can have. SPI0 is
    // dedicated to it, and there is no regulator to switch, hence no enable
    // pin (unlike the eInk Friend breakout, which needs one).
    .display = {
        .spi_index = 0,
        .sck_gpio = 22,
        .mosi_gpio = 23,
        .chip_select_gpio = 19,
        .data_command_gpio = 18,
        .reset_gpio = 17,
        .busy_gpio = 16,
        .enable_gpio = adafruit::no_pin,
    },

    .sht45_ds3231_scd41_bus = {
        .i2c_index = 1,
        .sda_gpio = 2,
        .scl_gpio = 3,
        .baud_rate_hz = 100 * 1000,
    },

    .ds3231_alarm_gpio = 24,
    // TODO .temperature_unit_button_gpio = 6,
    // TODO .font_button_gpio = 9,
    .vbus_sense_gpio = 10,
    .vbat_sense_gpio = 28, // ADC2
};
