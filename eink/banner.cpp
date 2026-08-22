#include <banner.h>

#include <dithered_text.h>

#include <adafruit/EPD.h>

#include <algorithm>

namespace {

// The four levels of the panel's grayscale ink mode, lightest first: paper,
// two intermediate grays, ink. Two bits per pixel, spread across the two RAM
// banks -- see `ThinkInk_420_Grayscale4_MFGN::begin`. The banner is the one
// thing on screen and sits there for a long time, so it is worth the flushing
// grayscale refresh to get antialiased edges instead of a staircase.
constexpr unsigned gray[] = {adafruit::EPD_WHITE, adafruit::EPD_LIGHT,
                             adafruit::EPD_DARK, adafruit::EPD_BLACK};

constexpr char banner_text[] = "Plug me in!";

// The banner is scaled up until its ink touches this fraction of the screen on
// whichever axis runs out first, leaving the rest as margin. For a line this
// long on a 296x152 panel it is always the width that binds; the height limit
// only matters if the text is ever shortened.
constexpr double banner_width_fraction = 0.86;
constexpr double banner_height_fraction = 0.70;

// Size at which the text is first measured. A glyph's ink box scales very
// nearly linearly with the em size, so one measurement here predicts the size
// whose ink fills the target box, and a second measurement at that size gives
// the exact box to center. Any starting value works; one near the answer keeps
// the prediction in its most linear range.
constexpr double reference_size = 40.0;

// Coverage rounds to the nearest of the four levels. `FontInfo::roundUpThreshold`
// is deliberately not used here: it is tuned below 0.5 to bolden mono text,
// which is a fix for having no level between paper and ink. With four levels
// the partially covered pixels have somewhere to go, so nearest is honest.
constexpr double banner_round_up_threshold = 0.5;

// The union of every glyph's ink box: what is actually marked on the panel,
// which is what wants centering. It is narrower than the text's advance width
// (no trailing side bearing) and shorter than the em box (no room reserved for
// ascenders and descenders the string does not use), so centering on it puts
// the visible marks in the middle rather than the typographic box.
struct InkBox {
  int left, top, right, bottom;

  bool empty() const { return left >= right || top >= bottom; }
  int width() const { return right - left; }
  int height() const { return bottom - top; }
};

// Lay the banner out at `size` without drawing it. `render` records each
// glyph's box before it clips pixels to the canvas, so this measures correctly
// even at a size that would overflow the screen.
InkBox measure(SFT_Font* font, adafruit::GFX& eink, double size,
               const dithered_text::Layout& layout) {
  const dithered_text::TextLine lines[] = {{banner_text, size}};

  InkBox box{eink.width(), eink.height(), 0, 0};
  for (const auto& line : dithered_text::render(font, eink.width(), eink.height(), lines,
                                                gray, [](int, int, unsigned) {}, layout)) {
    for (const auto& [x, y, width, height] : line.boundingBoxes) {
      box.left = std::min(box.left, x);
      box.top = std::min(box.top, y);
      box.right = std::max(box.right, x + width);
      box.bottom = std::max(box.bottom, y + height);
    }
  }
  return box;
}

}  // namespace

Display::Refresh banner_message(adafruit::EPD& eink, const FontInfo&, SFT_Font* font) {
  // Before anything is drawn: `drawPixel` encodes a color into the RAM banks
  // as it goes, so pixels drawn in mono would stay mono whatever happened
  // afterwards. Nothing reaches the panel here -- the mode picks the init
  // sequence and waveform that the refresh will send.
  eink.setInkMode(adafruit::THINKINK_GRAYSCALE4);

  eink.fillScreen(adafruit::EPD_WHITE);

  dithered_text::Layout layout{
      .marginX = 0,
      .offsetY = 0,
      .extraLeading = 0,
      .dither = false,
      .roundUpThreshold = banner_round_up_threshold,
  };

  const InkBox reference = measure(font, eink, reference_size, layout);
  if (reference.empty()) {
    return Display::Refresh::full;  // no glyphs; leave the screen blank
  }

  const double size =
      reference_size * std::min(eink.width() * banner_width_fraction / reference.width(),
                                eink.height() * banner_height_fraction / reference.height());

  const InkBox box = measure(font, eink, size, layout);
  if (box.empty()) {
    return Display::Refresh::full;
  }

  // Shift the layout so the measured ink lands centered.
  layout.marginX = (eink.width() - box.width()) / 2 - box.left;
  layout.offsetY = (eink.height() - box.height()) / 2 - box.top;

  const dithered_text::TextLine lines[] = {{banner_text, size}};
  dithered_text::render(font, eink.width(), eink.height(), lines, gray,
                        [&](int x, int y, unsigned color) { eink.drawPixel(x, y, color); },
                        layout);

  return Display::Refresh::full;
}

Display::Refresh blank_message(adafruit::EPD& eink, const FontInfo&, SFT_Font*) {
  eink.fillScreen(adafruit::EPD_WHITE);
  return Display::Refresh::full;
}
