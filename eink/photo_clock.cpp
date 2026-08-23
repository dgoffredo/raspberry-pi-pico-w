#include <photo_clock.h>

#include <dithered_text.h>
#include <image.h>
#include <images.h>

#include <algorithm>
#include <cstdio>

namespace {

// The time is mono, not grayscale: a windowed partial update is a differential
// black/white waveform, so anything it will have to maintain has to be black
// or white to begin with.
constexpr unsigned mono[] = {adafruit::EPD_WHITE, adafruit::EPD_BLACK};

// Inset from the clock's box on all sides, keeping the text off both the
// picture's ink and the panel edge.
constexpr int box_margin = 8;

// How much of the column's own box the time's ink fills, along the baseline
// and across it. The cross-axis figure is what makes it look deliberate rather
// than merely fitted; the along-axis one leaves room at the ends.
constexpr double along_fraction = 0.95;
constexpr double across_fraction = 0.80;

constexpr double reference_size = 40.0;

struct InkBox {
  int left, top, right, bottom;

  bool empty() const { return left >= right || top >= bottom; }
  int width() const { return right - left; }
  int height() const { return bottom - top; }
};

// Text space, in which the time is laid out as if it were horizontal: `u` runs
// along the baseline and `v` down the glyphs. `place` below is what turns it.
InkBox measure(SFT_Font* font, int u_extent, int v_extent, const char* text, double size,
               const dithered_text::Layout& layout) {
  const dithered_text::TextLine lines[] = {{text, size}};

  InkBox box{u_extent, v_extent, 0, 0};
  for (const auto& line : dithered_text::render(font, u_extent, v_extent, lines, mono,
                                                [](int, int, unsigned) {}, layout)) {
    for (const auto& [u, v, width, height] : line.boundingBoxes) {
      box.left = std::min(box.left, u);
      box.top = std::min(box.top, v);
      box.right = std::max(box.right, u + width);
      box.bottom = std::max(box.bottom, v + height);
    }
  }
  return box;
}

void format_time(char* out, std::size_t size, const Display::Time& time) {
  using dithered_text::appendFixedWidthDigits;

  // Fixed-width digit slots, as in the readout: the hour's tens place reserves
  // its width and draws nothing at 1:31, so nothing shifts at 10:00 -- and a
  // partial update that redraws this box every minute never has to wonder
  // whether the layout moved.
  char* p = appendFixedWidthDigits(out, out + size, time.hour12, 2);
  p += std::snprintf(p, out + size - p, ":");
  p = appendFixedWidthDigits(p, out + size, time.minute, 2, /*zeroFill=*/true);
  std::snprintf(p, out + size - p, " %s",
                time.meridiem == Display::Time::Meridiem::AM ? "AM" : "PM");
}

// The box the field needs at `size`, whatever the clock says.
//
// Both hour digits drawn, and both meridiems, unioned: the digit slots are all
// one width by construction, but "AM" and "PM" are not, so a field measured
// against only one of them clips the other. That cost two pixels off the M.
InkBox measure_field(SFT_Font* font, int u_extent, int v_extent, double size,
                     const dithered_text::Layout& layout) {
  InkBox box{u_extent, v_extent, 0, 0};
  for (const auto meridiem : {Display::Time::Meridiem::AM, Display::Time::Meridiem::PM}) {
    char text[16];
    format_time(text, sizeof text, {.hour12 = 10, .minute = 88, .meridiem = meridiem});
    const InkBox one = measure(font, u_extent, v_extent, text, size, layout);
    box.left = std::min(box.left, one.left);
    box.top = std::min(box.top, one.top);
    box.right = std::max(box.right, one.right);
    box.bottom = std::max(box.bottom, one.bottom);
  }
  return box;
}

}  // namespace

ClockFace right_column_clock_face(const adafruit::GFX& eink) {
  // Kermit's picture is 300 wide; the other two fill the panel but keep their
  // ink to the left of column 300 (the Awesome Face stops at 297, the
  // Derposaurus at 256). So the same column serves all three.
  return {{300, 0, eink.width() - 300, eink.height()}, Reading::bottom_up};
}

ClockFace ceiling_cat_clock_face(const adafruit::GFX& eink) {
  // The white band the fade leaves above the hole. The picture's own dither
  // starts at row 68, so this stops short of it: the box has to be paper for a
  // differential update to have a baseline that describes it.
  return {{0, 0, eink.width(), 64}, Reading::upright};
}

void draw_time(adafruit::GFX& eink, const FontInfo& font_info, SFT_Font* font,
               const Display::Time& time, const ClockFace& face) {
  const bool turned = face.reading == Reading::bottom_up;

  // Text space is (u, v): u along the baseline, v down the glyphs. Upright,
  // that is just (x, y); turned, the box's height is what the baseline runs
  // along and its width is what the glyphs are tall.
  const int u_extent = (turned ? face.box.height : face.box.width) - 2 * box_margin;
  const int v_extent = (turned ? face.box.width : face.box.height) - 2 * box_margin;
  if (u_extent <= 0 || v_extent <= 0) {
    return;
  }

  // Everything about the layout -- the size, and where the pen starts -- comes
  // from the widest the field can ever be, never from the time being drawn.
  // Measure the real string instead and the field walks: the ink of "1:31" is
  // narrower than "10:31", so centering on it would shift the text at ten
  // o'clock and rescale it into the bargain. The fixed-width digit slots make
  // every pen position identical, so one measurement serves every time -- and
  // that is also what would let a partial update redraw just the minutes.
  dithered_text::Layout layout{
      .marginX = 0,
      .offsetY = 0,
      .extraLeading = 0,
      .dither = false,
      .roundUpThreshold = font_info.roundUpThreshold,
  };

  const InkBox reference = measure_field(font, u_extent, v_extent, reference_size, layout);
  if (reference.empty()) {
    return;
  }

  const double size =
      reference_size * std::min(u_extent * along_fraction / reference.width(),
                                v_extent * across_fraction / reference.height());

  const InkBox box = measure_field(font, u_extent, v_extent, size, layout);
  if (box.empty()) {
    return;
  }

  layout.marginX = (u_extent - box.width()) / 2 - box.left;
  layout.offsetY = (v_extent - box.height()) / 2 - box.top;

  char text[16];
  format_time(text, sizeof text, time);
  const dithered_text::TextLine lines[] = {{text, size}};

  if (turned) {
    // A quarter turn counter-clockwise, so that reading along the baseline
    // walks up the panel and the glyph tops face the picture. Turn the box
    // clockwise to put the picture above the time and it comes out upright.
    //
    //   u (along the baseline) -> up the panel, from the bottom edge
    //   v (down the glyphs)    -> across the box, away from the picture
    const int origin_x = face.box.x + box_margin;
    const int origin_y = face.box.y + face.box.height - 1 - box_margin;
    dithered_text::render(font, u_extent, v_extent, lines, mono,
                          [&](int u, int v, unsigned color) {
                            eink.drawPixel(origin_x + v, origin_y - u, color);
                          },
                          layout);
  } else {
    const int origin_x = face.box.x + box_margin;
    const int origin_y = face.box.y + box_margin;
    dithered_text::render(font, u_extent, v_extent, lines, mono,
                          [&](int u, int v, unsigned color) {
                            eink.drawPixel(origin_x + u, origin_y + v, color);
                          },
                          layout);
  }
}

Display::CustomMessage photo_clock_message(const Display& display, const Image2Bit& image,
                                           Anchor anchor, ClockFaceFor face) {
  return [&display, &image, anchor, face](adafruit::EPD& eink, const FontInfo& font_info,
                                          SFT_Font* font) {
    // Grayscale, for the picture's sake; the time is black and white within it.
    eink.setInkMode(adafruit::THINKINK_GRAYSCALE4);
    eink.fillScreen(adafruit::EPD_WHITE);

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
    draw_time(eink, font_info, font, display.time, face(eink));

    return Display::Refresh::full;
  };
}

Display::PartialUpdate time_update(const Display::Time& time, ClockFaceFor face) {
  return [time, face](adafruit::EPD& eink, const FontInfo& font_info, SFT_Font* font) {
    // The panel is already in mono ink mode; the box is white paper with black
    // text, which is all a differential waveform can carry.
    const ClockFace where = face(eink);
    eink.fillRect(where.box.x, where.box.y, where.box.width, where.box.height,
                  adafruit::EPD_WHITE);
    draw_time(eink, font_info, font, time, where);
    return where.box;
  };
}
