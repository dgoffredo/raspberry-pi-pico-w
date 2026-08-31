#include <font_select.h>

#include <dithered_text.h>

#include <adafruit/EPD.h>

#include <libschrift/schrift.h>

#include <picoro/sleep.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>

namespace {

constexpr unsigned mono[] = {adafruit::EPD_WHITE, adafruit::EPD_BLACK};

// How long the font-name modal lingers before the new font is committed with a
// full refresh.
constexpr std::chrono::seconds font_preview_linger{3};

// The modal is a fixed size, so that its border lands in the same place for
// every theme instead of shrink-wrapping the name and stranding the previous
// border on the screen.
//
// It therefore has to fit the widest name at its own size, in its own face,
// which is what `show theme sizes` on the console prints. Re-measure after
// adding a theme, renaming one, or changing any `modalSize` in fonts.h -- the
// numbers were already stale once, from back when they suited the 2.66" panel.
// The name is drawn shrink-to-fit inside the box, so an overlong one is
// legible rather than clipped, but the box is the size it is.
constexpr int modal_width = 340;
constexpr int modal_height = 88;
constexpr int modal_padding = 16;

constexpr double modal_font_scale = 1.0;

}  // namespace

// A word in a bordered white box in the middle of the screen, drawn in
// whichever face the display server has loaded -- so the theme modal announces
// a theme in its own numerals, which is the point of it.
//
// `text` is copied, because the message outlives the call that built it.
namespace {

Display::CustomMessage modal_message(const char* text) {
  std::array<char, 32> owned{};
  std::snprintf(owned.data(), owned.size(), "%s", text);

  return [owned](adafruit::EPD& eink, const FontInfo& font_info, SFT_Font* font) {
    dithered_text::Layout layout{
        .marginX = 0,
        .offsetY = 0,
        .extraLeading = 0,
        .dither = false,
        // The face's own default: the modal is the one place that draws a face
        // without a theme around it. See fonts.h.
        .roundUpThreshold = font_info.roundUpThreshold,
    };

    int left = 0, top = 0, right = 0, bottom = 0;
    const auto ink = [&](double size) {
      const dithered_text::TextLine lines[] = {{owned.data(), size}};
      left = eink.width();
      top = eink.height();
      right = 0;
      bottom = 0;
      for (const auto& line : dithered_text::render(font, eink.width(), eink.height(), lines,
                                                    mono, [](int, int, unsigned) {}, layout)) {
        for (const auto& [x, y, width, height] : line.boundingBoxes) {
          left = std::min(left, x);
          top = std::min(top, y);
          right = std::max(right, x + width);
          bottom = std::max(bottom, y + height);
        }
      }
      return left < right && top < bottom;
    };

    const int box_x = (eink.width() - modal_width) / 2;
    const int box_y = (eink.height() - modal_height) / 2;
    eink.fillRect(box_x, box_y, modal_width, modal_height, adafruit::EPD_WHITE);
    eink.drawRect(box_x, box_y, modal_width, modal_height, adafruit::EPD_BLACK);

    // Shrink to fit rather than clip: a word that outgrows the box should come
    // out smaller, not halved. "CARBON DIOXIDE" is why this is here.
    double size = font_info.modalSize * modal_font_scale;
    for (int attempt = 0; attempt < 6; ++attempt) {
      if (!ink(size)) {
        return Display::Refresh::partial;
      }
      const double scale = std::min(double(modal_width - 2 * modal_padding) / (right - left),
                                    double(modal_height - 2 * modal_padding) / (bottom - top));
      if (scale >= 1.0) {
        break;
      }
      size *= scale * 0.99;
    }

    layout.marginX = box_x + (modal_width - (right - left)) / 2 - left;
    layout.offsetY = box_y + (modal_height - (bottom - top)) / 2 - top;

    const dithered_text::TextLine lines[] = {{owned.data(), size}};
    dithered_text::render(font, eink.width(), eink.height(), lines, mono,
                          [&](int x, int y, unsigned color) { eink.drawPixel(x, y, color); },
                          layout);

    return Display::Refresh::partial;
  };
}

}  // namespace

Display::CustomMessage theme_name_message(const Theme& theme) {
  return modal_message(theme.name);
}

Display::CustomMessage emphasis_name_message(Emphasis emphasis) {
  return modal_message(emphasis_label(emphasis));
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
