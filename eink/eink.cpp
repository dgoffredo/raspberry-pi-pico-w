#include <dithered_text.h>

#include <adafruit/panels/ThinkInk_266_Grayscale4_MFGN.h>

#include <picoro/coroutine.h>
#include <picoro/event_loop.h>
#include <picoro/gpio.h>
#include <picoro/sleep.h>

#include <pico/async_context_poll.h>
#include <pico/status_led.h>
#include <pico/stdlib.h>
#include <pico/time.h>

#include <tusb.h>

#include <chrono>
#include <coroutine>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <span>

#include <fonts/comic-sans-bold.inc>
#include <fonts/ubuntu-bold.inc>
#include <fonts/lato-regular.inc>
#include <fonts/lato-light.inc>
#include <fonts/purisa.inc>
#include <fonts/noto-serif-regular.inc>


  const unsigned grayscale[] = {adafruit::EPD_WHITE, adafruit::EPD_LIGHT, adafruit::EPD_DARK, adafruit::EPD_BLACK};
  const unsigned mono[] = {adafruit::EPD_WHITE, adafruit::EPD_BLACK};

  struct FontInfo {
    std::span<const unsigned char> ttf;
    float size;
    int marginX;
    int offsetY;
    float extraLeading;
    float roundUpThreshold;
  };

  const FontInfo fonts[] = {
    {.ttf = font_comic_sans_bold, .size = 36, .marginX = 12, .offsetY = 0, .extraLeading = 0, .roundUpThreshold = 0.5},
    {.ttf = font_lato_light, .size = 38, .marginX = 14, .offsetY = 3, .extraLeading = 0, .roundUpThreshold = 0.45},
    {.ttf = font_lato_regular, .size = 38, .marginX = 14, .offsetY = 3, .extraLeading = 0, .roundUpThreshold = 0.6},
    {.ttf = font_noto_serif_regular, .size = 36, .marginX = 18, .offsetY = 0, .extraLeading = 0, .roundUpThreshold = 0.4},
    {.ttf = font_purisa, .size = 32, .marginX = 18, .offsetY = 0, .extraLeading = 0, .roundUpThreshold = 0.35},
    {.ttf = font_ubuntu_bold, .size = 36, .marginX = 12, .offsetY = 6, .extraLeading = 0.25, .roundUpThreshold = 0.6},
  };

  const FontInfo* font_info = nullptr;
  SFT_Font* font = nullptr;

  const auto load_next_font = []() {
    if (font) {
      sft_freefont(font);
    }
    font_info = font_info ? fonts + (std::distance(fonts, font_info) + 1) % std::size(fonts) : fonts;
    std::printf("The font takes up %d bytes.\n", int(font_info->ttf.size()));
    font = sft_loadmem(font_info->ttf.data(), font_info->ttf.size());
    if (font == nullptr) {
      std::printf("truetype: failed to load embedded font\n");
      for (;;) {
        std::printf("!");
        sleep_ms(100);
      }
    }
  };

  // Render the whole readout with a given CO2 value. `lay` selects the tone
  // mapping (dither vs crisp rounding + threshold). Templated on the palette so
  // the level count is deduced from it.
  auto drawReadout = [](adafruit::ThinkInk_266_Grayscale4_MFGN& eink, const auto& pal, SFT_Font* font, dithered_text::Layout lay, int co2ppm = 1200, int temperature = 75, int hours = 12, int minutes = 45, int humidity = 58) {
    char co2[32];
    std::snprintf(co2, sizeof co2, "%d ppm CO₂", co2ppm);
    char temp_and_time[32];
    std::snprintf(temp_and_time, sizeof temp_and_time, "%d°F %d:%d PM", temperature, hours, minutes);
    char humid[32];
    std::snprintf(humid, sizeof humid, "%d%% Humidity", humidity);

    const dithered_text::TextLine lines[] = {
        {co2, font_info->size},
        {temp_and_time, font_info->size},
        {humid, font_info->size},
    };
    lay.marginX = font_info->marginX;
    lay.offsetY = font_info->offsetY;
    lay.extraLeading = font_info->extraLeading;
    lay.roundUpThreshold = font_info->roundUpThreshold;
    eink.clearBuffer();
    return dithered_text::render(
        font, eink.width(), eink.height(), lines, pal,
        [&](int x, int y, unsigned color) { eink.drawPixel(x, y, color); }, lay);
  };

picoro::Coroutine<void> monitor_button(async_context_t* ctx) {
  class Button : public picoro::GPIOSubscriber {
  public:
      const unsigned gpio;
      absolute_time_t previous;
      enum { up, down } state;
      std::coroutine_handle<> continuation;

      explicit Button(unsigned gpio)
      : gpio(gpio), previous(nil_time), state(up) {}

      Result handle_events(std::span<const picoro::GPIOEvent> events) override {
        for (const auto& [when, mask] : events) {
          // std::cout << when << ' ' << mask << '\n';
          const int millis = absolute_time_diff_us(previous, when) / 1000;
          if (is_nil_time(previous) || millis > 50) {
            // Assuming button connects GPIO to ground.
            if (state == up && (mask & GPIO_IRQ_EDGE_FALL)) {
              state = down;
            } else if (state == down && (mask & GPIO_IRQ_EDGE_RISE)) {
              state = up;
              // Consider this a button press.
              if (auto coro = continuation) {
                continuation = std::coroutine_handle<>();
                coro.resume();
              }
            }
          }
          previous = when;
        }
        return keep_me;
      }

      bool await_ready() {
        return false;
      }
      void await_suspend(std::coroutine_handle<> then) {
        continuation = then;
      }
      void await_resume() {
      }
  } button{18};

  gpio_set_function(button.gpio, GPIO_FUNC_SIO);
  gpio_set_dir(button.gpio, GPIO_IN);
  gpio_pull_up(button.gpio);

  picoro::gpio_subscribe(ctx, button.gpio, button);

  // Constructed here, rather than as a global, so a real `async_context_t*`
  // exists by the time the panel's coroutines need one.
  adafruit::ThinkInk_266_Grayscale4_MFGN eink(ctx);

  load_next_font();
  co_await eink.begin(adafruit::THINKINK_MONO);
  int co2 = 1200;
  drawReadout(eink, mono, font, dithered_text::Layout{.dither = false}, co2);
  co_await eink.display(true);
  eink.snapshotDisplayed();
  for (;; co2 += 7) {
    co_await button;
    std::cout << "You pressed the button.\n";
    load_next_font();
    // co_await eink.begin(adafruit::THINKINK_GRAYSCALE4);
    // drawReadout(eink, grayscale, font, dithered_text::Layout{.dither = true}, 1200);
    drawReadout(eink, mono, font, dithered_text::Layout{.dither = false}, co2);
    // co_await eink.display(true);
    co_await eink.displayPartial(true);
    // eink.snapshotDisplayed();

    // co_await eink.begin(adafruit::THINKINK_MONO);
    /*
    for (int co2 : {1234, 42, 0}) {
      co_await picoro::sleep_for(ctx, std::chrono::seconds(1));
      drawReadout(eink, mono, font, dithered_text::Layout{.dither = false}, co2);
      co_await eink.displayPartial(true);
    }
    */
  }
}

int main() {
  stdio_init_all();

  bool success = status_led_init();
  std::printf("status_led_init result: %d\n", int(success));

  // Wait for the host to attach to the USB terminal (i.e. ttyACM0).
  // Give up after 4 seconds.
  for (int i = 0; i < 4 && !tud_cdc_connected(); ++i) {
    status_led_set_state(true);
    sleep_ms(500);
    status_led_set_state(false);
    sleep_ms(500);
  }
  if (tud_cdc_connected()) {
    std::printf("Thanks for coming along.\n");
  }

  /*
  load_next_font();

  eink.begin(adafruit::THINKINK_MONO);
  drawReadout(mono, font, dithered_text::Layout{.dither = false}, 1200);
  eink.display(true);
  eink.snapshotDisplayed();

  eink.begin(adafruit::THINKINK_GRAYSCALE4);
  std::printf("Grayscale\n");
  const auto lineStats = drawReadout(grayscale, font, dithered_text::Layout{.dither = true}, 1200);
  for (const auto& [baselineY, boundingBoxes] : lineStats) {
    eink.drawFastHLine(0, baselineY, eink.width(), adafruit::EPD_LIGHT);
    for (const auto [x, y, width, height] : boundingBoxes) {
      eink.drawRect(x, y, width, height, adafruit::EPD_LIGHT);
    }
  }
  eink.display();
  sleep_ms(5000);
  */

  // Mono palette: 2 levels (paper + ink). The renderer deduces the level count
  // from the palette length, so 2-bit grayscale dithering stays available simply
  // by passing a 4-entry palette instead.
  /*

  // Baseline: one full mono refresh, recorded as the differential-update baseline.
  eink.begin(adafruit::THINKINK_MONO);
  std::printf("Baseline full refresh (1200 ppm)\n");
  drawReadout(mono, font, kReadout, 1200);
  eink.display(true);
  eink.snapshotDisplayed();

  for (int i = 1;; ++i) {
    const int threshold = (i * 5) % 100;
    const dithered_text::Layout layout{.dither = false};
    sleep_ms(1000);
    // (const auto& pal, dithered_text::Layout lay, int co2ppm, int temperature, int hours, int minutes, int humidity)
    // drawReadout(mono, kReadout, 1000 + rand() % 4000, 10 + std::rand() % 90, 10 + std::rand() % 50, 10 + std::rand() % 50, 10 + std::rand() % 90);
    drawReadout(mono, font, layout, 1000 + rand() % 4000, threshold, 10 + std::rand() % 50, 10 + std::rand() % 50, threshold);
    if (threshold == 0) {
      std::printf("Full update\n");
      eink.display(true);
      eink.snapshotDisplayed();
    } else {
      std::printf("Partial update\n");
      eink.displayPartial(true);
    }
  }
  */

  async_context_poll_t context = {};
  if (!async_context_poll_init_with_defaults(&context)) {
      std::printf("Failed to initialize async_context_poll_t\n");
      return -2;
  }
  async_context_t *const ctx = &context.core;
  picoro::run_event_loop(ctx, monitor_button(ctx));

  sft_freefont(font);
}
