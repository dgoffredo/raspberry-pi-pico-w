#include <adafruit/fonts/FreeSansBold24pt7b.h>

#include <adafruit/panels/ThinkInk_266_Grayscale4_MFGN.h>

#include <pico/stdlib.h>
#include <pico/time.h>

#include <tusb.h>

#include <cstdio>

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
  eink.begin(/*THINKINK_MONO*/);
  // std::printf("%s:%d\n", __FILE__, __LINE__); stdio_flush();
  eink.clearBuffer();
  // std::printf("%s:%d\n", __FILE__, __LINE__); stdio_flush();
  eink.setFont(&adafruit::FreeSansBold24pt7b);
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

  /*
  std::printf("Rectangle!\n");
  eink.clearBuffer();
  eink.fillRect(eink.width() / 2, 0, eink.width() / 2, eink.height(), adafruit::EPD_BLACK);
  eink.display();
  */

  std::printf("Sleep! again\n");
  sleep_ms(3000);

  std::printf("Peens!\n");
  eink.clearBuffer();
  eink.setCursor(2, 36);
  eink.setTextColor(adafruit::EPD_BLACK);
  eink.print("peens PEENS peens PEENS peens PEENS peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens peens");
  eink.display();

  for (;;) {
    std::printf(".");
    sleep_ms(100);
  }
}
