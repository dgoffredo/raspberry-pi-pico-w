#include <readout.h>

#include <dithered_text.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <numbers>
#include <string_view>

namespace {

using dithered_text::appendFixedWidthDigits;

constexpr unsigned mono[] = {adafruit::EPD_WHITE, adafruit::EPD_BLACK};
constexpr unsigned gray[] = {adafruit::EPD_WHITE, adafruit::EPD_LIGHT, adafruit::EPD_DARK,
                             adafruit::EPD_BLACK};

constexpr int kMargin = 10;
constexpr int kContentWidth = 296 - 2 * kMargin;

// Where things go on the 296x152 panel. The sizes are weighed against one
// another in .scratch/small-text.
constexpr Display::Rect mark_box{.x = kMargin, .y = 4, .width = 34, .height = 34};
constexpr Display::Rect label_box{.x = 52, .y = 4, .width = 234, .height = 34};
constexpr int kHeaderRuleY = 42;
// With some room above and below, or else the screen looks crowded.
constexpr Display::Rect hero_box{.x = kMargin, .y = 51, .width = kContentWidth, .height = 60};
constexpr int kFooterRuleY = 120;
constexpr Display::Rect footer_box{.x = kMargin, .y = 124, .width = kContentWidth, .height = 24};

// The label is as large as fits, but no taller than this, or the short ones
// would dwarf the long ones.
constexpr double kLabelCap = 17;

// Between a value and its unit.
constexpr int kUnitGap = 7;
constexpr int kFooterUnitGap = 4;
// At least this much between the footer's values.
constexpr int kFooterGap = 12;
// The footer's units, relative to its values. "AM" and "PM" are larger, because
// they are the units that say something.
constexpr double kFooterUnitScale = 0.62;
constexpr double kFooterMeridiemScale = 0.72;
// The same, but for the large value, and relative to `Theme::unitCap`. "ppm" is
// in lowercase, so it needs more to look as large.
constexpr double kMeridiemScale = 1.2;
constexpr double kPpmScale = 1.4;

// Slack on the fields of a face whose digits differ in width, where measuring
// each digit repeated is only a close bound.
constexpr int kProportionalPad = 2;

// The bounding box of some text's ink, relative to its layout origin.
struct Ink {
  int left = 1 << 30, top = 1 << 30, right = -(1 << 30), bottom = -(1 << 30);
  double baseline = 0;

  bool empty() const { return left >= right || top >= bottom; }
  int width() const { return empty() ? 0 : right - left; }
  int height() const { return empty() ? 0 : bottom - top; }

  void add(const Ink& other) {
    left = std::min(left, other.left);
    top = std::min(top, other.top);
    right = std::max(right, other.right);
    bottom = std::max(bottom, other.bottom);
    baseline = other.baseline;
  }
};

dithered_text::Layout layout_for(const Theme& theme, bool tabular = true) {
  return {.marginX = 0,
          .offsetY = 0,
          .extraLeading = 0,
          .letterSpacing = 0,
          .dither = false,
          .roundUpThreshold = theme.threshold,
          .tabularDigits = tabular,
          .measureOnly = false};
}

Ink measure(SFT_Font* font, const char* text, double size, dithered_text::Layout layout) {
  layout.measureOnly = true;
  const dithered_text::TextLine lines[] = {{text, size}};
  Ink ink;
  for (const auto& line :
       dithered_text::render(font, 0, 0, lines, mono, [](int, int, unsigned) {}, layout)) {
    ink.baseline = line.baselineY;
    for (const auto& [x, y, width, height] : line.boundingBoxes) {
      ink.left = std::min(ink.left, x);
      ink.top = std::min(ink.top, y);
      ink.right = std::max(ink.right, x + width);
      ink.bottom = std::max(ink.bottom, y + height);
    }
  }
  return ink;
}

template <std::size_t Levels>
void draw_at(adafruit::GFX& eink, SFT_Font* font, const char* text, double size,
             const unsigned (&palette)[Levels], int origin_x, int origin_y,
             dithered_text::Layout layout) {
  layout.marginX = origin_x;
  layout.offsetY = origin_y;
  const dithered_text::TextLine lines[] = {{text, size}};
  dithered_text::render(font, eink.width(), eink.height(), lines, palette,
                        [&](int x, int y, unsigned color) { eink.drawPixel(x, y, color); },
                        layout);
}

// The em size whose capitals are `cap` pixels tall. Measured, because not every
// font file says.
double size_for_cap(SFT_Font* font, double cap, const dithered_text::Layout& layout) {
  constexpr double reference = 100;
  const Ink ink = measure(font, "H", reference, layout);
  return ink.empty() ? cap : cap * reference / ink.height();
}

// ---------------------------------------------------------------- the values

const char* meridiem(const Display::Time& time) { return time.hour < 12 ? "AM" : "PM"; }

char* append_hour(char* out, const char* end, const Display::Time& time) {
  if (time.format == Display::Time::Format::TwentyFourHour) {
    return appendFixedWidthDigits(out, end, time.hour, 2, true);
  }
  return appendFixedWidthDigits(out, end, time.hour % 12 == 0 ? 12 : time.hour % 12, 2);
}

struct Field {
  char value[16];
  const char* unit;     // empty when the value says its own
  const char* unitAlt;  // what else might be in the unit's place
};

// Readings too long for their field are capped, as `Temperature::display` does:
// a partial update could not erase the extra digit.
Field field_of(const SensorReading& data, Emphasis what) {
  Field field{.value = {}, .unit = "", .unitAlt = ""};
  char* const begin = field.value;
  const char* const end = std::end(field.value);
  char* p;

  switch (what) {
    case Emphasis::Co2:
      p = appendFixedWidthDigits(begin, end - 1, unsigned(std::clamp<int>(data.co2_ppm, 0, 9999)), 4);
      *p = '\0';
      field.unit = field.unitAlt = "ppm";
      break;
    case Emphasis::Temperature:
      p = appendFixedWidthDigits(begin, end, data.temperature.display(), 2);
      std::snprintf(p, std::size_t(end - p), "°%c",
                    data.temperature.unit == Display::Temperature::Unit::Celsius ? 'C' : 'F');
      break;
    case Emphasis::Humidity:
      p = appendFixedWidthDigits(begin, end, std::min<unsigned>(data.humidity_percent, 99), 2);
      std::snprintf(p, std::size_t(end - p), "%%");
      break;
    case Emphasis::Time: {
      p = append_hour(begin, end, data.time);
      std::snprintf(p, std::size_t(end - p), ":%02d", int(data.time.minute));
      if (data.time.format == Display::Time::Format::TwelveHour) {
        field.unit = meridiem(data.time);
        field.unitAlt = data.time.hour < 12 ? "PM" : "AM";
      }
      break;
    }
  }
  return field;
}

// `text` with `digit` in every digit's place.
void replace_digits(const char* text, char digit, char* out, std::size_t size) {
  char* const end = out + size - 1;
  while (*text != '\0') {
    const char* const start = text;
    const SFT_UChar cp = dithered_text::detail::nextCodepoint(text);
    const bool is_digit = cp == dithered_text::kBlankDigit || (cp >= U'0' && cp <= U'9');
    const std::size_t length = is_digit ? 1 : std::size_t(text - start);
    if (length > std::size_t(end - out)) {
      break;
    }
    std::memcpy(out, is_digit ? &digit : start, length);
    out += length;
  }
  *out = '\0';
}

// Everywhere that this kind of value might put ink, whatever its digits and
// whichever temperature unit.
//
// The widest digit alone is not enough: digits also differ in where their ink
// starts, so a '1' could begin to the left of the '8' it was measured by, and
// leave a stripe behind.
Ink field_ink(SFT_Font* numerals, Emphasis what, double size, const Theme& theme) {
  const dithered_text::Layout layout = layout_for(theme, theme.tabularDigits);
  SensorReading probe{};
  probe.co2_ppm = 8888;
  probe.humidity_percent = 88;
  probe.time.hour = 10;
  probe.temperature.celsius = 35;  // two digits in either unit

  Ink ink;
  for (const auto unit :
       {Display::Temperature::Unit::Celsius, Display::Temperature::Unit::Fahrenheit}) {
    probe.temperature.unit = unit;
    const Field field = field_of(probe, what);
    for (char digit = '0'; digit <= '9'; ++digit) {
      char text[sizeof field.value];
      replace_digits(field.value, digit, text, sizeof text);
      ink.add(measure(numerals, text, size, layout));
    }
    if (what != Emphasis::Temperature) {
      break;
    }
  }
  if (!theme.tabularDigits) {
    ink.left -= kProportionalPad;
    ink.right += kProportionalPad;
  }
  return ink;
}

// The middle of the colon in a time, relative to the layout origin.
int colon_middle(SFT_Font* numerals, const char* text, double size,
                 dithered_text::Layout layout) {
  layout.measureOnly = true;
  const dithered_text::TextLine lines[] = {{text, size}};
  const auto stats =
      dithered_text::render(numerals, 0, 0, lines, mono, [](int, int, unsigned) {}, layout);
  // After the digits of the hour. A blank digit has no box.
  const auto& boxes = stats[0].boundingBoxes;
  const std::string_view hour(text, std::strcspn(text, ":"));
  const std::size_t i = std::size_t(std::count_if(
      hour.begin(), hour.end(), [](char ch) { return ch >= '0' && ch <= '9'; }));
  return i < boxes.size() ? boxes[i].x + boxes[i].width / 2 : 0;
}

// How far a 12-hour time might put ink to either side of the middle of its
// colon, in a face whose digits differ in width. Goes by the times there are:
// "22:22" would be a lot wider than "12:22".
struct ColonSpan {
  int before = 0;
  int after = 0;
};

ColonSpan twelve_hour_span(SFT_Font* numerals, double size, const Theme& theme) {
  const dithered_text::Layout layout = layout_for(theme, theme.tabularDigits);
  ColonSpan span;
  const auto add = [&](int hour, int minute) {
    char text[16];
    std::snprintf(text, sizeof text, "%d:%02d", hour, minute);
    const int colon = colon_middle(numerals, text, size, layout);
    const Ink ink = measure(numerals, text, size, layout);
    span.before = std::max(span.before, colon - ink.left);
    const bool widest = ink.right - colon > span.after;
    span.after = std::max(span.after, ink.right - colon);
    return widest;
  };
  for (int hour = 1; hour <= 12; ++hour) {
    add(hour, 0);
  }
  // The widest first digit of the minute, and then the widest second digit.
  int tens = 0;
  for (int i = 1; i <= 5; ++i) {
    if (add(12, 10 * i)) {
      tens = i;
    }
  }
  for (int ones = 1; ones <= 9; ++ones) {
    add(12, 10 * tens + ones);
  }
  span.before += kProportionalPad;
  span.after += kProportionalPad;
  return span;
}

// How far to move the hour toward the colon. With every digit in a slot of the
// same width, a '1' would otherwise stand apart from it. Leave it a little
// farther away than any other digit, because its side is straight and so looks
// closer than it is. The colon and the minute stay where they are, so this costs
// a partial update nothing until the hour changes.
int hour_shift(SFT_Font* numerals, char last_digit, double size, dithered_text::Layout layout) {
  layout.measureOnly = true;
  const auto gap = [&](char digit) {
    const char text[] = {digit, ':', '\0'};
    const dithered_text::TextLine lines[] = {{text, size}};
    const auto stats =
        dithered_text::render(numerals, 0, 0, lines, mono, [](int, int, unsigned) {}, layout);
    const auto& boxes = stats[0].boundingBoxes;
    return boxes.size() == 2 ? boxes[1].x - (boxes[0].x + boxes[0].width) : 0;
  };
  int usual = 0;
  for (char digit = '0'; digit <= '9'; ++digit) {
    if (digit != '1') {
      usual = std::max(usual, gap(digit));
    }
  }
  const int extra = int(std::lround(0.02 * size));
  return std::max(0, gap(last_digit) - usual - extra);
}

// The width set aside for the unit, not counting the gap before it.
int unit_width(SFT_Font* labels, Emphasis what, Display::Time::Format time_format, double size,
               const Theme& theme) {
  SensorReading probe{};
  probe.time.format = time_format;
  const Field field = field_of(probe, what);
  if (field.unit[0] == '\0') {
    return 0;
  }
  const dithered_text::Layout layout = layout_for(theme);
  return std::max(measure(labels, field.unit, size, layout).width(),
                  measure(labels, field.unitAlt, size, layout).width());
}

// ------------------------------------------------------------------ the fits

ValueSlot fit_hero(SFT_Font* numerals, SFT_Font* labels, const Theme& theme, Emphasis what,
                   Display::Time::Format time_format) {
  ValueSlot slot{};
  slot.what = what;
  slot.unitSize = size_for_cap(labels, theme.unitCap, layout_for(theme));
  if (what == Emphasis::Time) {
    slot.unitSize *= kMeridiemScale;
  } else if (what == Emphasis::Co2) {
    slot.unitSize *= kPpmScale;
  }
  const int unit = unit_width(labels, what, time_format, slot.unitSize, theme);
  const int extra = unit ? unit + kUnitGap : 0;

  // Keep the colon in place, rather than the right side, if the digits differ in
  // width. Then a new minute leaves the hour where it is.
  const bool by_colon = what == Emphasis::Time && !theme.tabularDigits &&
                        time_format == Display::Time::Format::TwelveHour;
  ColonSpan span;
  Ink ink;
  int width = 0;
  const auto measure_value = [&] {
    ink = field_ink(numerals, what, slot.size, theme);
    width = ink.width();
    if (by_colon) {
      span = twelve_hour_span(numerals, slot.size, theme);
      width = span.before + span.after;
    }
  };

  // Ink is only nearly proportional to the size, hence the repetition.
  slot.size = hero_box.height;
  measure_value();
  for (int attempt = 0; attempt < 10 && !ink.empty(); ++attempt) {
    const double scale = std::min(double(hero_box.width - extra) / width,
                                  double(hero_box.height) / ink.height());
    if (scale >= 1 && (scale < 1.02 || attempt > 4)) {
      break;
    }
    slot.size *= scale >= 1 ? scale : scale * 0.995;
    measure_value();
  }

  slot.left = hero_box.x;
  slot.colon = by_colon ? slot.left + span.before : 0;
  slot.middle = hero_box.y + hero_box.height / 2;
  slot.unitLeft = slot.left + width + kUnitGap;
  slot.box = {.x = slot.left,
              .y = slot.middle - ink.height() / 2,
              .width = width + extra,
              .height = ink.height()};

  // With no unit at its right, a time looks better in the center. Go by the
  // colon, so that in a face with unequal digits, a new minute leaves the hour
  // where it is.
  if (what == Emphasis::Time && time_format == Display::Time::Format::TwentyFourHour) {
    const dithered_text::Layout layout = layout_for(theme, theme.tabularDigits);
    int before = 0;  // the most ink there could be to either side of the colon
    int after = 0;
    for (char digit = '0'; digit <= '9'; ++digit) {
      const char text[] = {digit, digit, ':', digit, digit, '\0'};
      const int colon = colon_middle(numerals, text, slot.size, layout);
      const Ink one = measure(numerals, text, slot.size, layout);
      before = std::max(before, colon - one.left);
      after = std::max(after, one.right - colon);
    }
    if (!theme.tabularDigits) {
      before += kProportionalPad;
      after += kProportionalPad;
    }
    const int right = hero_box.x + hero_box.width;
    slot.colon = std::max(std::min(hero_box.x + hero_box.width / 2, right - after),
                          hero_box.x + before);
    slot.left = slot.box.x = slot.colon - before;
    slot.box.width = before + after;
  }
  return slot;
}

double footer_unit_scale(Emphasis what) {
  return what == Emphasis::Time ? kFooterMeridiemScale : kFooterUnitScale;
}

// The three values that are not `hero`, at the largest one size that fits all
// of them, spread out to fill the footer.
void fit_footer(SFT_Font* numerals, SFT_Font* labels, const Theme& theme, Emphasis hero,
                Display::Time::Format time_format, ValueSlot* slots) {
  constexpr int count = kEmphasisCount - 1;
  for (std::size_t i = 0, column = 0; i < kEmphasisCount; ++i) {
    if (Emphasis(i) != hero) {
      slots[column++].what = Emphasis(i);
    }
  }

  constexpr int available = footer_box.width - (count - 1) * kFooterGap;
  double size = 2 * footer_box.height;  // too big
  int value_widths[count];
  int widths[count];
  int total = 0;
  for (int attempt = 0; attempt < 12; ++attempt) {
    total = 0;
    int height = 1;
    for (int i = 0; i < count; ++i) {
      const Ink ink = field_ink(numerals, slots[i].what, size, theme);
      const int unit = unit_width(labels, slots[i].what, time_format,
                                  size * footer_unit_scale(slots[i].what), theme);
      value_widths[i] = ink.width();
      widths[i] = ink.width() + (unit ? unit + kFooterUnitGap : 0);
      total += widths[i];
      height = std::max(height, ink.height());
    }
    const double scale = std::min(double(footer_box.height) / height,
                                  double(available) / std::max(total, 1));
    if (scale >= 1) {
      break;
    }
    size *= scale * 0.995;
  }

  int x = footer_box.x;
  int slack = footer_box.width - total;
  for (int i = 0; i < count; ++i) {
    ValueSlot& slot = slots[i];
    slot.size = size;
    slot.unitSize = size * footer_unit_scale(slot.what);
    slot.left = x;
    slot.middle = footer_box.y + footer_box.height / 2;
    slot.unitLeft = x + value_widths[i] + kFooterUnitGap;
    slot.box = {.x = x, .y = footer_box.y, .width = widths[i], .height = footer_box.height};
    if (const int gaps = count - 1 - i; gaps > 0) {
      x += widths[i] + slack / gaps;
      slack -= slack / gaps;
    }
  }
}

// ------------------------------------------------------------------ the marks
//
// Drawn rather than blitted, so that their strokes are as thick as this size
// needs them to be.

void ring(adafruit::GFX& eink, int cx, int cy, int r, int weight, unsigned color) {
  const int inner = r - weight;
  for (int y = -r; y <= r; ++y) {
    for (int x = -r; x <= r; ++x) {
      const int d = x * x + y * y;
      if (d <= r * r + r / 2 && d > inner * inner + inner / 2) {
        eink.drawPixel(cx + x, cy + y, color);
      }
    }
  }
}

// O=C=O, with the oxygens hollow.
void co2_mark(adafruit::GFX& eink, const Display::Rect& box, unsigned color) {
  constexpr int r = 5, carbon = 3;
  const int cy = box.y + box.height / 2;
  const int left = box.x + r, right = box.x + box.width - 1 - r;
  const int middle = (left + right) / 2;
  for (const int y : {cy - 3, cy + 2}) {
    eink.fillRect(left + r - 1, y, right - left - 2 * r + 3, 2, color);
  }
  eink.fillCircle(middle, cy, carbon + 1, adafruit::EPD_WHITE);
  eink.fillCircle(middle, cy, carbon, color);
  ring(eink, left, cy, r, 2, color);
  ring(eink, right, cy, r, 2, color);
}

// A thermometer, with graduations so that it does not read as an exclamation
// mark.
void temperature_mark(adafruit::GFX& eink, const Display::Rect& box, unsigned color) {
  constexpr int bulb = 6, stem = 4, weight = 2;
  const int cx = box.x + box.width / 2;
  const int top = box.y + 2;
  const int bulb_y = box.y + box.height - bulb - 1;
  const int height = bulb_y - top;
  eink.fillRoundRect(cx - stem, top, 2 * stem + 1, height, stem, color);
  eink.fillRoundRect(cx - stem + weight, top + weight, 2 * (stem - weight) + 1, height,
                     stem - weight, adafruit::EPD_WHITE);
  eink.fillCircle(cx, bulb_y, bulb, color);
  eink.fillRect(cx - 1, top + height * 2 / 5, 3, height * 3 / 5, color);
  for (int i = 0; i < 3; ++i) {
    eink.fillRect(cx + stem + 3, top + 3 + i * 6, 5, 2, color);
  }
}

// A droplet inside of a gauge. A bare droplet would read as a chance of rain.
void humidity_mark(adafruit::GFX& eink, const Display::Rect& box, unsigned color) {
  const int r = box.width / 2 - 1;
  const int cx = box.x + box.width / 2;
  const int cy = box.y + box.height / 2;
  ring(eink, cx, cy, r, 2, color);
  constexpr int drop = 6;
  const int drop_y = cy + 3;
  const int tip_y = cy - 10;
  eink.fillCircle(cx, drop_y, drop, color);
  for (int y = tip_y; y < drop_y; ++y) {
    const int half = (y - tip_y) * drop / (drop_y - tip_y);
    eink.fillRect(cx - half, y, 2 * half + 1, 1, color);
  }
}

// The only mark that moves, and so the only one that is a field.
void clock_mark(adafruit::GFX& eink, const Display::Rect& box, const Display::Time& time,
                unsigned color) {
  const int r = box.width / 2 - 1;
  const int cx = box.x + box.width / 2;
  const int cy = box.y + box.height / 2;
  ring(eink, cx, cy, r, 2, color);

  // The hour hand creeps, so that it isn't still at 10 when it is 10:59.
  const double hour = (time.hour % 12 + time.minute / 60.0) / 12;
  const double minute = time.minute / 60.0;
  const struct { double turn, length; } hands[] = {{hour, 0.5}, {minute, 0.75}};
  for (const auto& [turn, length] : hands) {
    const double angle = (turn - 0.25) * 2 * std::numbers::pi;
    for (int i = 0; i <= int(length * r); ++i) {
      eink.fillRect(cx + int(std::lround(std::cos(angle) * i)),
                    cy + int(std::lround(std::sin(angle) * i)), 2, 2, color);
    }
  }
}

// ------------------------------------------------------------------ the label

// The clock's label is the date: "10:47 PM" already says that it is the time.
void label_text(Emphasis emphasis, const Display::Date& date, char* out, std::size_t size) {
  static constexpr const char* weekdays[] = {"SUNDAY",   "MONDAY", "TUESDAY", "WEDNESDAY",
                                             "THURSDAY", "FRIDAY", "SATURDAY"};
  static constexpr const char* months[] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN",
                                           "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
  static constexpr const char* labels[kEmphasisCount] = {"CARBON DIOXIDE", "TEMPERATURE",
                                                         "HUMIDITY", "TIME"};
  if (emphasis == Emphasis::Time && date.day_of_week >= 1 && date.day_of_week <= 7 &&
      date.month >= 1 && date.month <= 12) {
    std::snprintf(out, size, "%s, %s %d", weekdays[date.day_of_week - 1],
                  months[date.month - 1], int(date.day));
  } else {
    std::snprintf(out, size, "%s", labels[std::size_t(emphasis)]);
  }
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
                       Emphasis emphasis, Display::Time::Format time_format) {
  ReadoutFit fit{};
  fit.emphasis = emphasis;
  fit.slots[0] = fit_hero(numerals, labels, theme, emphasis, time_format);
  fit_footer(numerals, labels, theme, emphasis, time_format, fit.slots + 1);
  return fit;
}

void draw_chrome(adafruit::EPD& eink, SFT_Font* labels, const Theme& theme,
                 Emphasis emphasis, const Display::Date& date) {
  switch (emphasis) {
    case Emphasis::Co2:
      co2_mark(eink, mark_box, adafruit::EPD_BLACK);
      break;
    case Emphasis::Temperature:
      temperature_mark(eink, mark_box, adafruit::EPD_BLACK);
      break;
    case Emphasis::Humidity:
      humidity_mark(eink, mark_box, adafruit::EPD_BLACK);
      break;
    case Emphasis::Time:
      break;  // its mark moves, so `draw_fields` does it
  }

  eink.drawFastHLine(kMargin, kHeaderRuleY, kContentWidth, adafruit::EPD_DARK);
  eink.drawFastHLine(kMargin, kFooterRuleY, kContentWidth, adafruit::EPD_DARK);

  char label[32];
  label_text(emphasis, date, label, sizeof label);
  // Unlike the values, this may use the digits' own widths.
  dithered_text::Layout layout = layout_for(theme, false);
  layout.letterSpacing = theme.tracking;
  double size = size_for_cap(labels, kLabelCap, layout);
  // The long ones are the likes of "WEDNESDAY, SEP 30".
  Ink ink = measure(labels, label, size, layout);
  while (ink.width() > label_box.width) {
    size *= 0.995 * label_box.width / ink.width();
    ink = measure(labels, label, size, layout);
  }
  const Ink cap = measure(labels, "H", size, layout);
  const int x = label_box.x - ink.left;
  const int y = label_box.y + label_box.height / 2 - (cap.top + cap.bottom) / 2;
  if (eink.getMode() == adafruit::THINKINK_MONO) {
    draw_at(eink, labels, label, size, mono, x, y, layout);
  } else {
    draw_at(eink, labels, label, size, gray, x, y, layout);
  }
}

void draw_fields(adafruit::GFX& eink, SFT_Font* numerals, SFT_Font* labels, const Theme& theme,
                 const ReadoutFit& fit, const SensorReading& data) {
  if (fit.emphasis == Emphasis::Time) {
    eink.fillRect(mark_box.x, mark_box.y, mark_box.width, mark_box.height, adafruit::EPD_WHITE);
    clock_mark(eink, mark_box, data.time, adafruit::EPD_BLACK);
  }

  const dithered_text::Layout number_layout = layout_for(theme, theme.tabularDigits);
  const dithered_text::Layout label_layout = layout_for(theme);
  for (const ValueSlot& slot : fit.slots) {
    const Field field = field_of(data, slot.what);
    const Ink widest = field_ink(numerals, slot.what, slot.size, theme);

    eink.fillRect(slot.box.x, slot.box.y, slot.box.width, slot.box.height, adafruit::EPD_WHITE);

    // Digits of unequal width leave the value narrower than its field. Give it
    // the right side, next to its unit.
    int x;
    if (slot.colon > 0) {
      x = slot.colon - colon_middle(numerals, field.value, slot.size, number_layout);
    } else if (theme.tabularDigits) {
      x = slot.left - widest.left;
    } else {
      x = slot.left + widest.width() - kProportionalPad -
          measure(numerals, field.value, slot.size, number_layout).right;
    }
    const int top = slot.middle - widest.height() / 2;
    const char* const colon =
        slot.what == Emphasis::Time ? std::strchr(field.value, ':') : nullptr;
    if (colon != nullptr && theme.tabularDigits) {
      char hour[sizeof field.value];
      std::snprintf(hour, sizeof hour, "%.*s", int(colon - field.value), field.value);
      char rest[sizeof field.value];
      std::snprintf(rest, sizeof rest, "%s%s%s", dithered_text::kBlankDigitUTF8,
                    dithered_text::kBlankDigitUTF8, colon);
      const int shift = hour_shift(numerals, colon[-1], slot.size, number_layout);
      draw_at(eink, numerals, hour, slot.size, mono, x + shift, top - widest.top, number_layout);
      draw_at(eink, numerals, rest, slot.size, mono, x, top - widest.top, number_layout);
    } else {
      draw_at(eink, numerals, field.value, slot.size, mono, x, top - widest.top, number_layout);
    }

    if (field.unit[0] != '\0') {
      const Ink unit = measure(labels, field.unit, slot.unitSize, label_layout);
      draw_at(eink, labels, field.unit, slot.unitSize, mono, slot.unitLeft - unit.left,
              top + widest.height() - unit.bottom, label_layout);
    }
  }
}

void draw_lines(adafruit::GFX& eink, SFT_Font* font, const FontInfo& font_info,
                const SensorReading& data) {
  char co2[32];
  char* p = appendFixedWidthDigits(co2, std::end(co2), unsigned(data.co2_ppm), 4);
  std::snprintf(p, std::size_t(std::end(co2) - p), " ppm CO₂");

  char temperature_and_time[32];
  char* const end = std::end(temperature_and_time);
  p = appendFixedWidthDigits(temperature_and_time, end, data.temperature.display(), 2);
  p += std::snprintf(p, std::size_t(end - p), "°%c ",
                     data.temperature.unit == Display::Temperature::Unit::Celsius ? 'C' : 'F');
  p = append_hour(p, end, data.time);
  p += std::snprintf(p, std::size_t(end - p), ":%02d", int(data.time.minute));
  if (data.time.format == Display::Time::Format::TwelveHour) {
    std::snprintf(p, std::size_t(end - p), " %s", meridiem(data.time));
  }

  char humidity[32];
  p = appendFixedWidthDigits(humidity, std::end(humidity), data.humidity_percent, 2);
  std::snprintf(p, std::size_t(std::end(humidity) - p), "%% Humidity");

  const dithered_text::TextLine lines[] = {
      {co2, font_info.size},
      {temperature_and_time, font_info.size},
      {humidity, font_info.size},
  };
  const dithered_text::Layout layout{
      .marginX = font_info.marginX,
      .offsetY = font_info.offsetY,
      .extraLeading = font_info.extraLeading,
      .letterSpacing = 0,
      .dither = false,
      .roundUpThreshold = font_info.roundUpThreshold,
      .tabularDigits = true,
      .measureOnly = false,
  };
  dithered_text::render(font, eink.width(), eink.height(), lines, mono,
                        [&](int x, int y, unsigned color) { eink.drawPixel(x, y, color); },
                        layout);
}
