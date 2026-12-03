#include <readout.h>

#include <dithered_text.h>
#include <image.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {

using dithered_text::appendFixedWidthDigits;

constexpr unsigned mono[] = {adafruit::EPD_WHITE, adafruit::EPD_BLACK};

// Two tones for the chrome: full ink for the rules the eye should follow, and
// the panel's dark gray for the header label, which is subordinate to the
// value under it. In mono both collapse onto black, which is what makes the
// mono comparison an honest one rather than a different design.
constexpr unsigned chrome_ink[] = {adafruit::EPD_WHITE, adafruit::EPD_BLACK};

// All four levels, and every one of them earns its place.
//
// `render` deduces its tone depth from the palette's LENGTH, so a two-entry
// palette is a one-bit rendering that happens to be painted gray -- no
// antialiasing at all, just a hard threshold. That is what this used to be,
// and on glass the header looked ragged. The hero gets away with the same
// treatment only because at ninety pixels tall a one-pixel step is invisible.
//
// Ending at EPD_BLACK rather than EPD_DARK is the other half. Spending the
// whole ramp on antialiasing buys two intermediate tones instead of one, and
// the deemphasis does not need the ink to be gray: the hero is four times the
// header's height, which carries the hierarchy on its own. Gray only made the
// header harder to read -- and the panel renders EPD_DARK less evenly than
// full ink, so it lost twice.
//
// The rules and the separators stay at EPD_DARK. They are structure rather
// than content, and they should sit behind the words.
constexpr unsigned chrome_dark[] = {adafruit::EPD_WHITE, adafruit::EPD_LIGHT,
                                    adafruit::EPD_DARK, adafruit::EPD_BLACK};

// ------------------------------------------------------------------ geometry
//
// Panel coordinates, 400x300. Every number here came off the host sketchbook
// (.scratch/layouts, `heroBandImpl`), which is what rendered the panel this
// was chosen from.

constexpr int kPanelWidth = 400;
constexpr int kPanelHeight = 300;

constexpr int kMarginX = 16;
constexpr int kRightEdge = kPanelWidth - kMarginX; // 384

constexpr int kIconX = kMarginX;
constexpr int kIconY = 12;
constexpr int kIconSize = 60; // a floor, not a preference -- see images.h
// Tight, because every pixel here is a pixel the header cannot have and the
// header is the thing that was hardest to read.
constexpr int kIconGap = 10;
constexpr int kHeaderTextX = kIconX + kIconSize + kIconGap; // 92
constexpr int kHeaderSlot = kRightEdge - kHeaderTextX;      // 292

constexpr int kHeaderRuleY = 74;

constexpr int kHeroX = kMarginX;
constexpr int kHeroY = 82;
constexpr int kHeroWidth = kRightEdge - kMarginX; // 368

// Not raiseable. This is the em size the fit starts from, so it is also what
// decides the largest glyph libschrift has to rasterize -- and the cost is
// quadratic. The raster arena in schrift.c is 14,336 cells and the worst glyph
// at 138 is 13,716 of them, so there is room for about three more pixels.
// Anything beyond that is a bigger arena, in .bss, out of the heap.
constexpr int kHeroHeight = 138;

// Everything below the hero is pulled up off the panel's weak gate line, which
// on this display is rows 265-266 and used to fall through the middle of the
// footer's digits. It cannot be compensated there -- the row fails to reach
// paper, and mono has nothing lighter to give it -- so the only fix is to put
// no glyphs on it. The slack came from the gaps around the rules and from the
// footer cell's own padding, not from the hero, which had none to give.
//
// It leaves an unusually deep bottom margin. That space is below the weak
// line, so there is nothing that could be put there anyway.
constexpr int kFooterRuleY = 230;
constexpr int kFooterY = 234;
constexpr int kFooterHeight = 32;
constexpr int kFooterPitch = 128;
constexpr int kFooterCellWidth = 112;

// The low battery warning, centered in that bottom margin: clear of the weak
// line above it and of the panel's edge below.
constexpr int kWarningMiddleY = 283;
constexpr int kWarningCap = 15;
constexpr int kWarningGap = 8;
constexpr int kBatteryWidth = 28;
constexpr int kBatteryHeight = 15;
constexpr int kBatteryNub = 3;

// Between the hero's field and its unit, and between the unit slot's own two
// candidates. The unit is placed off the FIELD, never off the value's ink:
// anchoring "ppm" to the ink of 415 is what walks it left at four digits.
constexpr int kUnitGap = 14;
constexpr int kUnitSlack = 16;

// Slack on a proportional field, where the value's pen positions depend on
// which digits it holds and so the all-one-digit union is a close bound rather
// than an exact one. Two pixels covers every face measured; the cost is two
// pixels of the hero's width.
constexpr int kProportionalPad = 2;

// The footer's unit, relative to its value. Small enough to buy the value real
// height back -- the cell is width-saturated, so every pixel the unit does not
// take is a pixel the number can have -- and large enough that "ppm" is still
// a word rather than a smudge.
constexpr double kFooterUnitScale = 0.62;
constexpr int kFooterUnitGap = 5;

constexpr double kPi = 3.14159265358979323846;

// ------------------------------------------------------------------ text
//
// `dithered_text::render` lays out from a top-left origin and reports where
// every glyph landed. Everything below is the measure-then-place idiom that
// turns that into alignment, the same one `photo_clock.cpp` uses.

struct Ink {
  int left = 1 << 30, top = 1 << 30, right = -(1 << 30), bottom = -(1 << 30);
  double baseline = 0;

  bool empty() const { return left >= right || top >= bottom; }
  int width() const { return right - left; }
  int height() const { return bottom - top; }
};

dithered_text::Layout layout_for(const Theme& theme, bool tabular) {
  return {.marginX = 0,
          .offsetY = 0,
          .extraLeading = 0,
          .dither = false,
          .roundUpThreshold = theme.threshold,
          .tabularDigits = tabular};
}

// Where the ink of `text` would land, without laying any of it down.
//
// Measuring by rendering into a no-op sink is the obvious implementation and
// it is the one that ran the device out of memory: at the size a hero numeral
// wants, libschrift's cell buffer for a single glyph is over a hundred
// kilobytes, and `readout_fit` measures some hundreds of times.
Ink measure(SFT_Font* font, const char* text, double size, dithered_text::Layout layout) {
  layout.measureOnly = true;
  const dithered_text::TextLine lines[] = {{text, size}};
  Ink ink;
  for (const auto& line : dithered_text::render(font, kPanelWidth, kPanelHeight, lines, mono,
                                                [](int, int, unsigned) {}, layout)) {
    ink.baseline = line.baselineY;
    for (const auto& [x, y, w, h] : line.boundingBoxes) {
      ink.left = std::min(ink.left, x);
      ink.top = std::min(ink.top, y);
      ink.right = std::max(ink.right, x + w);
      ink.bottom = std::max(ink.bottom, y + h);
    }
  }
  return ink;
}

// The advance of one codepoint, without rasterizing it. Used by the
// letterspaced header, which walks characters rather than handing the whole
// string to one render() call.
double advance_of(SFT_Font* font, SFT_UChar codepoint, double size) {
  SFT sft{};
  sft.font = font;
  sft.xScale = size;
  sft.yScale = size;
  sft.flags = SFT_DOWNWARD_Y;

  SFT_Glyph gid;
  SFT_GMetrics gm{};
  if (sft_lookup(&sft, codepoint, &gid) < 0 || gid == 0 || sft_gmetrics(&sft, gid, &gm) < 0) {
    return 0;
  }
  return gm.advanceWidth;
}

// Em size that gives this face a capital of `cap_px`.
//
// Measured, not read from OS/2.sCapHeight, which is absent from every
// msttcorefonts face. Purisa's capitals are 0.78 of its em and Ubuntu's are
// 0.69, so "the same size" in two faces is two different-looking labels.
double size_for_cap(SFT_Font* font, double cap_px, const dithered_text::Layout& layout) {
  constexpr double reference = 100.0;
  const Ink probe = measure(font, "H", reference, layout);
  if (probe.empty()) {
    return cap_px;
  }
  return cap_px * reference / probe.height();
}

// `text` with every digit slot replaced by `widest`: the field, rather than
// whatever the field happens to be holding. Walks codepoints, because the
// blank-digit slot is three bytes and the degree sign is two.
void field_template(const char* text, char widest, char* out, std::size_t size) {
  char* p = out;
  const char* const end = out + size - 1;
  for (const char* in = text; *in != '\0' && p < end;) {
    const char* const start = in;
    const SFT_UChar cp = dithered_text::detail::nextCodepoint(in);
    if (cp == dithered_text::kBlankDigit || (cp >= U'0' && cp <= U'9')) {
      *p++ = widest;
    } else {
      // Copy the original bytes back out, which is cheaper than re-encoding
      // and cannot get the encoding wrong.
      const std::size_t bytes = std::size_t(in - start);
      if (p + bytes > end) {
        break;
      }
      std::memcpy(p, start, bytes);
      p += bytes;
    }
  }
  *p = '\0';
}

// The FIELD: the union, over all ten digits, of the ink of `text` with every
// digit slot set to that digit.
//
// The widest digit alone is not enough, and the shortfall is not theoretical:
// digits differ in their left side bearing as well as their width, so a '1'
// where the template had an '8' can start a pixel or three further left. Left
// un-covered, that is a column of the old value the next differential update
// never erases -- a ghost stripe down the side of the number.
//
// The union is exact for a tabular face, because a uniform advance makes each
// slot's pen position independent of which digit fills it: slot k's ink in a
// mixed value is identical to its ink in the all-that-digit template. A
// proportional face (Purisa) gets the same union plus `kProportionalPad`,
// since there the pen positions do move.
Ink field_ink(SFT_Font* font, const char* text, double size,
              const dithered_text::Layout& layout) {
  Ink total;
  for (char digit = '0'; digit <= '9'; ++digit) {
    char tmpl[24];
    field_template(text, digit, tmpl, sizeof tmpl);
    const Ink one = measure(font, tmpl, size, layout);
    if (one.empty()) {
      continue;
    }
    total.left = std::min(total.left, one.left);
    total.top = std::min(total.top, one.top);
    total.right = std::max(total.right, one.right);
    total.bottom = std::max(total.bottom, one.bottom);
    total.baseline = one.baseline;
  }
  if (!layout.tabularDigits && !total.empty()) {
    total.left -= kProportionalPad;
    total.right += kProportionalPad;
  }
  return total;
}

// Draw one line with its layout origin at (origin_x, origin_y). Alignment is
// the caller's business, because the hero aligns on two different things at
// once: vertically on the FIELD, so the value does not bob as its ink changes
// height, and horizontally on the field too -- except in a proportional theme,
// where the value is right-aligned inside the field so that the unit after it
// still does not move.
template <std::size_t Levels>
void draw_at(adafruit::GFX& eink, SFT_Font* font, const char* text, double size,
             const unsigned (&palette)[Levels], int origin_x, int origin_y,
             dithered_text::Layout layout) {
  layout.marginX = origin_x;
  layout.offsetY = origin_y;
  const dithered_text::TextLine lines[] = {{text, size}};
  dithered_text::render(font, eink.width(), eink.height(), lines, palette,
                        [&](int px, int py, unsigned color) { eink.drawPixel(px, py, color); },
                        layout);
}

// Where a value's layout origin has to be for its ink to sit inside `field`
// the way the design says. `field` is the template's ink and `value` is this
// reading's; in a tabular theme they are the same width and this is just the
// field's own origin.
int value_origin_x(int field_left_on_panel, const Ink& field, const Ink& value, bool tabular) {
  if (tabular) {
    return field_left_on_panel - field.left;
  }
  // Right-aligned: the field is still the widest digit repeated, and only the
  // space between the digits is given back -- so whatever follows the value
  // stays where the field says it is.
  return field_left_on_panel + field.width() - value.right;
}

int value_origin_y(int middle_y, const Ink& field) {
  return middle_y - field.top - field.height() / 2;
}

// The total advance of a letterspaced run, which is what has to fit the slot.
double tracked_width(SFT_Font* font, const char* text, double size, double extra) {
  double total = 0;
  for (const char* p = text; *p != '\0';) {
    total += advance_of(font, dithered_text::detail::nextCodepoint(p), size) + extra;
  }
  return total;
}

// A letterspaced header. `dithered_text::render` cannot letterspace, so this
// walks codepoints and puts each on a shared baseline -- one shared baseline
// and not one shared ink top, or a comma would ride up to meet the capitals.
template <std::size_t Levels>
void draw_tracked(adafruit::GFX& eink, SFT_Font* font, const char* text, double size,
                  const unsigned (&palette)[Levels], int x, int baseline, double extra,
                  const dithered_text::Layout& layout) {
  // Measure with the ORIGIN AT ZERO and draw with a copy. Measuring through
  // the same layout that the last character's placement mutated makes every
  // other letter land on the previous one's offset, which comes out as a
  // header written alternately on two lines.
  dithered_text::Layout at_origin = layout;
  at_origin.marginX = 0;
  at_origin.offsetY = 0;

  double pen = x;
  for (const char* p = text; *p != '\0';) {
    const char* const start = p;
    const SFT_UChar cp = dithered_text::detail::nextCodepoint(p);

    if (cp != U' ') {
      char one[8];
      const std::size_t bytes = std::min(std::size_t(p - start), sizeof one - 1);
      std::memcpy(one, start, bytes);
      one[bytes] = '\0';

      const Ink ink = measure(font, one, size, at_origin);
      if (!ink.empty()) {
        draw_at(eink, font, one, size, palette, int(std::lround(pen)),
                baseline - int(std::lround(ink.baseline)), at_origin);
      }
    }
    pen += advance_of(font, cp, size) + extra;
  }
}

// ------------------------------------------------------------------ the data
//
// Each measurement, formatted two ways: as the hero (value and unit apart, so
// the unit can be placed off the field) and as a footer cell (together, since
// nothing is placed off it).

struct Field {
  char big[16];         // the value alone
  const char* unit;     // "", when the value labels itself
  const char* unitAlt;  // the other string the slot may hold

  // The footer sets the value and its unit separately, at two sizes, for the
  // same reason the hero does: the cell is width-saturated, and "ppm" set at
  // the value's size costs the value about a fifth of its height.
  char footer[16];
  const char* footerUnit;
  const char* footerUnitAlt;
};

const char* meridiem_text(Display::Time::Meridiem meridiem) {
  return meridiem == Display::Time::Meridiem::AM ? "AM" : "PM";
}

Field field_of(const SensorReading& data, Emphasis emphasis) {
  Field field{};
  char* p;

  switch (emphasis) {
    case Emphasis::Co2:
      field.unit = "ppm";
      field.unitAlt = "ppm";
      p = appendFixedWidthDigits(field.big, std::end(field.big), unsigned(data.co2_ppm), 4);
      *p = '\0';
      std::memcpy(field.footer, field.big, sizeof field.footer);
      field.footerUnit = "ppm";
      field.footerUnitAlt = "ppm";
      break;

    case Emphasis::Temperature:
      field.unit = "";
      field.unitAlt = "";
      p = appendFixedWidthDigits(field.big, std::end(field.big), data.temperature.display(), 2);
      std::snprintf(p, std::size_t(std::end(field.big) - p), "°%c",
                    data.temperature.unit == Display::Temperature::Unit::Celsius ? 'C' : 'F');
      std::memcpy(field.footer, field.big, sizeof field.footer);
      field.footerUnit = "";
      field.footerUnitAlt = "";
      break;

    case Emphasis::Humidity:
      field.unit = "";
      field.unitAlt = "";
      p = appendFixedWidthDigits(field.big, std::end(field.big), data.humidity_percent, 2);
      std::snprintf(p, std::size_t(std::end(field.big) - p), "%%");
      std::memcpy(field.footer, field.big, sizeof field.footer);
      field.footerUnit = "";
      field.footerUnitAlt = "";
      break;

    case Emphasis::Time:
      // The unit slot is sized to max(AM, PM), so name the OTHER one as the
      // alternative. Pin it to "PM" and the slot's width depends on the time
      // of day, which moves the field every twelve hours.
      field.unit = meridiem_text(data.time.meridiem);
      field.unitAlt = data.time.meridiem == Display::Time::Meridiem::AM ? "PM" : "AM";
      p = appendFixedWidthDigits(field.big, std::end(field.big), data.time.hour12, 2);
      *p++ = ':';
      p = appendFixedWidthDigits(p, std::end(field.big), data.time.minute, 2, /*zeroFill=*/true);
      *p = '\0';
      std::memcpy(field.footer, field.big, sizeof field.footer);
      field.footerUnit = meridiem_text(data.time.meridiem);
      field.footerUnitAlt = data.time.meridiem == Display::Time::Meridiem::AM ? "PM" : "AM";
      break;
  }
  return field;
}

// Every string this measure's cell may hold, once the things that change its
// width without changing the reading are accounted for: the meridiem, and the
// temperature unit. "10:47 PM" and "9:05 AM" are not the same width, and a
// cell measured against only one of them moves at noon.
int cell_variants(const SensorReading& data, Emphasis which, Field* out, int max_out) {
  int count = 0;
  SensorReading probe = data;

  if (which == Emphasis::Time) {
    for (const auto meridiem : {Display::Time::Meridiem::AM, Display::Time::Meridiem::PM}) {
      if (count == max_out) {
        break;
      }
      probe.time.meridiem = meridiem;
      out[count++] = field_of(probe, which);
    }
    return count;
  }

  if (which == Emphasis::Temperature) {
    for (const auto unit :
         {Display::Temperature::Unit::Celsius, Display::Temperature::Unit::Fahrenheit}) {
      if (count == max_out) {
        break;
      }
      probe.temperature.unit = unit;
      out[count++] = field_of(probe, which);
    }
    return count;
  }

  if (count < max_out) {
    out[count++] = field_of(data, which);
  }
  return count;
}

// The FIELD of a whole cell: `field_ink` unioned over every string the cell
// may hold. This is the rectangle, and it is what every origin is computed
// from -- the fit, the drawing and the check all call it, so they cannot drift
// apart.
Ink cell_field_ink(SFT_Font* font, const SensorReading& data, Emphasis which, bool footer,
                   double size, const dithered_text::Layout& layout) {
  Field variants[2];
  const int count = cell_variants(data, which, variants, 2);
  Ink total;
  for (int i = 0; i < count; ++i) {
    const Ink one =
        field_ink(font, footer ? variants[i].footer : variants[i].big, size, layout);
    if (one.empty()) {
      continue;
    }
    total.left = std::min(total.left, one.left);
    total.top = std::min(total.top, one.top);
    total.right = std::max(total.right, one.right);
    total.bottom = std::max(total.bottom, one.bottom);
  }
  return total;
}

// The width the footer's unit slot reserves, gap included, or zero when the
// value labels itself.
int footer_unit_width(SFT_Font* labels, const SensorReading& data, Emphasis which, double size,
                      const dithered_text::Layout& layout) {
  const Field field = field_of(data, which);
  if (field.footerUnit[0] == '\0') {
    return 0;
  }
  const Ink a = measure(labels, field.footerUnit, size, layout);
  const Ink b = measure(labels, field.footerUnitAlt, size, layout);
  return std::max(a.empty() ? 0 : a.width(), b.empty() ? 0 : b.width()) + kFooterUnitGap;
}

// How wide a footer cell is at `size`: its field, plus the unit slot, which is
// sized to the wider of the two strings that slot may hold so that the cell
// does not change width at noon.
int footer_cell_width(SFT_Font* numerals, SFT_Font* labels, const SensorReading& data,
                      Emphasis which, double size, const dithered_text::Layout& num_layout,
                      const dithered_text::Layout& label_layout) {
  const Ink field = cell_field_ink(numerals, data, which, /*footer=*/true, size, num_layout);
  if (field.empty()) {
    return 0;
  }
  const int unit = footer_unit_width(labels, data, which, size * kFooterUnitScale, label_layout);
  return field.width() + unit;
}

// A reading whose every field is at its widest. Everything in `readout_fit` is
// measured against this rather than against the data, which is what stops the
// layout moving when the numbers do.
SensorReading widest_reading(Display::Temperature::Unit unit) {
  SensorReading probe{};
  probe.co2_ppm = 8888;
  probe.humidity_percent = 88;
  probe.temperature.celsius = 37.0;
  probe.temperature.unit = unit;
  probe.time.hour12 = 88;
  probe.time.minute = 88;
  probe.time.meridiem = Display::Time::Meridiem::PM;
  return probe;
}

// ------------------------------------------------------------------ the date

const char* const weekdays[] = {"SUNDAY",   "MONDAY", "TUESDAY", "WEDNESDAY",
                                "THURSDAY", "FRIDAY", "SATURDAY"};
const char* const months[] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN",
                              "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};

// The longest date of the year, at `size`, letterspaced as the header will
// letterspace it. The header is fitted to this rather than to today's date --
// see ReadoutFit::labelSize.
double widest_date_width(SFT_Font* labels, const Theme& theme, double size) {
  const double extra = size * theme.tracking;
  double widest = 0;
  for (const char* weekday : weekdays) {
    for (const char* month : months) {
      char text[32];
      std::snprintf(text, sizeof text, "%s, %s 30", weekday, month);
      widest = std::max(widest, tracked_width(labels, text, size, extra));
    }
  }
  return widest;
}

// "SATURDAY, AUG 22". The month is abbreviated and the weekday is not, because
// the weekday is the half worth reading at a glance and the abbreviation is
// what makes the worst case fit -- see readout_widest_date().
bool format_date(const Display::Date& date, char* out, std::size_t size) {
  if (date.day_of_week < 1 || date.day_of_week > 7 || date.month < 1 || date.month > 12) {
    return false;
  }
  std::snprintf(out, size, "%s, %s %d", weekdays[date.day_of_week - 1], months[date.month - 1],
                int(date.day));
  return true;
}

// What the header says. For the clock it is the date: "10:47 PM" already says
// TIME more loudly than the word does, and a date is the one thing worth
// knowing beside a clock that the clock does not say.
void header_text(Emphasis emphasis, const Display::Date& date, char* out, std::size_t size) {
  if (emphasis == Emphasis::Time && format_date(date, out, size)) {
    return;
  }
  std::snprintf(out, size, "%s", emphasis_label(emphasis));
}

// The clock's mode indicator, showing `time`. Drawn rather than blitted: there
// is no clock among the pictures, and FontAwesome's is a different stroke
// weight from the line art beside it -- and a blitted one could not move.
//
// This is the one icon that is a FIELD rather than chrome: it changes every
// minute, so it is drawn strictly in black and white and lives in the layer a
// differential update owns. It costs nothing to do so, because it was already
// pure EPD_BLACK on EPD_WHITE, and those two encode identically in bank 1 in
// both ink modes -- so the baseline a grayscale full refresh leaves behind
// describes this gutter exactly.
//
// Angles are the screen's: zero at 3 o'clock, increasing clockwise with y
// down, so a dial position of `d` hours is (d * 30 - 90) degrees.
void clock_icon(adafruit::GFX& eink, int x, int y, int size, const Display::Time& time,
                unsigned color) {
  const int cx = x + size / 2;
  const int cy = y + size / 2;
  const int r = size / 2 - 3;

  eink.drawCircle(cx, cy, r, color);
  eink.drawCircle(cx, cy, r - 1, color);
  eink.drawCircle(cx, cy, r - 2, color);

  // The hour hand creeps through the hour, or it would sit on the 10 at 10:59
  // and jump an hour at once -- the tell of a clock face that is decoration
  // rather than a clock.
  const double hour_dial = (time.hour12 % 12) * 30.0 + time.minute * 0.5;
  const double minute_dial = time.minute * 6.0;

  // Shorter for the hour, longer for the minute: at 12:00 and again at 6:30
  // the two nearly coincide, and length is the only thing left to tell them
  // apart.
  const double hands[2][2] = {{hour_dial, 0.50}, {minute_dial, 0.72}};
  for (const auto& hand : hands) {
    const double angle = (hand[0] - 90.0) * kPi / 180.0;
    const int reach = int(hand[1] * r);
    for (int i = 0; i <= reach; ++i) {
      const int px = cx + int(std::lround(std::cos(angle) * i));
      const int py = cy + int(std::lround(std::sin(angle) * i));
      // Three, matching the ring. At two the hands read as hairlines against
      // it, which is half of why the face looked wrong.
      eink.fillRect(px - 1, py - 1, 3, 3, color);
    }
  }
  eink.fillCircle(cx, cy, 3, color);
}

// A nearly empty battery beside the words, the pair of them centered.
//
// Black and white only: at this size a one-bit icon is crisper, and the text
// takes whichever palette it is given.
template <std::size_t Levels>
void draw_low_battery(adafruit::GFX& eink, SFT_Font* labels, const Theme& theme,
                      const unsigned (&palette)[Levels]) {
  const char* const text = "LOW BATTERY";
  const dithered_text::Layout layout = layout_for(theme, true);
  const double size = size_for_cap(labels, kWarningCap, layout);
  const Ink ink = measure(labels, text, size, layout);
  const Ink cap = measure(labels, "H", size, layout);
  if (ink.empty() || cap.empty()) {
    return;
  }

  const int icon = kBatteryWidth + kBatteryNub;
  const int left = (kPanelWidth - (icon + kWarningGap + ink.width())) / 2;
  const int top = kWarningMiddleY - kBatteryHeight / 2;

  eink.drawRect(left, top, kBatteryWidth, kBatteryHeight, adafruit::EPD_BLACK);
  eink.drawRect(left + 1, top + 1, kBatteryWidth - 2, kBatteryHeight - 2, adafruit::EPD_BLACK);
  eink.fillRect(left + kBatteryWidth, top + 4, kBatteryNub, kBatteryHeight - 8,
                adafruit::EPD_BLACK);
  eink.fillRect(left + 4, top + 4, 4, kBatteryHeight - 8, adafruit::EPD_BLACK);

  draw_at(eink, labels, text, size, palette, left + icon + kWarningGap - ink.left,
          kWarningMiddleY - (cap.top + cap.bottom) / 2, layout);
}

}  // namespace

SensorReading sensor_reading_of(const Display& display) {
  return {.time = display.time,
          .co2_ppm = display.co2_ppm,
          .temperature = display.temperature,
          .humidity_percent = display.humidity_percent,
          .date = display.date};
}

ReadoutFit readout_fit(SFT_Font* numerals, SFT_Font* labels, const Theme& theme,
                       Emphasis emphasis, Display::Temperature::Unit unit) {
  ReadoutFit fit{};
  if (numerals == nullptr || labels == nullptr) {
    return fit;
  }

  const dithered_text::Layout num_layout = layout_for(theme, theme.tabularDigits);
  const dithered_text::Layout label_layout = layout_for(theme, true);

  // Measured against the widest reading there is, never against the data.
  const SensorReading probe = widest_reading(unit);
  const Field hero = field_of(probe, emphasis);

  fit.unitSize = size_for_cap(labels, theme.unitCap, label_layout);

  // The footer's size starts from a cap height and shrinks until the WIDEST
  // cell any emphasis can produce fits its 112px column -- one size for all
  // three, so the footer reads as a row rather than as three sizes. The cell
  // is width-saturated in every theme, so this always shrinks: the cap in
  // theme.cpp is a maximum and the column is what decides.
  fit.footerSize = size_for_cap(numerals, theme.footerCap, num_layout);
  for (int attempt = 0; attempt < 10; ++attempt) {
    int worst_width = 0;
    int worst_height = 0;
    for (std::size_t i = 0; i < kEmphasisCount; ++i) {
      const int width = footer_cell_width(numerals, labels, probe, Emphasis(i), fit.footerSize,
                                          num_layout, label_layout);
      const Ink ink =
          cell_field_ink(numerals, probe, Emphasis(i), /*footer=*/true, fit.footerSize,
                         num_layout);
      worst_width = std::max(worst_width, width);
      if (!ink.empty()) {
        worst_height = std::max(worst_height, ink.height());
      }
    }
    if (worst_width == 0 || worst_height == 0) {
      break;
    }
    const double scale = std::min(double(kFooterCellWidth) / worst_width,
                                  double(kFooterHeight) / worst_height);
    if (scale >= 1.0) {
      break;
    }
    fit.footerSize *= scale * 0.99;
  }
  fit.footerUnitSize = fit.footerSize * kFooterUnitScale;

  // The hero's unit slot, sized to the wider of the two strings it may hold so
  // that the field does not move when the meridiem does.
  int unit_width = 0;
  if (hero.unit[0] != '\0') {
    const Ink a = measure(labels, hero.unit, fit.unitSize, label_layout);
    const Ink b = measure(labels, hero.unitAlt, fit.unitSize, label_layout);
    unit_width = std::max(a.empty() ? 0 : a.width(), b.empty() ? 0 : b.width()) + kUnitSlack;
  }

  const auto hero_ink = [&](double size) {
    return cell_field_ink(numerals, probe, emphasis, /*footer=*/false, size, num_layout);
  };

  const int value_width = kHeroWidth - unit_width;

  // Shrink until the TEMPLATE fits, not the value. Eight passes is generous;
  // the ratio converges in two or three.
  fit.heroSize = kHeroHeight;
  for (int attempt = 0; attempt < 8; ++attempt) {
    const Ink ink = hero_ink(fit.heroSize);
    if (ink.empty()) {
      break;
    }
    const double scale =
        std::min(double(value_width) / ink.width(), double(kHeroHeight) / ink.height());
    if (scale >= 1.0) {
      break;
    }
    fit.heroSize *= scale * 0.99;
  }

  const Ink field = hero_ink(fit.heroSize);
  if (field.empty()) {
    return fit;
  }

  fit.heroLeft = kHeroX;
  fit.heroFieldWidth = field.width();
  fit.heroMiddleY = kHeroY + kHeroHeight / 2;
  const int field_top = fit.heroMiddleY - field.height() / 2;

  fit.hero = {kHeroX, field_top, field.width() + unit_width, field.height()};
  fit.unitLeft = kHeroX + field.width() + kUnitGap;
  fit.unitBottom = field_top + field.height();

  for (int column = 0; column < 3; ++column) {
    fit.footer[column] = {kMarginX + column * kFooterPitch, kFooterY, kFooterCellWidth,
                          kFooterHeight};
  }

  // The icon gutter is a field only for the clock -- the other three icons are
  // grayscale pictures that never change, so they stay chrome. Zero width says
  // "not a field", which is what `draw_chrome` and `draw_fields` both read.
  if (emphasis == Emphasis::Time) {
    fit.clock = {kIconX, kIconY, kIconSize, kIconSize};
  }

  fit.valid = true;
  return fit;
}

double readout_header_size(SFT_Font* labels, const Theme& theme, Emphasis emphasis,
                          const Display::Date& date) {
  if (labels == nullptr) {
    return 0;
  }
  const dithered_text::Layout label_layout = layout_for(theme, true);

  char text[32];
  header_text(emphasis, date, text, sizeof text);

  double size = size_for_cap(labels, theme.labelCap, label_layout);
  for (int attempt = 0; attempt < 10; ++attempt) {
    const double width = tracked_width(labels, text, size, size * theme.tracking);
    if (width <= 0) {
      break;
    }
    const double scale = kHeaderSlot / width;
    if (scale >= 1.0) {
      break;
    }
    size *= scale * 0.99;
  }
  return size;
}

void draw_chrome(adafruit::EPD& eink, SFT_Font* labels, const Theme& theme, Emphasis emphasis,
                 const Display::Date& date, bool grayscale, bool low_battery) {
  // Before any drawing: `drawPixel` encodes the color into the RAM banks as it
  // goes, so the mode has to be right first.
  eink.setInkMode(grayscale ? adafruit::THINKINK_GRAYSCALE4 : adafruit::THINKINK_MONO);
  eink.fillScreen(adafruit::EPD_WHITE);

  const dithered_text::Layout label_layout = layout_for(theme, true);
  char header[32];
  header_text(emphasis, date, header, sizeof header);
  const double label_size = readout_header_size(labels, theme, emphasis, date);

  // The mode indicator. Grayscale is what rescues line this thin; through a
  // mono threshold the molecule's bonds are the first thing to go.
  if (const Image2Bit* icon = emphasis_icon(emphasis)) {
    draw_image(eink, *icon, kIconX + (kIconSize - icon->width) / 2,
               kIconY + (kIconSize - icon->height) / 2);
  }
  // ...and when there is none, the clock, which `draw_fields` draws instead:
  // it moves every minute, so it belongs to the layer that can repaint without
  // a full refresh. `fillScreen` above has already left its gutter as paper,
  // which is exactly what this function owes a field rectangle.

  // Sit the label's CAP on the icon's centre, not its line box, or a face with
  // a deep descender rides high beside the mark.
  const Ink probe = measure(labels, "H", label_size, label_layout);
  const int baseline = kIconY + kIconSize / 2 + (probe.empty() ? 0 : probe.height() / 2) +
                       (probe.empty() ? 0 : int(std::lround(probe.baseline)) - probe.bottom);
  // Two palettes of different lengths, so this cannot be a ternary: `render`
  // takes the tone depth from the array's extent, and a conditional would decay
  // both to a pointer and lose it.
  if (grayscale) {
    draw_tracked(eink, labels, header, label_size, chrome_dark, kHeaderTextX, baseline,
                 label_size * theme.tracking, label_layout);
  } else {
    draw_tracked(eink, labels, header, label_size, chrome_ink, kHeaderTextX, baseline,
                 label_size * theme.tracking, label_layout);
  }

  eink.drawFastHLine(kMarginX, kHeaderRuleY, kHeroWidth, adafruit::EPD_DARK);
  eink.drawFastHLine(kMarginX, kFooterRuleY, kHeroWidth, adafruit::EPD_DARK);

  // The footer's separators, between the cells rather than beside them.
  for (int column = 1; column < 3; ++column) {
    eink.drawFastVLine(kMarginX + column * kFooterPitch - 8, kFooterY + 4, kFooterHeight - 8,
                       adafruit::EPD_DARK);
  }

  if (low_battery) {
    if (grayscale) {
      draw_low_battery(eink, labels, theme, chrome_dark);
    } else {
      draw_low_battery(eink, labels, theme, chrome_ink);
    }
  }

  // The field rectangles are left exactly as `fillScreen` laid them down --
  // pure paper. See this function's contract in readout.h; nothing above may
  // put ink inside one.
}

void draw_fields(adafruit::GFX& eink, SFT_Font* numerals, SFT_Font* labels, const Theme& theme,
                 Emphasis emphasis, const ReadoutFit& fit, const SensorReading& data) {
  if (!fit.valid) {
    return;
  }

  const dithered_text::Layout num_layout = layout_for(theme, theme.tabularDigits);
  const dithered_text::Layout label_layout = layout_for(theme, true);

  const Field hero = field_of(data, emphasis);

  // The live clock face, when the clock is the hero. EPD_BLACK on EPD_WHITE
  // and nothing between, so a differential update can carry it.
  if (fit.clock.width > 0) {
    eink.fillRect(fit.clock.x, fit.clock.y, fit.clock.width, fit.clock.height,
                  adafruit::EPD_WHITE);
    clock_icon(eink, fit.clock.x, fit.clock.y, fit.clock.width, data.time, adafruit::EPD_BLACK);
  }

  // Clear to paper first: a differential update carries what changed, and a
  // digit that shrank has to be un-drawn as well as the new one drawn.
  eink.fillRect(fit.hero.x, fit.hero.y, fit.hero.width, fit.hero.height, adafruit::EPD_WHITE);

  const Ink field =
      cell_field_ink(numerals, data, emphasis, /*footer=*/false, fit.heroSize, num_layout);
  const Ink value = measure(numerals, hero.big, fit.heroSize, num_layout);
  if (!field.empty() && !value.empty()) {
    draw_at(eink, numerals, hero.big, fit.heroSize, mono,
            value_origin_x(fit.heroLeft, field, value, theme.tabularDigits),
            value_origin_y(fit.heroMiddleY, field), num_layout);
  }

  if (hero.unit[0] != '\0') {
    const Ink unit = measure(labels, hero.unit, fit.unitSize, label_layout);
    if (!unit.empty()) {
      draw_at(eink, labels, hero.unit, fit.unitSize, mono, fit.unitLeft - unit.left,
              fit.unitBottom - unit.bottom, label_layout);
    }
  }

  // The three that are not the hero, in a fixed order, so that cycling the
  // emphasis does not also reshuffle the footer.
  int column = 0;
  for (std::size_t i = 0; i < kEmphasisCount && column < 3; ++i) {
    if (Emphasis(i) == emphasis) {
      continue;
    }
    const Display::Rect cell = fit.footer[column++];
    const Field other = field_of(data, Emphasis(i));

    eink.fillRect(cell.x, cell.y, cell.width, cell.height, adafruit::EPD_WHITE);

    const Ink anchor =
        cell_field_ink(numerals, data, Emphasis(i), /*footer=*/true, fit.footerSize, num_layout);
    const Ink ink = measure(numerals, other.footer, fit.footerSize, num_layout);
    if (anchor.empty() || ink.empty()) {
      continue;
    }

    // The whole cell -- field plus unit slot -- is centred, so a value that
    // loses a digit does not slide and neither do its neighbours.
    const int unit_width =
        footer_unit_width(labels, data, Emphasis(i), fit.footerUnitSize, label_layout);
    const int left = cell.x + (cell.width - anchor.width() - unit_width) / 2;
    const int middle = cell.y + cell.height / 2;

    draw_at(eink, numerals, other.footer, fit.footerSize, mono, left - anchor.left,
            middle - anchor.top - anchor.height() / 2, num_layout);

    if (other.footerUnit[0] != '\0') {
      // Baseline-aligned with the value, like the hero's unit: sitting a small
      // word on the value's own bottom edge is what stops it looking dropped.
      const Ink unit = measure(labels, other.footerUnit, fit.footerUnitSize, label_layout);
      if (!unit.empty()) {
        draw_at(eink, labels, other.footerUnit, fit.footerUnitSize, mono,
                left + anchor.width() + kFooterUnitGap - unit.left,
                middle - anchor.top - anchor.height() / 2 + anchor.bottom - unit.bottom,
                label_layout);
      }
    }
  }
}

int readout_overflow(SFT_Font* numerals, SFT_Font* labels, const Theme& theme,
                     Emphasis emphasis, const ReadoutFit& fit, const SensorReading& data) {
  if (!fit.valid) {
    return 0;
  }
  const dithered_text::Layout num_layout = layout_for(theme, theme.tabularDigits);
  const dithered_text::Layout label_layout = layout_for(theme, true);
  int worst = 0;

  const auto spill = [&](const Ink& ink, int left, int top, const Display::Rect& box) {
    if (ink.empty()) {
      return;
    }
    worst = std::max({worst, box.x - (left + ink.left), (left + ink.right) - (box.x + box.width),
                      box.y - (top + ink.top), (top + ink.bottom) - (box.y + box.height)});
  };

  // Every origin below is computed exactly as `draw_fields` computes it, so
  // that this measures what will actually be drawn rather than what the fit
  // intended. Keep the two in step.
  const Field hero = field_of(data, emphasis);

  const Ink field =
      cell_field_ink(numerals, data, emphasis, /*footer=*/false, fit.heroSize, num_layout);
  const Ink value = measure(numerals, hero.big, fit.heroSize, num_layout);
  if (!field.empty() && !value.empty()) {
    spill(value, value_origin_x(fit.heroLeft, field, value, theme.tabularDigits),
          value_origin_y(fit.heroMiddleY, field), fit.hero);
  }

  if (hero.unit[0] != '\0') {
    const Ink unit = measure(labels, hero.unit, fit.unitSize, label_layout);
    if (!unit.empty()) {
      spill(unit, fit.unitLeft - unit.left, fit.unitBottom - unit.bottom, fit.hero);
    }
  }

  int column = 0;
  for (std::size_t i = 0; i < kEmphasisCount && column < 3; ++i) {
    if (Emphasis(i) == emphasis) {
      continue;
    }
    const Display::Rect cell = fit.footer[column++];
    const Field other = field_of(data, Emphasis(i));

    const Ink anchor =
        cell_field_ink(numerals, data, Emphasis(i), /*footer=*/true, fit.footerSize, num_layout);
    const Ink ink = measure(numerals, other.footer, fit.footerSize, num_layout);
    if (anchor.empty() || ink.empty()) {
      continue;
    }
    const int unit_width =
        footer_unit_width(labels, data, Emphasis(i), fit.footerUnitSize, label_layout);
    const int left = cell.x + (cell.width - anchor.width() - unit_width) / 2;
    const int middle = cell.y + cell.height / 2;

    spill(ink, left - anchor.left, middle - anchor.top - anchor.height() / 2, cell);

    if (other.footerUnit[0] != '\0') {
      const Ink unit = measure(labels, other.footerUnit, fit.footerUnitSize, label_layout);
      spill(unit, left + anchor.width() + kFooterUnitGap - unit.left,
            middle - anchor.top - anchor.height() / 2 + anchor.bottom - unit.bottom, cell);
    }
  }

  return std::max(worst, 0);
}

DateFitReport readout_widest_date(SFT_Font* labels, const Theme& theme) {
  DateFitReport report{};
  report.available = kHeaderSlot;
  if (labels == nullptr) {
    return report;
  }

  // The header is sized to today's date, so what this reports is the SMALLEST
  // the header will ever be: the size the longest day of the year forces. A
  // short date gets more, which is the point of sizing it per day.
  const dithered_text::Layout label_layout = layout_for(theme, true);

  double size = size_for_cap(labels, theme.labelCap, label_layout);
  for (int attempt = 0; attempt < 10; ++attempt) {
    const double width = widest_date_width(labels, theme, size);
    if (width <= 0) {
      break;
    }
    const double scale = kHeaderSlot / width;
    if (scale >= 1.0) {
      break;
    }
    size *= scale * 0.99;
  }

  report.size = size;
  report.widest = int(std::lround(widest_date_width(labels, theme, size)));
  const Ink cap = measure(labels, "H", size, label_layout);
  report.cap = cap.empty() ? 0 : cap.height();

  double widest = 0;
  for (const char* weekday : weekdays) {
    for (const char* month : months) {
      char text[32];
      std::snprintf(text, sizeof text, "%s, %s 30", weekday, month);
      const double width = tracked_width(labels, text, size, size * theme.tracking);
      if (width > widest) {
        widest = width;
        std::snprintf(report.example, sizeof report.example, "%s", text);
      }
    }
  }
  return report;
}
