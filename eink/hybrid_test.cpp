#include <hybrid_test.h>

#include <dithered_text.h>

#include <adafruit/EPD.h>

#include <picoro/sleep.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdio>

namespace {

constexpr unsigned gray[] = {adafruit::EPD_WHITE, adafruit::EPD_LIGHT, adafruit::EPD_DARK,
                             adafruit::EPD_BLACK};
constexpr unsigned mono[] = {adafruit::EPD_WHITE, adafruit::EPD_BLACK};

constexpr Display::Rect bars{.x = 8, .y = 8, .width = 136, .height = 136};
constexpr Display::Rect label{.x = 156, .y = 4, .width = 132, .height = 28};
constexpr Display::Rect field{.x = 160, .y = 44, .width = 124, .height = 88};

// The thick frame's distance from the field, and its thickness.
constexpr int gap = 4;
constexpr int thickness = 3;

// The number most recently drawn into the frame buffer. One test at a time is
// on the screen, so one of these is enough.
int last_drawn = -1;

// Draw `text` as large as fits in `box`, centered on its ink.
template <std::size_t Levels>
void draw_centered(adafruit::EPD& eink, SFT_Font* font, const char* text,
                   const Display::Rect& box, const unsigned (&colors)[Levels]) {
  dithered_text::Layout layout{.marginX = 0, .offsetY = 0, .extraLeading = 0, .dither = false};
  double size = box.height;
  int left = 0, top = 0, right = 0, bottom = 0;

  // Ink scales nearly linearly with the em size, so the second pass is exact
  // enough, and the third only measures what the second settled on.
  for (int pass = 0; pass < 3; ++pass) {
    const dithered_text::TextLine lines[] = {{text, size}};
    left = eink.width();
    top = eink.height();
    right = bottom = 0;
    for (const auto& line : dithered_text::render(font, eink.width(), eink.height(), lines,
                                                  colors, [](int, int, unsigned) {}, layout)) {
      for (const auto& [x, y, width, height] : line.boundingBoxes) {
        left = std::min(left, x);
        top = std::min(top, y);
        right = std::max(right, x + width);
        bottom = std::max(bottom, y + height);
      }
    }
    if (left >= right || top >= bottom) {
      return;
    }
    if (pass < 2) {
      size *= std::min(double(box.width) / (right - left), double(box.height) / (bottom - top));
    }
  }

  layout.marginX = box.x + (box.width - (right - left)) / 2 - left;
  layout.offsetY = box.y + (box.height - (bottom - top)) / 2 - top;
  const dithered_text::TextLine lines[] = {{text, size}};
  dithered_text::render(font, eink.width(), eink.height(), lines, colors,
                        [&](int x, int y, unsigned color) { eink.drawPixel(x, y, color); },
                        layout);
}

void draw_chrome(adafruit::EPD& eink, SFT_Font* font) {
  eink.fillScreen(adafruit::EPD_WHITE);

  // The screen's own edge: a side that is missing is a RAM window that is off.
  eink.drawRect(0, 0, eink.width(), eink.height(), adafruit::EPD_BLACK);

  for (int i = 0; i < 4; ++i) {
    eink.fillRect(bars.x + i * bars.width / 4, bars.y, bars.width / 4, bars.height, gray[i]);
  }
  eink.drawRect(bars.x, bars.y, bars.width, bars.height, adafruit::EPD_BLACK);

  for (int i = gap + 1; i <= gap + thickness; ++i) {
    eink.drawRect(field.x - i, field.y - i, field.width + 2 * i, field.height + 2 * i,
                  adafruit::EPD_DARK);
  }

  // Antialiased text, whose thin gray edges are the first thing to drift.
  draw_centered(eink, font, "72°F CO₂", label, gray);
}

void draw_count(adafruit::EPD& eink, SFT_Font* font, int n) {
  eink.fillRect(field.x, field.y, field.width, field.height, adafruit::EPD_WHITE);
  if (n > 0) {
    eink.drawRect(field.x, field.y, field.width, field.height, adafruit::EPD_BLACK);
  }
  char text[8];
  std::snprintf(text, sizeof text, "%03d", n);
  draw_centered(eink, font, text,
                {.x = field.x + 8, .y = field.y + 8, .width = field.width - 16,
                 .height = field.height - 16},
                mono);
}

Display::CustomMessage count_message(int n) {
  return [n](adafruit::EPD& eink, const FontInfo&, SFT_Font* font) {
    if (n == 0) {
      eink.setInkMode(adafruit::THINKINK_GRAYSCALE4);
      draw_chrome(eink, font);
    }
    // At zero this is drawn in the grayscale mode, as the readout's first
    // values will be, so that the first partial has something to erase.
    draw_count(eink, font, n);
    last_drawn = n;
    return n == 0 ? Display::Refresh::full : Display::Refresh::partial;
  };
}

}  // namespace

picoro::Coroutine<void> hybrid_test(async_context_t* ctx, picoline::Console& console,
                                    Display& display, int partials) {
  console.printf("hybrid test: %d partial updates, nudge %s\n", partials,
                 partial_nudge() ? "on" : "off");
  last_drawn = -1;

  // Notifying the display server runs it right here, on top of whoever called.
  // Get off of the console's command handler first, for the sake of the stack.
  co_await picoro::sleep_for(ctx, std::chrono::milliseconds(1));

  for (int n = 0; n <= partials; ++n) {
    display.setCustomMessage(count_message(n));
    const unsigned id = display.customMessageID();
    display.notifyOfUpdate();

    // Drawn, and then on the glass: the server marks the panel busy in the
    // same breath as it draws, so there is no gap between the two.
    while (last_drawn != n || display.panelBusy()) {
      co_await picoro::sleep_for(ctx, std::chrono::milliseconds(50));
      if (display.customMessageID() != id) {
        console.printf("hybrid test: interrupted at %d\n", n);
        co_return;
      }
    }

    if (n > 0 && n % 10 == 0) {
      console.printf("hybrid test: %d of %d\n", n, partials);
    }

    // Time to look at the grayscale refresh before anything moves.
    co_await picoro::sleep_for(ctx, std::chrono::milliseconds(n == 0 ? 3000 : 250));
    if (display.customMessageID() != id) {
      console.printf("hybrid test: interrupted at %d\n", n);
      co_return;
    }
  }

  console.printf("hybrid test: done; \"display default\" to resume\n");
}
