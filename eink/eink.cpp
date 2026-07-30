#include <button.h>
#include <display.h>
#include <ds3231.h>
#include <font_select.h>

#include <adafruit/panels/ThinkInk_266_Grayscale4_MFGN.h>

#include <picoro/coroutine.h>
#include <picoro/drivers/sensirion/scd4x.h>
#include <picoro/drivers/sensirion/sht3x.h>
#include <picoro/event_loop.h>
#include <picoro/gpio.h>
#include <picoro/sleep.h>

#include <hardware/i2c.h>

#include <pico/async_context_poll.h>
#include <pico/cyw43_arch.h>
// #include <pico/status_led.h>
#include <pico/stdlib.h>
#include <pico/time.h>

#include <tusb.h>

#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <iterator>

picoro::Coroutine<void> monitor_refresh_button(async_context_t* ctx, Display& display) {
  Button button({.ctx = ctx, .gpio_pin = 14});
  for (;;) {
    co_await button;
    std::cout << "You pressed the third button.\n";
    display.requestFullRefresh();
    display.notifyOfUpdate();
  }
}

picoro::Coroutine<void> monitor_font_button(async_context_t* ctx, Display& display) {
  Button button({.ctx = ctx, .gpio_pin = 15});
  for (;;) {
    co_await button;
    const std::size_t current = display.font ? std::size_t(display.font - fonts) : 0;
    display.font = fonts + (current + 1) % std::size(fonts);
    std::printf("font: %s (%d bytes)\n", display.font->name, int(display.font->ttf.size()));

    display.setCustomMessage(font_name_message);
    display.notifyOfUpdate();
    commit_font(ctx, display, display.customMessageID()).detach();
  }
}

picoro::Coroutine<void> monitor_data_button(async_context_t* ctx, Display& display) {
  Button button({.ctx = ctx, .gpio_pin = 18});
  for (;;) {
    co_await button;
    std::cout << "You pressed the button.\n";
    display.co2_ppm = std::rand() % 10000;
    display.temperature.value = std::rand() % 100;
    display.time.hour12 = std::rand() % 12 + 1;
    display.time.minute = std::rand() % 60;
    display.time.meridiem =
        std::rand() % 2 ? Display::Time::Meridiem::PM : Display::Time::Meridiem::AM;
    display.humidity_percent = std::rand() % 100;
    display.notifyOfUpdate();
  }
}

namespace {

Display::Time to_12_hour(const DS3231::Datetime& when) {
  Display::Time result;
  result.minute = std::uint8_t(when.minute);
  result.meridiem = when.hour < 12 ? Display::Time::Meridiem::AM : Display::Time::Meridiem::PM;
  const int hour12 = when.hour % 12;
  result.hour12 = std::uint8_t(hour12 == 0 ? 12 : hour12);
  return result;
}

}  // namespace

picoro::Coroutine<void> monitor_clock(async_context_t* ctx, Display& display) {
  DS3231 rtc({.instance = i2c0});

  // Do this before subscribing to the pin, so that a stale alarm flag isn't
  // holding INT/SQW low when the edge interrupt is armed.
  if (!rtc.configurePerMinuteAlarm()) {
    std::printf("ds3231: cannot configure the per-minute alarm\n");
  }

  Alarm alarm({.ctx = ctx, .gpio_pin = 10});

  for (;;) {
    DS3231::Datetime now;
    if (!rtc.readTime(&now)) {
      std::printf("ds3231: cannot read the time\n");
    } else {
      std::printf("ds3231: %04d-%02d-%02d %02d:%02d:%02d\n", now.year, now.month, now.day,
                  now.hour, now.minute, now.second);
      display.time = to_12_hour(now);
      display.notifyOfUpdate();
    }

    co_await alarm;

    if (!rtc.clearAlarmFlags()) {
      std::printf("ds3231: cannot acknowledge the alarm\n");
    }
  }
}

picoro::Coroutine<void> monitor_sensors(async_context_t* ctx, Display& display) {
  picoro::sensirion::SCD4x scd41{ctx};
  scd41.device.instance = i2c0;

  picoro::sensirion::SHT3x sht30{ctx};
  sht30.device.instance = i2c0;

  // The SCD4x datasheet asks for 1000 ms after power-up before any command.
  co_await picoro::sleep_for(ctx, std::chrono::milliseconds(1100));

  // A reflash doesn't power-cycle the SCD41, so it may still be measuring from
  // the previous run. While it is, it rejects everything but a handful of
  // commands, so stop first. An error here just means it wasn't measuring.
  co_await scd41.stop_periodic_measurement();

  {
    std::uint16_t serial0 = 0, serial1 = 0, serial2 = 0;
    if (const int rc = co_await scd41.get_serial_number(&serial0, &serial1, &serial2)) {
      std::printf("scd41: cannot read serial number: error %d\n", rc);
    } else {
      std::printf("scd41: serial number %04x%04x%04x\n", serial0, serial1, serial2);
    }
  }

  if (const int rc = co_await scd41.start_periodic_measurement()) {
    std::printf("scd41: cannot start periodic measurement: error %d\n", rc);
    co_return;
  }

  for (;;) {
    co_await picoro::sleep_for(ctx, std::chrono::seconds(5));

    bool updated = false;

    bool ready = false;
    if (const int rc = co_await scd41.get_data_ready_flag(&ready)) {
      std::printf("scd41: cannot query data-ready: error %d\n", rc);
    } else if (ready) {
      std::uint16_t co2_ppm = 0;
      std::int32_t temperature_m_deg_c = 0;
      std::int32_t humidity_m_percent = 0;
      if (const int rc = co_await scd41.read_measurement(&co2_ppm, &temperature_m_deg_c,
                                                          &humidity_m_percent)) {
        std::printf("scd41: cannot read measurement: error %d\n", rc);
      } else {
        std::printf("scd41: %hu ppm CO2, %.1f C, %.1f%% RH\n", co2_ppm,
                    temperature_m_deg_c / 1000.0, humidity_m_percent / 1000.0);
        display.co2_ppm = co2_ppm;
        updated = true;
      }
    }

    float celsius = 0;
    float humidity_percent = 0;
    if (const int rc = co_await sht30.measure_single_shot_high_repeatability(&celsius,
                                                                             &humidity_percent)) {
      std::printf("sht30: cannot read measurement: error %d\n", rc);
    } else {
      std::printf("sht30: %.1f C, %.1f%% RH\n", celsius, humidity_percent);
      const float degrees = display.temperature.unit == Display::Temperature::Unit::Fahrenheit
                                ? celsius * 9 / 5 + 32
                                : celsius;
      display.temperature.value = std::uint8_t(std::lround(degrees));
      display.humidity_percent = std::uint8_t(std::lround(humidity_percent));
      updated = true;
    }

    if (updated) {
      display.notifyOfUpdate();
    }
  }
}

int main() {
  stdio_init_all();

  // The SCD41 is the slowest device on this bus: its datasheet caps SCL at
  // 100 kHz.
  constexpr unsigned sda_pin = 12;
  constexpr unsigned scl_pin = 13;
  i2c_init(i2c0, 100 * 1000);
  gpio_set_function(sda_pin, GPIO_FUNC_I2C);
  gpio_set_function(scl_pin, GPIO_FUNC_I2C);
  gpio_pull_up(sda_pin);
  gpio_pull_up(scl_pin);

  // bool success = status_led_init();
  // std::printf("status_led_init result: %d\n", int(success));

  // Wait for the host to attach to the USB terminal (i.e. ttyACM0).
  // Give up after 4 seconds.
  for (int i = 0; i < 4 && !tud_cdc_connected(); ++i) {
    // status_led_set_state(true);
    sleep_ms(500);
    // status_led_set_state(false);
    sleep_ms(500);
  }
  if (tud_cdc_connected()) {
    std::printf("Thanks for coming along.\n");
  }

  async_context_poll_t context = {};
  if (!async_context_poll_init_with_defaults(&context)) {
      std::printf("Failed to initialize async_context_poll_t\n");
      return 1;
  }
  async_context_t *const ctx = &context.core;

  // Do some WiFi chip setup here, just so that we can use the LED
  // immediately. The rest of the setup happens in `coroutine_main`.
  cyw43_arch_set_async_context(ctx);
  // 🇺🇸 🦅
  if (cyw43_arch_init_with_country(CYW43_COUNTRY_USA)) {
      std::printf("failed to initialize WiFi\n");
      return 2;
  }

  adafruit::ThinkInk_266_Grayscale4_MFGN eink{ctx};
  Display display;

  picoro::run_event_loop(ctx,
    display_server(eink, display),
    monitor_clock(ctx, display),
    monitor_sensors(ctx, display),
    monitor_data_button(ctx, display),
    monitor_font_button(ctx, display),
    monitor_refresh_button(ctx, display));
}
