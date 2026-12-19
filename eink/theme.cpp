#include <theme.h>

#include <algorithm>
#include <cctype>
#include <charconv>

namespace {

constexpr const char* emphasis_names[kEmphasisCount] = {"co2", "temperature", "humidity", "time"};
constexpr const char* layout_names[kLayoutCount] = {"header", "lines"};

template <typename Enum, std::size_t N>
bool parse(const char* const (&names)[N], std::string_view text, Enum* out) {
  for (std::size_t i = 0; i < N; ++i) {
    if (text == names[i]) {
      *out = Enum(i);
      return true;
    }
  }
  return false;
}

}  // namespace

const char* emphasis_name(Emphasis emphasis) { return emphasis_names[std::size_t(emphasis)]; }

bool parse_emphasis(std::string_view text, Emphasis* out) {
  return parse(emphasis_names, text, out);
}

const char* layout_name(Layout layout) { return layout_names[std::size_t(layout)]; }

bool parse_layout(std::string_view text, Layout* out) { return parse(layout_names, text, out); }

// Tuned for a 296x152 panel in .scratch/layouts-small.
const Theme themes[kThemeCount] = {
    {.name = "IBM Plex",
     .numerals = &face_ibm_plex_cond_bold,
     .labels = &face_ibm_plex_sans,
     .threshold = 0.50,
     .unitCap = 16,
     .tracking = 0.11,
     .tabularDigits = true},

    {.name = "Comic Sans",
     .numerals = &face_comic_sans_bold,
     .labels = &face_comic_sans_bold,
     .threshold = 0.50,
     .unitCap = 15,
     .tracking = 0.06,
     .tabularDigits = true},

    {.name = "Lato Light",
     .numerals = &face_lato_light,
     // Lato Light at label size loses the crossbars of its T's.
     .labels = &face_lato_regular,
     .threshold = 0.45,
     .unitCap = 16,
     .tracking = 0.13,
     .tabularDigits = true},

    {.name = "Noto Serif",
     .numerals = &face_noto_serif_regular,
     // A serif's hairlines are the first thing the threshold drops.
     .labels = &face_noto_serif_bold,
     .threshold = 0.40,
     .unitCap = 16,
     .tracking = 0.12,
     .tabularDigits = true},

    {.name = "Purisa",
     .numerals = &face_purisa,
     .labels = &face_purisa,
     .threshold = 0.45,
     .unitCap = 16,
     .tracking = 0.02,
     .tabularDigits = false},

    {.name = "Ubuntu Bold",
     .numerals = &face_ubuntu_bold,
     .labels = &face_ubuntu_bold,
     // Heavy enough that a lower threshold clots the counters.
     .threshold = 0.60,
     .unitCap = 15,
     .tracking = 0.10,
     .tabularDigits = true},

    {.name = "Arial Black",
     .numerals = &face_arial_black,
     // Arial Black's counters close at label size.
     .labels = &face_liberation_sans_bold,
     .threshold = 0.55,
     .unitCap = 15,
     .tracking = 0.10,
     .tabularDigits = true},
};

const Theme* find_theme(std::string_view text) {
  std::size_t index;
  const char* const end = text.data() + text.size();
  if (const auto [rest, error] = std::from_chars(text.data(), end, index);
      error == std::errc() && rest == end) {
    return index < kThemeCount ? themes + index : nullptr;
  }

  const Theme* found = nullptr;
  for (const Theme& theme : themes) {
    const std::string_view name = theme.name;
    const bool matches =
        text.size() <= name.size() &&
        std::equal(text.begin(), text.end(), name.begin(), [](unsigned char a, unsigned char b) {
          return std::tolower(a) == std::tolower(b);
        });
    if (!matches) {
      continue;
    }
    if (text.size() == name.size()) {
      return &theme;  // even if another name goes on from here
    }
    if (found != nullptr) {
      return nullptr;
    }
    found = &theme;
  }
  return found;
}
