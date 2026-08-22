#pragma once

#include <display.h>
#include <image.h>

#include <adafruit/EPD.h>

// A picture with the time set into a blank part of it.
//
// Two of these exist. Kermit sits in the bottom left of the panel with the time
// reading up the empty column beside him -- turn the box a quarter turn
// clockwise, so that he is above the time, and it reads normally. Ceiling Cat
// fills the panel, with the time across the white band its fade leaves at the
// top.
//
// In both, the time is drawn in black on white with no gray levels of its own,
// inside a fixed rectangle clear of the picture's ink. That is what lets a mono
// partial update keep it ticking without disturbing the grayscale around it: a
// differential waveform can only carry pixels that are already one level or the
// other, and it needs a baseline that describes them.

// Which way the time reads within its box.
enum class Reading {
  upright,    // left to right, for a band above or below the picture
  bottom_up,  // baseline running up the panel, for a column beside it
};

// Where the time goes and which way it faces. Taken as a function of the panel
// rather than a constant, so the layout follows the screen's size.
struct ClockFace {
  Display::Rect box;
  Reading reading;
};

using ClockFaceFor = ClockFace (*)(const adafruit::GFX& eink);

ClockFace kermit_clock_face(const adafruit::GFX& eink);
ClockFace ceiling_cat_clock_face(const adafruit::GFX& eink);

// Draw just the time into `face`, in black on white. Split out so that a
// partial update can redraw the box on its own.
void draw_time(adafruit::GFX& eink, const FontInfo& font_info, SFT_Font* font,
               const Display::Time& time, const ClockFace& face);

// The whole screen: clear it, draw `image` at `anchor` in four-level grayscale,
// and set the time into the face. Committed with a full refresh.
//
// `display` is borrowed for the clock: the message reads the time when it
// draws, so whatever the display server has at that moment is what appears.
Display::CustomMessage photo_clock_message(const Display& display, const Image2Bit& image,
                                           Anchor anchor, ClockFaceFor face);

// Redraw only the time, for a partial update: clears its box and draws `time`
// there, leaving the rest of the screen -- the grayscale picture included --
// untouched.
Display::PartialUpdate time_update(const Display::Time& time, ClockFaceFor face);
