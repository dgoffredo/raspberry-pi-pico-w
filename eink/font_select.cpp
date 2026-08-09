#include <font_select.h>

#include <dithered_text.h>

#include <adafruit/EPD.h>

#include <libschrift/schrift.h>

#include <picoro/sleep.h>

#include <algorithm>
#include <chrono>

namespace {

constexpr unsigned mono[] = {adafruit::EPD_WHITE, adafruit::EPD_BLACK};

// How long the font-name modal lingers before the new font is committed with a
// full refresh.
constexpr std::chrono::seconds font_preview_linger{3};

// The modal is a fixed size, so that its border lands in the same place for
// every font instead of shrink-wrapping the name and stranding the previous
// border on the screen.
//
// It therefore has to fit the widest name at its own size, measured as the ink
// each name actually lays down at the scale below:
//
//     Comic Sans   size 46   248 x 39
//     Lato Light   size 50   211 x 48   <- tallest
//     Noto Serif   size 48   232 x 39
//     Purisa       size 42   128 x 40
//     Ubuntu Bold  size 48   277 x 40   <- widest
//
// So 277 x 48 of ink, plus about 20 px of padding on every side. Re-measure
// after changing any name, any `size` in fonts.h, or `modal_font_scale`: the
// numbers above are for a 400x300 panel and were already stale once, from back
// when the sizes suited the 2.66" one.
constexpr int modal_width = 320;
constexpr int modal_height = 88;

constexpr double modal_font_scale = 1.0;

}  // namespace

Display::Refresh font_name_message(adafruit::GFX& eink, const FontInfo& font_info,
                                   SFT_Font* font) {
  const dithered_text::TextLine lines[] = {{font_info.name, font_info.size * modal_font_scale}};
  dithered_text::Layout layout{
      .marginX = 0,
      .offsetY = 0,
      .extraLeading = 0,
      .dither = false,
      .roundUpThreshold = font_info.roundUpThreshold,
  };

  const auto measure = [&](const dithered_text::Layout& lay) {
    return dithered_text::render(font, eink.width(), eink.height(), lines, mono,
                                 [](int, int, unsigned) {}, lay);
  };

  const int box_x = (eink.width() - modal_width) / 2;
  const int box_y = (eink.height() - modal_height) / 2;
  eink.fillRect(box_x, box_y, modal_width, modal_height, adafruit::EPD_WHITE);
  eink.drawRect(box_x, box_y, modal_width, modal_height, adafruit::EPD_BLACK);

  int left = eink.width(), top = eink.height(), right = 0, bottom = 0;
  for (const auto& line : measure(layout)) {
    for (const auto& [x, y, width, height] : line.boundingBoxes) {
      left = std::min(left, x);
      top = std::min(top, y);
      right = std::max(right, x + width);
      bottom = std::max(bottom, y + height);
    }
  }
  if (left >= right || top >= bottom) {
    return Display::Refresh::partial;
  }

  layout.marginX = box_x + (modal_width - (right - left)) / 2 - left;
  layout.offsetY = box_y + (modal_height - (bottom - top)) / 2 - top;

  dithered_text::render(font, eink.width(), eink.height(), lines, mono,
                        [&](int x, int y, unsigned color) { eink.drawPixel(x, y, color); },
                        layout);

  return Display::Refresh::partial;
}

picoro::Coroutine<void> commit_font(async_context_t* ctx, picoline::Console& console,
                                    SettingsStore& store, const Timezone& timezone,
                                    Display& display, unsigned id) {
  co_await picoro::sleep_for(ctx, font_preview_linger);
  if (display.customMessageID() == id) {
    display.clearCustomMessage();
    display.notifyOfUpdate();
    save_settings(console, store, timezone, display);
  }
}
