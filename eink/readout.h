#pragma once

// The sensor readout, in two layers, because only some of it changes:
//
//   CHROME  the mark, the label or date, and the rules. Four-level grayscale,
//           unless `Display::mono_chrome`. Put down by a full refresh, and
//           redrawn only when it changes.
//
//   FIELDS  the values and their units, and the clock's face. Strictly black
//           and white, and redrawn by a partial update, which leaves the
//           grayscale around them alone.
//
// `Layout::Lines` is the exception: it has no chrome, and `draw_lines` draws
// the whole of it in black and white.

#include <display.h>
#include <theme.h>

#include <adafruit/EPD.h>
#include <adafruit/GFX.h>

#include <libschrift/schrift.h>

// What the readout shows.
struct SensorReading {
  Display::Time time;
  short co2_ppm;
  Display::Temperature temperature;
  std::uint8_t humidity_percent;
  Display::Date date;
};

SensorReading sensor_reading_of(const Display& display);

// Where one value goes.
//
// Everything here comes from the widest reading there could be, never from the
// current one. So nothing moves when a digit changes, and whatever a partial
// update has to erase is inside of `box`.
struct ValueSlot {
  Emphasis what;
  Display::Rect box;
  double size;
  double unitSize;
  int left;      // the left edge of the value's ink, at its widest
  int middle;    // the vertical middle of the value's ink, at its tallest
  int unitLeft;
  // Where to keep the middle of the colon in a 24-hour time that is the large
  // value. Zero for any other, which goes by `left`.
  int colon;
};

struct ReadoutFit {
  Emphasis emphasis;
  ValueSlot slots[kEmphasisCount];  // the large one first
};

// Depends only on the arguments, so it is good until the chrome is redrawn.
// `numerals` and `labels` are the theme's faces, and may be the same pointer.
ReadoutFit readout_fit(SFT_Font* numerals, SFT_Font* labels, const Theme& theme,
                       Emphasis emphasis, Display::Time::Format time_format);

// Leave this many more pixels above and below the large value, at its expense.
// For finding out by looking whether the screen is crowded. Takes effect with
// the next full refresh.
void set_hero_inset(int pixels);
int hero_inset();

// Expects a blank screen, and draws in whichever ink mode that is in. Draws
// nothing inside of any field.
void draw_chrome(adafruit::EPD& eink, SFT_Font* labels, const Theme& theme,
                 Emphasis emphasis, const Display::Date& date);

// Clears each field and draws its value.
void draw_fields(adafruit::GFX& eink, SFT_Font* numerals, SFT_Font* labels, const Theme& theme,
                 const ReadoutFit& fit, const SensorReading& data);

// All of `Layout::Lines`. Expects a blank screen.
void draw_lines(adafruit::GFX& eink, SFT_Font* font, const FontInfo& font_info,
                const SensorReading& data);
