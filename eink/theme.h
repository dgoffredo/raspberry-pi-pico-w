#pragma once

// What the readout looks like, and which measurement it is about.
//
// The font button cycles `themes`. A theme is not a font swap: a typeface
// cannot simply be substituted into a layout tuned for another one, so each
// one carries the three things that have to be remeasured around it -- cap
// heights rather than em sizes, its own ink threshold (in `FontInfo`), and a
// companion weight where the primary face cannot carry a label.

#include <fonts.h>
#include <image2bit.h>

#include <cstddef>
#include <cstdint>

// Which measurement wears the crown. The other three go in the footer strip,
// in this order, minus whichever one is the hero.
enum class Emphasis : std::uint8_t {
  Co2,
  Temperature,
  Humidity,
  Time,
};

inline constexpr std::size_t kEmphasisCount = 4;

// "co2", "temperature", "humidity", "time" -- what the console accepts and
// prints, indexed by the enumerator.
const char* emphasis_name(Emphasis emphasis);

// Parse one of the names above. Returns false and leaves `*out` alone if the
// text is not one of them.
bool parse_emphasis(const char* text, Emphasis* out);

// "CARBON DIOXIDE", "TEMPERATURE", "HUMIDITY", "TIME" -- what the readout's
// header says, which for the clock is replaced by the date.
const char* emphasis_label(Emphasis emphasis);

struct Theme {
  const char* name; // shown by the modal, in this theme's own numerals

  const FontInfo* numerals; // the hero value, its unit, the footer values
  const FontInfo* labels;   // the header; == numerals for a single-face theme

  // Where coverage rounds to ink. One number for the whole theme rather than
  // per face, because that is how the layouts were tuned and approved: a
  // theme's companion weight is chosen to work at the primary's threshold.
  // `FontInfo::roundUpThreshold` is the face's own default, for the callers
  // that draw in a face without a theme around it (the banner, the photo
  // clock).
  float threshold;

  // Cap heights in pixels, not em sizes. Purisa's capitals are 0.78 of its em
  // and Ubuntu's are 0.69, so the same em size is a different-looking label in
  // each. `readout.cpp` converts by rendering an `H` and measuring.
  //
  // These are MAXIMA, not results. The header and the footer are both fitted
  // to their slots, so a theme whose face is wide gets less than it asks for;
  // `show readout fit` prints what each one actually ends up with. They are
  // set high enough that the slot is usually what binds, because the point is
  // for the deemphasized text to be as large as its box allows.
  //
  // `labelCap` is the one that is NOT just a safety limit. Each header is
  // fitted to its own string, and those strings are very different lengths --
  // "HUMIDITY" would take cap 41 where the longest date can only reach 19-24.
  // Left unbounded the header doubles in size between two presses of the same
  // button, which reads as a fault. The ceiling is what keeps the four within
  // sight of each other; the date is the one that cannot reach it.
  float labelCap;
  float unitCap;
  float footerCap;

  // Letterspacing of the header, as a fraction of the em. At label sizes this
  // is what makes a header read as a header.
  float tracking;

  // False only for Purisa, whose digits run 0.352 em ('1') to 0.772 em ('2'):
  // uniformising pads the '1' by 119% and "1187" comes apart into "1 1 8 7".
  // See dithered_text::Layout::tabularDigits.
  bool tabularDigits;
};

inline constexpr std::size_t kThemeCount = 7;
extern const Theme themes[kThemeCount];

// The mode indicator for `emphasis`, or nullptr for the clock, which is drawn
// rather than blitted (there is no clock among the icons).
const Image2Bit* emphasis_icon(Emphasis emphasis);
