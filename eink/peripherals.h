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
  unsigned temperature_unit_button_gpio;
  unsigned font_button_gpio;
};

// The Adafruit Feather RP2040 ThinkInk drives its 24-pin panel connector
// directly, so there is no eInk Friend regulator to switch and no enable pin;
// SPI0 is dedicated to the display. Kept here next to the pins it would
// replace, for when the 4.2" panel moves onto that board.
inline constexpr adafruit::EPD::Pins feather_rp2040_thinkink_display = {
    .spi_index = 0,
    .sck_gpio = 22,
    .mosi_gpio = 23,
    .chip_select_gpio = 19,
    .data_command_gpio = 18,
    .reset_gpio = 17,
    .busy_gpio = 16,
    .enable_gpio = adafruit::no_pin,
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

    .sht45_ds3231_scd41_bus = {
        .i2c_index = 1,
        .sda_gpio = 2,
        .scl_gpio = 3,
        .baud_rate_hz = 100 * 1000,
    },

    .ds3231_alarm_gpio = 5,
    .temperature_unit_button_gpio = 6,
    .font_button_gpio = 9,
};
