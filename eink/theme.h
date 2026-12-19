#pragma once

// What the readout looks like, and which measurement it is about.
//
// The font button cycles `themes`. A theme is not a font swap: each one carries
// cap heights rather than em sizes, its own ink threshold, and a companion face
// where the primary one cannot carry a label.

#include <fonts.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

// Which measurement is the big one. The other three go in the footer, in this
// order.
enum class Emphasis : std::uint8_t {
  Co2,
  Temperature,
  Humidity,
  Time,
};

inline constexpr std::size_t kEmphasisCount = 4;

// "co2", "temperature", "humidity", "time", as the console spells them.
const char* emphasis_name(Emphasis emphasis);

// Returns false and leaves `*out` alone if `text` is not one of the names.
bool parse_emphasis(std::string_view text, Emphasis* out);

// Saved in the settings by number, so add to the end.
enum class Layout : std::uint8_t {
  // One large value under a mark and a label, the other three in a row below.
  Header,
  // Three equal lines of text, purely black and white.
  Lines,
};

inline constexpr std::size_t kLayoutCount = 2;

// "header", "lines".
const char* layout_name(Layout layout);
bool parse_layout(std::string_view text, Layout* out);

struct Theme {
  const char* name;

  const FontInfo* numerals;  // the values
  const FontInfo* labels;    // the header and the units; may equal `numerals`

  // Where coverage rounds to ink, for both faces: a companion face is chosen to
  // work at the primary's threshold.
  float threshold;

  // The cap height, in pixels, of the large value's unit.
  float unitCap;

  // Letterspacing of the header, as a fraction of the em.
  float tracking;

  // False only for Purisa, whose digits are too unequal to give them all the
  // same advance. See dithered_text::Layout::tabularDigits.
  bool tabularDigits;
};

inline constexpr std::size_t kThemeCount = 7;
extern const Theme themes[kThemeCount];

// `text` is an index into `themes`, or the beginning of exactly one theme's name,
// in any case. Otherwise, returns null.
const Theme* find_theme(std::string_view text);
