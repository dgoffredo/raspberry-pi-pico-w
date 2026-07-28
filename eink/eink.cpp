#include <dithered_text.h>
#include <button.h>

#include <adafruit/panels/ThinkInk_266_Grayscale4_MFGN.h>

#include <picoro/coroutine.h>
#include <picoro/event_loop.h>
#include <picoro/gpio.h>
#include <picoro/sleep.h>

#include <pico/async_context_poll.h>
#include <pico/cyw43_arch.h>
// #include <pico/status_led.h>
#include <pico/stdlib.h>
#include <pico/time.h>

#include <tusb.h>

#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <span>

#include <fonts/comic-sans-bold.inc>
#include <fonts/ubuntu-bold.inc>
// #include <fonts/lato-regular.inc>
#include <fonts/lato-light.inc>
#include <fonts/purisa.inc>
#include <fonts/noto-serif-regular.inc>

// constexpr unsigned grayscale[] = {adafruit::EPD_WHITE, adafruit::EPD_LIGHT, adafruit::EPD_DARK, adafruit::EPD_BLACK};
constexpr unsigned mono[] = {adafruit::EPD_WHITE, adafruit::EPD_BLACK};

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
  // {.ttf = font_lato_regular, .size = 38, .marginX = 14, .offsetY = 3, .extraLeading = 0, .roundUpThreshold = 0.6},
  {.ttf = font_noto_serif_regular, .size = 36, .marginX = 18, .offsetY = 0, .extraLeading = 0, .roundUpThreshold = 0.4},
  {.ttf = font_purisa, .size = 32, .marginX = 14, .offsetY = 0, .extraLeading = 0, .roundUpThreshold = 0.45},
  {.ttf = font_ubuntu_bold, .size = 36, .marginX = 22, .offsetY = 6, .extraLeading = 0.25, .roundUpThreshold = 0.6},
};

const FontInfo* font_info = nullptr;
SFT_Font* font = nullptr;

void load_next_font() {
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
}

int co2 = 800;
int temperature = 75;
int hours = 12;
int minutes = 33;
enum Meridiem {AM, PM} meridiem = PM;
int humidity = 56;

// Render the whole readout with a given CO2 value. `lay` selects the tone
// mapping (dither vs crisp rounding + threshold). Templated on the palette so
// the level count is deduced from it.
auto drawReadout(adafruit::ThinkInk_266_Grayscale4_MFGN& eink, const auto& pal, SFT_Font* font, dithered_text::Layout lay, int co2ppm = 1200, int temperature = 75, int hours = 12, int minutes = 45, Meridiem meridiem = PM, int humidity = 58) {
  using dithered_text::appendFixedWidthDigits;

  // Fixed-width digit fields (see dithered_text.h) so a changing reading
  // never shifts the text after it, regardless of font or digit count.
  char co2[32];
  char* p = appendFixedWidthDigits(co2, co2 + sizeof co2, unsigned(co2ppm), 4);
  p += std::snprintf(p, co2 + sizeof co2 - p, " ppm CO₂");

  char temp_and_time[32];
  p = appendFixedWidthDigits(temp_and_time, temp_and_time + sizeof temp_and_time, unsigned(temperature), 2);
  p += std::snprintf(p, temp_and_time + sizeof temp_and_time - p, "°F ");
  p = appendFixedWidthDigits(p, temp_and_time + sizeof temp_and_time, unsigned(hours), 2);
  p += std::snprintf(p, temp_and_time + sizeof temp_and_time - p, ":");
  p = appendFixedWidthDigits(p, temp_and_time + sizeof temp_and_time, unsigned(minutes), 2, /*zeroFill=*/true);
  p += std::snprintf(p, temp_and_time + sizeof temp_and_time - p, " %s", meridiem == AM ? "AM" : "PM");

  char humid[32];
  p = appendFixedWidthDigits(humid, humid + sizeof humid, unsigned(humidity), 2);
  p += std::snprintf(p, humid + sizeof humid - p, "%% Humidity");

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
}

template <typename T>
picoro::Coroutine<T> withLED(picoro::Coroutine<T> inner)
{
    struct Guard {
        Guard() { cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, 1); }
        ~Guard() { cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, 0); }
    } guard;

    co_return co_await inner;
}

picoro::Coroutine<void> monitor_refresh_button(async_context_t* ctx, adafruit::ThinkInk_266_Grayscale4_MFGN& eink) {
  Button button({.ctx = ctx, .gpio_pin = 14});
  for (;;) {
    co_await button;
    std::cout << "You pressed the third button.\n";
    drawReadout(eink, mono, font, dithered_text::Layout{.dither=false}, co2, temperature, hours, minutes, meridiem, humidity);
    co_await withLED(eink.display(true));
    eink.snapshotDisplayed();
    std::cout << "Done refreshing display.\n";
  }
}

picoro::Coroutine<void> monitor_font_button(async_context_t* ctx, adafruit::ThinkInk_266_Grayscale4_MFGN& eink) {
  Button button({.ctx = ctx, .gpio_pin = 15});
  for (;;) {
    co_await button;
    std::cout << "You pressed the other button.\n";
    load_next_font();
    drawReadout(eink, mono, font, dithered_text::Layout{.dither=false}, co2, temperature, hours, minutes, meridiem, humidity);
    co_await withLED(eink.display(true));
    eink.snapshotDisplayed();
    std::cout << "Done refreshing font.\n";
  }
}

picoro::Coroutine<void> monitor_data_button(async_context_t* ctx, adafruit::ThinkInk_266_Grayscale4_MFGN& eink) {
  Button button({.ctx = ctx, .gpio_pin = 18});

  load_next_font();
  co_await withLED(eink.begin(adafruit::THINKINK_MONO));
  drawReadout(eink, mono, font, dithered_text::Layout{.dither=false}, co2, temperature, hours, minutes, meridiem, humidity);
  co_await withLED(eink.display(true));
  eink.snapshotDisplayed();
  for (;;) {
    co_await button;
    std::cout << "You pressed the button.\n";
    // load_next_font();
    // co_await eink.begin(adafruit::THINKINK_GRAYSCALE4);
    // drawReadout(eink, grayscale, font, dithered_text::Layout{.dither = true}, 1200);
    co2 = std::rand() % 10000;
    temperature = std::rand() % 100;
    hours = std::rand() % 12 + 1;
    minutes = std::rand() % 60;
    meridiem = std::rand() % 2 ? PM : AM;
    humidity = std::rand() % 100;
    drawReadout(eink, mono, font, dithered_text::Layout{.dither=false}, co2, temperature, hours, minutes, meridiem, humidity);
    // co_await eink.display(true);
    co_await withLED(eink.displayPartial(true));
    std::cout << "Done refreshing data.\n";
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

  adafruit::ThinkInk_266_Grayscale4_MFGN eink{ctx};
  picoro::run_event_loop(ctx,
    monitor_data_button(ctx, eink),
    monitor_font_button(ctx, eink),
    monitor_refresh_button(ctx, eink));

  sft_freefont(font);
}
