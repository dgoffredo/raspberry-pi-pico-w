#include <image.h>

namespace {

// Lightest to darkest, matching the level indices in the image data. Only
// distinct in the panel's grayscale ink mode; in mono, EPD_LIGHT collapses
// onto paper and EPD_DARK onto ink.
constexpr unsigned gray[] = {adafruit::EPD_WHITE, adafruit::EPD_LIGHT,
                             adafruit::EPD_DARK, adafruit::EPD_BLACK};

}  // namespace

void draw_image(adafruit::GFX& eink, const Image2Bit& image, int x, int y) {
  for (int row = 0; row < image.height; ++row) {
    // The panel's weak lines, compensated: a row that will under-drive gets
    // asked for less, so that falling short lands it about right. Looked up
    // once per row rather than per pixel.
    const unsigned lighten = unsigned(weak_lighten(y + row));
    for (int column = 0; column < image.width; ++column) {
      unsigned level = image.level(column, row);
      if (lighten > 0) {
        level = level > lighten ? level - lighten : 0;
      }
      if (level != 0) {
        eink.drawPixel(x + column, y + row, gray[level]);
      }
    }
  }
}

Display::CustomMessage image_message(const Image2Bit& image, Anchor anchor) {
  return [&image, anchor](adafruit::EPD& eink, const FontInfo&, SFT_Font*) {
    // Before any drawing: `drawPixel` encodes the color into the RAM banks as
    // it goes, so the mode has to be right first. See `EPD::setInkMode`.
    eink.setInkMode(adafruit::THINKINK_GRAYSCALE4);
    eink.fillScreen(adafruit::EPD_WHITE);

    // The room left over on each axis, which is what the anchor divides up.
    const int slack_x = eink.width() - image.width;
    const int slack_y = eink.height() - image.height;
    int x = 0;
    int y = 0;
    switch (anchor) {
      case Anchor::top_left:
        break;
      case Anchor::top_right:
        x = slack_x;
        break;
      case Anchor::bottom_left:
        y = slack_y;
        break;
      case Anchor::bottom_right:
        x = slack_x;
        y = slack_y;
        break;
      case Anchor::center:
        x = slack_x / 2;
        y = slack_y / 2;
        break;
    }

    draw_image(eink, image, x, y);
    return Display::Refresh::full;
  };
}
