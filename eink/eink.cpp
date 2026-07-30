#include <button.h>
#include <display.h>

#include <adafruit/panels/ThinkInk_266_Grayscale4_MFGN.h>

#include <picoro/coroutine.h>
#include <picoro/event_loop.h>
#include <picoro/gpio.h>

#include <pico/async_context_poll.h>
#include <pico/cyw43_arch.h>
// #include <pico/status_led.h>
#include <pico/stdlib.h>
#include <pico/time.h>

#include <tusb.h>

#include <cstddef>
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
    std::cout << "You pressed the other button.\n";
    const std::size_t current = display.font ? std::size_t(display.font - fonts) : 0;
    display.font = fonts + (current + 1) % std::size(fonts);
    std::printf("The font takes up %d bytes.\n", int(display.font->ttf.size()));
    display.notifyOfUpdate();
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

int main() {
  stdio_init_all();

  // TODO:
  // - i2c0 SDA GP12
  // - i2c0 SCL GP13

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
    monitor_data_button(ctx, display),
    monitor_font_button(ctx, display),
    monitor_refresh_button(ctx, display));
}
