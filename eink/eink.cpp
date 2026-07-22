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
  // Milestone 1: mono, so we can do flash-free Mode-2 partial updates of the
  // CO2 number. Grayscale can't do differential refresh cleanly.
  eink.begin(adafruit::THINKINK_MONO);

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

  // Render the whole readout with a given CO2 value. `lay` selects the tone
  // mapping (dither vs crisp rounding + threshold). Templated on the palette so
  // the level count is deduced from it.
  auto drawReadout = [&](const auto& pal, int co2ppm, dithered_text::Layout lay) {
    char co2[32];
    std::snprintf(co2, sizeof co2, "%d ppm CO₂", co2ppm);
    const dithered_text::TextLine lines[] = {
        {co2, 36},
        {"75°F", 36},
        {"58% Humidity", 36},
    };
    lay.marginX = 12;
    lay.offsetY = 6;
    lay.extraLeading = 0.25;
    eink.clearBuffer();
    dithered_text::render(
        font, eink.width(), eink.height(), lines, pal,
        [&](int x, int y, unsigned color) { eink.drawPixel(x, y, color); }, lay);
  };

  // Palettes: the renderer now deduces the number of tone levels from the
  // palette's length. Mono = 2 (paper + ink); the old 4-entry "truncate" hack
  // is kept only for the comparison below.
  const unsigned mono[2] = {adafruit::EPD_WHITE, adafruit::EPD_BLACK};
  /*
  const unsigned trunc4[4] = {adafruit::EPD_WHITE, adafruit::EPD_BLACK,
                              adafruit::EPD_BLACK, adafruit::EPD_BLACK};
  // --- Mono tone-mapping comparison (full refresh each, ~6s to eyeball) ------
  // Same text three ways, so you can judge which mono conversion reads best.
  std::printf("Compare TRUNCATE (old M1: dither-to-4, collapse >0 -> black)\n");
  stdio_flush();
  drawReadout(trunc4, 1200, dithered_text::Layout{.dither = true});
  eink.display();
  sleep_ms(6000);

  std::printf("Compare DITHER (true 1-bit ordered dither)\n");
  stdio_flush();
  drawReadout(mono, 1200, dithered_text::Layout{.dither = true});
  eink.display();
  sleep_ms(6000);

  std::printf("Compare ROUND (crisp threshold 0.5)\n");
  stdio_flush();
  drawReadout(mono, 1200, dithered_text::Layout{.dither = false, .roundThreshold = 0.5});
  eink.display();
  sleep_ms(6000);
  */

  // Settle on crisp rounding for the live readout, and record it as the
  // differential-update baseline.
  const dithered_text::Layout kReadout{.dither = false, .roundThreshold = 0.6};
  std::printf("Baseline (ROUND, 1200 ppm)\n");
  drawReadout(mono, 1200, kReadout);
  eink.display();
  eink.snapshotDisplayed();

  // Partial-update ONLY the CO2 number. Kept 4 digits wide so the "ppm CO₂"
  // suffix doesn't shift (variable width -> tabular layout, still to come).
  // Digits restricted to {0,1,2,5,7} to stay within the embedded font subset.
  const int values[] = {1250, 1275, 1201, 1252, 1200};
  for (int i = 0;; ++i) {
    sleep_ms(4000);
    const int v = values[i % (sizeof values / sizeof values[0])];
    std::printf("Partial update: %d ppm\n", v);
    stdio_flush();
    drawReadout(mono, v, kReadout);
    eink.displayPartial();
  }

  sft_freefont(font); // unreachable, but keeps the intent clear
}
