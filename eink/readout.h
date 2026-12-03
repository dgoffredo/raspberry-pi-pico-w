#pragma once

// The sensor readout: one measurement as the hero, the other three in a footer
// strip, an icon and a header above. Which one is the hero is a runtime
// setting (`Display::emphasis`); what it looks like is another
// (`Display::theme`).
//
// The screen is drawn in two layers, because only some of it changes:
//
//   CHROME  the icon, the header label or date, the two rules, the footer's
//           separators, and the low battery warning if there is one.
//           Four-level grayscale, laid down with a full refresh, redrawn only
//           when it actually changes -- theme, emphasis, date, rotation, the
//           warning, or the periodic flush.
//
//   FIELDS  the hero value with its unit, and the three footer values. Strictly
//           black and white, redrawn every time the data changes and committed
//           with a differential update, which leaves the grayscale chrome
//           physically undriven and therefore intact.
//
// That split is what `photo_clock` already does with a picture and a clock; see
// display.cpp for why it is safe, and `draw_chrome` below for the one rule it
// imposes.

#include <display.h>
#include <theme.h>

#include <adafruit/GFX.h>

#include <libschrift/schrift.h>

// One set of sensor values, plus the date. A plain aggregate rather than the
// `Display` itself, so that measuring against a synthetic worst-case reading
// costs a struct copy instead of cloning the display server's state.
struct SensorReading {
  Display::Time time;
  short co2_ppm;
  Display::Temperature temperature;
  std::uint8_t humidity_percent;
  Display::Date date;
};

// The current values, as a SensorReading.
SensorReading sensor_reading_of(const Display& display);

// Everything about the layout that depends on the theme and the emphasis, and
// on nothing else -- in particular, not on the data.
//
// That independence is the whole design. Every size here is fitted to a FIELD
// TEMPLATE (each digit slot at the face's widest digit), never to the value
// being shown, so `1187` and `415` occupy the same box and `10:47 PM` does not
// resize itself at ten o'clock. It also means this is worth computing once,
// when the chrome is drawn, and reusing for every update until the chrome is
// drawn again -- which matters, because fitting rasterizes glyphs.
struct ReadoutFit {
  double heroSize;
  double unitSize;
  double footerSize;
  double footerUnitSize;

  // The rectangles a differential update is allowed to touch. The hero field
  // includes its unit slot, so the unit does not move when the value narrows.
  Display::Rect hero;
  Display::Rect footer[3];

  // The clock face's gutter, or zero width when the icon is one of the three
  // that never move. A live clock has to be repainted every minute, so unlike
  // the other icons it cannot be chrome.
  Display::Rect clock;

  // Where the footer's unit sits relative to its cell's field, and where the
  // hero's value and unit go, in panel coordinates. `heroFieldWidth`
  // is the template's ink -- the field -- which is what the value is aligned
  // against and what the unit is placed after.
  int heroLeft;
  int heroFieldWidth;
  int heroMiddleY;
  int unitLeft;
  int unitBottom;

  bool valid;
};

// Compute the fit. `numerals` and `labels` are the theme's two faces, already
// loaded; they may be the same pointer.
ReadoutFit readout_fit(SFT_Font* numerals, SFT_Font* labels, const Theme& theme,
                       Emphasis emphasis, Display::Temperature::Unit unit);

// The header's em size: the largest that fits the 292px slot, capped by
// `Theme::labelCap`.
//
// Deliberately NOT part of `ReadoutFit`, and for a reason worth stating. The
// fit is everything the partial-update rectangles depend on, which is why it
// may depend on the theme and the emphasis and nothing else. The header is
// chrome: it is inside no rectangle, it is redrawn only when the whole chrome
// is, and so it is free to depend on what it actually says.
//
// For three of the four emphases the string is a literal and this is constant.
// For the clock it is TODAY'S date -- so the header is the size "SUNDAY, AUG
// 31" needs, not the size "WEDNESDAY, SEP 30" would need. That is worth about
// a fifth of its height on a short day, and it costs a size that changes at
// midnight, on the full refresh that redraws the date anyway.
double readout_header_size(SFT_Font* labels, const Theme& theme, Emphasis emphasis,
                           const Display::Date& date);

// The layer that seldom changes. Sets the panel's ink mode itself -- grayscale
// unless `grayscale` is false, which exists so the two can be compared on the
// glass.
//
// ONE RULE, and it is not optional: every rectangle in the `ReadoutFit` for
// this theme and emphasis must come out of this as pure paper. Bank 1 is not a brightness bit in the panel's grayscale
// mode (EPD_LIGHT sets it, EPD_DARK clears it), so a non-white pixel inside a
// field rectangle gives the next differential update a baseline that describes
// nothing, and it will transition wrongly. Paper is the one level both ink
// modes encode identically.
void draw_chrome(adafruit::EPD& eink, SFT_Font* labels, const Theme& theme, Emphasis emphasis,
                 const Display::Date& date, bool grayscale, bool low_battery = false);

// The layer that changes. Clears each rectangle in `fit` to paper and redraws
// it. The caller must have put the panel into its mono ink mode.
void draw_fields(adafruit::GFX& eink, SFT_Font* numerals, SFT_Font* labels, const Theme& theme,
                 Emphasis emphasis, const ReadoutFit& fit, const SensorReading& data);

// How far, in pixels, any field's ink spills outside the rectangle declared
// for it. Zero is the promise this design makes: the rectangles come from a
// synthetic worst-case reading, so no real one should ever exceed them, and a
// field that does is one a differential update will leave half-erased on the
// glass. Meant for a console check across every theme, emphasis and reading --
// the device's version of the host sketchbook's stability assertion.
int readout_overflow(SFT_Font* numerals, SFT_Font* labels, const Theme& theme,
                     Emphasis emphasis, const ReadoutFit& fit, const SensorReading& data);

// The longest date any theme may have to set, and whether it fits the header.
// The header is drawn at the same cap height and tracking as the other three
// labels, so the date's format has to be one whose WORST case fits -- else the
// header would change size in December. Spelled out, "WEDNESDAY, SEPTEMBER 30"
// does not: 344px in Plex against a 292px slot. Abbreviating the month brings
// the worst case to 277px. `troubleshoot`-style callers use this to check that
// a newly added face has not broken it.
struct DateFitReport {
  int widest;    // pixels the longest date needs, at the fitted size
  int available; // pixels the header slot has
  double size;   // the em size the header settled on
  int cap;       // and the cap height that comes to, which is the legible bit
  char example[32];
};
DateFitReport readout_widest_date(SFT_Font* labels, const Theme& theme);
