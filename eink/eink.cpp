#include <dithered_text.h>

#include <adafruit/fonts/FreeSansBold18pt7b.h>
#include <adafruit/panels/ThinkInk_266_Grayscale4_MFGN.h>

#include <pico/stdlib.h>
#include <pico/time.h>

#include <tusb.h>

#include <cstdio>

#include <font-subset.inc>

int main() {
  stdio_init_all();

  // Wait for the host to attach to the USB terminal (i.e. ttyACM0).
  // Give up after 10 seconds.
  for (int i = 0; i < 10 && !tud_cdc_connected(); ++i) {
    sleep_ms(1000);
  }
  if (tud_cdc_connected()) {
    std::printf("Thanks for coming along.\n");
  }

  adafruit::ThinkInk_266_Grayscale4_MFGN eink;
  // std::printf("%s:%d\n", __FILE__, __LINE__); stdio_flush();
  // eink.begin(/*adafruit::THINKINK_MONO*/);
  eink.begin(adafruit::THINKINK_GRAYSCALE4);

  /*
  // std::printf("%s:%d\n", __FILE__, __LINE__); stdio_flush();
  eink.clearBuffer();
  // std::printf("%s:%d\n", __FILE__, __LINE__); stdio_flush();
  eink.setFont(&adafruit::FreeSansBold18pt7b);
  // std::printf("%s:%d\n", __FILE__, __LINE__); stdio_flush();
  // For a custom (GFXfont) font the cursor marks the text baseline, and
  // glyphs extend upward from it. Start below the font's ascent so the
  // whole line stays on-screen.
  eink.setCursor(2, 36);
  // std::printf("%s:%d\n", __FILE__, __LINE__); stdio_flush();
  eink.setTextColor(adafruit::EPD_BLACK);
  // std::printf("%s:%d\n", __FILE__, __LINE__); stdio_flush();
  eink.print(
    "Hello, world!\n"
    "This is an eink display!\n"
    "    :D");
  // std::printf("%s:%d\n", __FILE__, __LINE__); stdio_flush();
  eink.display();
  // std::printf("%s:%d\n", __FILE__, __LINE__); stdio_flush();

  std::printf("Sleep!\n");
  sleep_ms(3000);
  */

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

    SFT_Font* font = sft_loadmem(font_subset_ttf, sizeof font_subset_ttf);
    if (font == nullptr) {
        std::printf("truetype: failed to load embedded font\n");
        for (;;) {
          std::printf(".");
          sleep_ms(100);
        }
    }

    const dithered_text::TextLine lines[] = {
        {"1200 ppm CO₂", 36},
        {"75°F", 36},
        {"58% Humidity", 36},
    };

    // from light to dark
    const unsigned palette[dithered_text::kLevels] = {
      adafruit::EPD_WHITE, adafruit::EPD_LIGHT, adafruit::EPD_DARK, adafruit::EPD_BLACK
    };

    std::printf("Fancy font!\n");
    eink.clearBuffer();

    const auto lineStats =
      dithered_text::render(
          font, eink.width(), eink.height(),
          lines,
          palette,
          [&](int x, int y, unsigned color) { eink.drawPixel(x, y, color); },
          dithered_text::Layout{
            .marginX = 12,
            .offsetY = 6,
            .extraLeading = 0.25,
          });

    for (const auto& [baselineY, boundingBoxes] : lineStats) {
      eink.drawFastHLine(0, baselineY, eink.width(), adafruit::EPD_BLACK);
      for (const auto [x, y, width, height] : boundingBoxes) {
        eink.drawRect(x - 1, y - 1, width + 2, height + 2, adafruit::EPD_BLACK);
      }
    }

    eink.display();
    sft_freefont(font);

    std::printf("Grayscale!\n");
    eink.clearBuffer();
    for (int i = 0; i < 4; ++i) {
      eink.fillRect(i * eink.width() / 4, 0, eink.width() / 4, eink.height(), palette[i]);
    }
    eink.display();

  for (;;) {
    std::printf(".");
    sleep_ms(100);
  }
}
