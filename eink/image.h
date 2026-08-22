#pragma once

#include <display.h>
#include <image2bit.h>

#include <adafruit/EPD.h>

// Where to put a picture on a screen bigger than it is.
enum class Anchor { top_left, top_right, bottom_left, bottom_right, center };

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
