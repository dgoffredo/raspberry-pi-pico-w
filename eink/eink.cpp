#include <dithered_text.h>

#include <adafruit/fonts/FreeSansBold18pt7b.h>
#include <adafruit/panels/ThinkInk_266_Grayscale4_MFGN.h>

#include <pico/status_led.h>
#include <pico/stdlib.h>
#include <pico/time.h>

#include <tusb.h>

#include <cstdio>
#include <cstdlib>

#include <font-subset.inc>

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

  std::printf("The font takes up %d bytes.\n", int(sizeof font_subset_ttf));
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
        {co2, 38},
        {"75°F 12:34 PM", 38},
        {"58% Humidity", 38},
    };
    lay.marginX = 18;
    lay.offsetY = 0; // 6;
    lay.extraLeading = 0.25; // 0.25;
    eink.clearBuffer();
    dithered_text::render(
        font, eink.width(), eink.height(), lines, pal,
        [&](int x, int y, unsigned color) { eink.drawPixel(x, y, color); }, lay);
  };

  // Crisp rounding for the readout (no dither); threshold tuned by eye.
  // const dithered_text::Layout kReadout{.dither = false, .roundUpThreshold = 0.55};
  const dithered_text::Layout kReadout{.dither = false, .roundUpThreshold = 0.65};

  const unsigned grayscale[] = {adafruit::EPD_WHITE, adafruit::EPD_LIGHT, adafruit::EPD_DARK, adafruit::EPD_BLACK};
  std::printf("Grayscale\n");
  drawReadout(grayscale, 1200, kReadout);
  eink.display();
  sleep_ms(5000);

  // Mono palette: 2 levels (paper + ink). The renderer deduces the level count
  // from the palette length, so 2-bit grayscale dithering stays available simply
  // by passing a 4-entry palette instead.
  const unsigned mono[] = {adafruit::EPD_WHITE, adafruit::EPD_BLACK};

  // Baseline: one full mono refresh, recorded as the differential-update baseline.
  eink.begin(adafruit::THINKINK_MONO);
  std::printf("Baseline full refresh (1200 ppm)\n");
  drawReadout(mono, 1200, kReadout);
  eink.display();
  eink.snapshotDisplayed();

  // Partial-update ONLY the CO2 number, flash-free. Kept 4 digits wide so the
  // "ppm CO₂" suffix doesn't shift.
  for (int i = 0;; ++i) {
    sleep_ms(1000);
    const auto digit = []() { return std::rand() % 10; };
    const int v = digit() + digit()*10 + digit()*100 + digit()*1000;
    std::printf("Partial update: %d ppm\n", v);
    drawReadout(mono, v, kReadout);
    if (i % 10 == 9) {
      eink.display();
      eink.snapshotDisplayed();
    } else {
      eink.displayPartial();
    }
  }

  sft_freefont(font); // unreachable, but keeps the intent clear
}
