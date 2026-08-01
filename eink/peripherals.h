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

  I2CBus scd41_bus;
  I2CBus sht30_ds3231_bus;

  unsigned ds3231_alarm_gpio;
  unsigned temperature_unit_button_gpio;
  unsigned font_button_gpio;
};

inline constexpr Peripherals peripherals = {
    .display = {
        .spi_index = 1,
        .sck_gpio = 10,
        .mosi_gpio = 11,
        .chip_select_gpio = 6,
        .data_command_gpio = 7,
        .reset_gpio = 8,
        .busy_gpio = 9,
        .enable_gpio = 12,
    },

    .scd41_bus = {
        .i2c_index = 1,
        .sda_gpio = 18,
        .scl_gpio = 19,
        .baud_rate_hz = 100 * 1000,
    },

    .sht30_ds3231_bus = {
        .i2c_index = 0,
        .sda_gpio = 0,
        .scl_gpio = 1,
        .baud_rate_hz = 100 * 1000,
    },

    .ds3231_alarm_gpio = 14,
    .temperature_unit_button_gpio = 15,
    .font_button_gpio = 22,
};
