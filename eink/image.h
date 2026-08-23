#pragma once

#include <display.h>
#include <image2bit.h>

#include <adafruit/EPD.h>

// Where to put a picture on a screen bigger than it is.
enum class Anchor { top_left, top_right, bottom_left, bottom_right, center };

// One gate line on this panel is under-driven: it does not finish its
// transition toward paper, so it settles holding ink it should have released
// and reads as a dark rule across the picture. Nothing in the waveform fixes
// it -- see the panel's own history -- but the picture can be drawn to suit:
// ask that row for less ink and let the shortfall land it near the intended
// tone.
//
// `row` is in panel coordinates and `lighten` is how many levels to give back,
// so 1 turns that row's ink into dark, dark into light, light into paper.
//
// There is room for several, because the weakness is not confined to one line:
// a resistive gate bleeds into its neighbour, so the row below the worst one
// wants a lighter touch of the same treatment. Entries with `row` below zero
// are unused.
struct WeakRow {
  int row = -1;
  int lighten = 0;
};

inline constexpr int kMaxWeakRows = 4;
inline WeakRow weak_rows[kMaxWeakRows];

// How many levels to give back on panel row `y`; zero for an ordinary row.
inline int weak_lighten(int y) {
  for (const WeakRow& weak : weak_rows) {
    if (weak.row == y) {
      return weak.lighten;
    }
  }
  return 0;
}

// Draw `image` with its top left corner at (x, y).
//
// Pixels at level 0 are skipped rather than painted white, so whatever is
// already in the frame buffer shows through -- the caller is expected to have
// cleared it to paper. The other three levels are drawn in the panel's
// grayscale colors, which only mean anything if it is in its grayscale ink
// mode; `image_message` below takes care of that.
void draw_image(adafruit::GFX& eink, const Image2Bit& image, int x, int y);

// A `Display::CustomMessage` that clears the screen and shows `image` alone on
// it, anchored in a corner, in four-level grayscale with a full refresh.
//
// `image` is borrowed, not copied: it has to outlive the message, which the
// generated pictures in images.h do trivially.
Display::CustomMessage image_message(const Image2Bit& image,
                                     Anchor anchor = Anchor::bottom_left);
