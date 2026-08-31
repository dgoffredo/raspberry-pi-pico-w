#include <theme.h>

#include <images.h>

#include <cstring>

namespace {

const char* const emphasis_names[kEmphasisCount] = {"co2", "temperature", "humidity", "time"};

}  // namespace

const char* emphasis_name(Emphasis emphasis) {
  const auto i = std::size_t(emphasis);
  return i < kEmphasisCount ? emphasis_names[i] : "?";
}

bool parse_emphasis(const char* text, Emphasis* out) {
  for (std::size_t i = 0; i < kEmphasisCount; ++i) {
    if (std::strcmp(text, emphasis_names[i]) == 0) {
      *out = Emphasis(i);
      return true;
    }
  }
  return false;
}

const char* emphasis_label(Emphasis emphasis) {
  switch (emphasis) {
    case Emphasis::Co2:
      return "CARBON DIOXIDE";
    case Emphasis::Temperature:
      return "TEMPERATURE";
    case Emphasis::Humidity:
      return "HUMIDITY";
    case Emphasis::Time:
      break;
  }
  return "TIME";
}

const Image2Bit* emphasis_icon(Emphasis emphasis) {
  switch (emphasis) {
    case Emphasis::Co2:
      return &icon_co2;
    case Emphasis::Temperature:
      return &icon_temperature;
    case Emphasis::Humidity:
      return &icon_humidity;
    case Emphasis::Time:
      break;
  }
  // The clock has no icon among the pictures, and FontAwesome's is a
  // different stroke weight from the line art beside it. `readout.cpp` draws
  // one instead.
  return nullptr;
}

// The numbers here were measured, not chosen. See
// .scratch/layouts/out/png/favorites/after/alt-fonts/ for the panel each one
// produces and the reasoning behind each pairing.
const Theme themes[kThemeCount] = {
    {.name = "IBM Plex",
     .numerals = &face_ibm_plex_cond_bold,
     .labels = &face_ibm_plex_sans,
     .threshold = 0.50,
     .labelCap = 27,
     .unitCap = 22,
     .footerCap = 34,
     .tracking = 0.05,
     .tabularDigits = true},

    {.name = "Comic Sans",
     .numerals = &face_comic_sans_bold,
     // Bold throughout: the regular weight is too light at label size, and the
     // firmware ships only the bold.
     .labels = &face_comic_sans_bold,
     .threshold = 0.50,
     .labelCap = 27,
     .unitCap = 21,
     .footerCap = 34,
     // Pulled back: a rounded face opens up fast when letterspaced.
     .tracking = 0.03,
     .tabularDigits = true},

    {.name = "Lato Light",
     .numerals = &face_lato_light,
     // Forced, not chosen: Lato Light at label size loses the crossbars of its
     // T's outright, and "TEMPERATURE" comes out "EMPERAIURE".
     .labels = &face_lato_regular,
     .threshold = 0.45,
     .labelCap = 27,
     .unitCap = 22,
     .footerCap = 34,
     .tracking = 0.06,
     .tabularDigits = true},

    {.name = "Noto Serif",
     .numerals = &face_noto_serif_regular,
     // A serif's hairlines and its bracketed serifs are the first thing the
     // threshold drops, and the lowest threshold here does not save them.
     .labels = &face_noto_serif_bold,
     .threshold = 0.40,
     .labelCap = 27,
     .unitCap = 22,
     .footerCap = 34,
     .tracking = 0.055,
     .tabularDigits = true},

    {.name = "Purisa",
     .numerals = &face_purisa,
     .labels = &face_purisa,
     .threshold = 0.45,
     .labelCap = 27,
     .unitCap = 22,
     .footerCap = 34,
     // Near zero: letterspacing a handwriting face pulls the join apart.
     .tracking = 0.01,
     // The one theme that cannot take a uniform digit advance. Its hero comes
     // out around 61px against 74-82 for the others, because the field has to
     // hold four '2's; that is the price of a 2.2:1 digit-width ratio and no
     // amount of tuning removes it.
     .tabularDigits = false},

    {.name = "Ubuntu Bold",
     .numerals = &face_ubuntu_bold,
     .labels = &face_ubuntu_bold,
     // The highest here: Ubuntu Bold is heavy enough that a lower one clots
     // the counters at footer size.
     .threshold = 0.60,
     .labelCap = 27,
     .unitCap = 21,
     .footerCap = 34,
     .tracking = 0.05,
     .tabularDigits = true},

    {.name = "Arial Black",
     // The most stroke mass available, which is what carries across a room.
     .numerals = &face_arial_black,
     // Its counters close below about 20px, so labels go to Liberation Sans
     // Bold -- metrically Arial, so the pairing is invisible.
     .labels = &face_liberation_sans_bold,
     .threshold = 0.55,
     .labelCap = 27,
     .unitCap = 21,
     .footerCap = 34,
     .tracking = 0.05,
     .tabularDigits = true},
};
