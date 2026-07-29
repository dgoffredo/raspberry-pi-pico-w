#include "ds3231_pico/ds3231/ds3231.h"

#include <pico/stdlib.h>
#include <pico/time.h>
#include <pico/util/datetime.h>

#include <hardware/i2c.h>

#include <tusb.h>

#include <cstdio>

int main() {
  stdio_init_all();

  for (int i = 0; i < 4 && !tud_cdc_connected(); ++i) {
    // status_led_set_state(true);
    sleep_ms(500);
    // status_led_set_state(false);
    sleep_ms(500);
  }
  if (tud_cdc_connected()) {
    std::printf("Thanks for coming along.\n");
  }

  const unsigned clock_hz = 400 * 1000;
  i2c_init(i2c0, clock_hz);
  gpio_set_function(16, GPIO_FUNC_I2C);
  gpio_set_function(17, GPIO_FUNC_I2C);
  gpio_pull_up(16);
  gpio_pull_up(17);

  ds3231 rtcDevice{i2c0, 0x68};

  // Init time
  datetime_t t = {
    .year  = 2023,
    .month = 10,
    .day   = 31,
    .dotw  = 2,
    .hour  = 18,
    .min   = 38,
    .sec   = 00
  };

  char datetime_buf[256];
  char *datetime_str = &datetime_buf[0];

  // sleep_ms(250);
  // Set ds3231 time
  // TODO: no: rtcDevice.setTime(&t);


  for (;;) {
    rtcDevice.readTime(&t);
    datetime_to_str(datetime_str, sizeof(datetime_buf), &t);
    printf("%s\n", datetime_str);
    sleep_ms(2000);
  }
}
