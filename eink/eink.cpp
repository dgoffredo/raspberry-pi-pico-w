#include <dithered_text.h>

#include <adafruit/panels/ThinkInk_266_Grayscale4_MFGN.h>

#include <pico/status_led.h>
#include <pico/stdlib.h>
#include <pico/time.h>

#include <tusb.h>

#include <cstdio>
#include <cstdlib>

#include <fonts/comic-sans-bold.inc>
#include <fonts/ubuntu-bold.inc>
#include <fonts/lato-regular.inc>
#include <fonts/lato-light.inc>
#include <fonts/purisa.inc>
#include <fonts/noto-serif-regular.inc>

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

  adafruit::ThinkInk_266_Grayscale4_MFGN eink;
  // Mono: flash-free Mode-2 partial updates of the live number.
  eink.begin(adafruit::THINKINK_GRAYSCALE4);

  /*
  std::printf("Rectangle!\n");
  eink.clearBuffer();
  eink.fillRect(eink.width() / 2, 0, eink.width() / 2, eink.height(), adafruit::EPD_BLACK);
  eink.display();

  std::printf("Sleep! again\n");
  sleep_ms(3000);
  */

  /*
  std::printf("Peens!\n");
  eink.clearBuffer();
  eink.setFont(&adafruit::FreeSansBold18pt7b);
  eink.setCursor(0, 46);
  eink.setTextColor(adafruit::EPD_BLACK);
  eink.print(
    " CO2 1200 ppm\n"
    " 76 degrees F\n"
    " 58% humidity");
  eink.display();
  */

  std::printf("The font takes up %d bytes.\n", int(sizeof font_comic_sans_bold));
  SFT_Font* font = sft_loadmem(font_comic_sans_bold, sizeof font_comic_sans_bold);
  if (font == nullptr) {
    std::printf("truetype: failed to load embedded font\n");
    for (;;) {
      std::printf(".");
      sleep_ms(100);
    }
  }

  // Render the whole readout with a given CO2 value. `lay` selects the tone
  // mapping (dither vs crisp rounding + threshold). Templated on the palette so
  // the level count is deduced from it.
  auto drawReadout = [&](const auto& pal, dithered_text::Layout lay, int co2ppm = 1200, int temperature = 75, int hours = 12, int minutes = 45, int humidity = 58) {
    char co2[32];
    std::snprintf(co2, sizeof co2, "%d ppm CO₂", co2ppm);
    char temp_and_time[32];
    std::snprintf(temp_and_time, sizeof temp_and_time, "%d°F %d:%d PM", temperature, hours, minutes);
    char humid[32];
    std::snprintf(humid, sizeof humid, "%d%% Humidity", humidity);

    // Font notes:
    //
    // /usr/share/fonts/truetype/msttcorefonts/Comic_Sans_MS_Bold.ttf
    // size = 36
    // marginX = 12
    // offsetY = 0
    // extraLeading = 0
    // roundUpThreshold = 0.5
    //
    // /usr/share/fonts/truetype/ubuntu/Ubuntu-B.ttf
    // size = 36
    // marginX = 12
    // offsetY = 6
    // extraLeading = 0.25
    // roundUpThreshold = 0.6
    //
    // /usr/share/fonts/truetype/lato/Lato-Light.ttf
    // size = 38
    // marginX = 14
    // offsetY = 3
    // extraLeading = 0
    // roundUpThreshold = 0.45
    //
    // /usr/share/fonts/truetype/lato/Lato-Regular.ttf
    // size = 38
    // marginX = 14
    // offsetY = 3
    // extraLeading = 0
    // roundUpThreshold = 0.6
    //
    // /usr/share/fonts/truetype/noto/NotoSerif-Regular.ttf
    // size = 36
    // marginX = 14
    // offsetY = 0
    // extraLeading = 0
    // roundUpThreshold = 0.4

    // /usr/share/fonts/truetype/tlwg/Purisa.ttf
    // size = 32
    // marginX = 18
    // offsetY = 0
    // extraLeading = 0
    // roundUpThreshold = 0.35
    //

    const dithered_text::TextLine lines[] = {
        {co2, 36},
        {temp_and_time, 36},
        {humid, 36},
    };
    lay.marginX = 12;
    lay.offsetY = 0;
    lay.extraLeading = 0.0;
    eink.clearBuffer();
    return dithered_text::render(
        font, eink.width(), eink.height(), lines, pal,
        [&](int x, int y, unsigned color) { eink.drawPixel(x, y, color); }, lay);
  };

  // Crisp rounding for the readout (no dither); threshold tuned by eye.
  const dithered_text::Layout kReadout{.dither = false, .roundUpThreshold = 0.5};

  /*
  const unsigned grayscale[] = {adafruit::EPD_WHITE, adafruit::EPD_LIGHT, adafruit::EPD_DARK, adafruit::EPD_BLACK};
  std::printf("Grayscale\n");
  const auto lineStats = drawReadout(grayscale, kReadout, 1200);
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
  const unsigned mono[] = {adafruit::EPD_WHITE, adafruit::EPD_BLACK};

  // Baseline: one full mono refresh, recorded as the differential-update baseline.
  eink.begin(adafruit::THINKINK_MONO);
  std::printf("Baseline full refresh (1200 ppm)\n");
  drawReadout(mono, kReadout, 1200);
  eink.display(true);
  eink.snapshotDisplayed();

  for (int i = 1;; ++i) {
    const int threshold = (i * 5) % 100;
    const dithered_text::Layout layout{.dither = false, .roundUpThreshold = threshold / 100.0};
    sleep_ms(1000);
    // (const auto& pal, dithered_text::Layout lay, int co2ppm, int temperature, int hours, int minutes, int humidity)
    // drawReadout(mono, kReadout, 1000 + rand() % 4000, 10 + std::rand() % 90, 10 + std::rand() % 50, 10 + std::rand() % 50, 10 + std::rand() % 90);
    drawReadout(mono, layout, 1000 + rand() % 4000, threshold, 10 + std::rand() % 50, 10 + std::rand() % 50, threshold);
    if (threshold == 0) {
      std::printf("Full update\n");
      eink.display(true);
      eink.snapshotDisplayed();
    } else {
      std::printf("Partial update\n");
      eink.displayPartial(true);
    }
  }

  sft_freefont(font); // unreachable, but keeps the intent clear
}
