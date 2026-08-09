#pragma once

#include <fonts/comic-sans-bold.inc>
#include <fonts/ubuntu-bold.inc>
#include <fonts/lato-light.inc>
#include <fonts/purisa.inc>
#include <fonts/noto-serif-regular.inc>

#include <span>

struct FontInfo {
  const char* name;
  std::span<const unsigned char> ttf;
  float size;
  int marginX;
  int offsetY;
  float extraLeading;
  float roundUpThreshold;
};

inline
const FontInfo fonts[] = {
  {.name = "Comic Sans", .ttf = font_comic_sans_bold, .size = 46, .marginX = 20, .offsetY = 20, .extraLeading = 0.5, .roundUpThreshold = 0.5},
  {.name = "Lato Light", .ttf = font_lato_light, .size = 48, .marginX = 20, .offsetY = 20, .extraLeading = 0.5, .roundUpThreshold = 0.45},
  {.name = "Noto Serif", .ttf = font_noto_serif_regular, .size = 36, .marginX = 18, .offsetY = 0, .extraLeading = 0, .roundUpThreshold = 0.4}, // TODO
  {.name = "Purisa", .ttf = font_purisa, .size = 32, .marginX = 14, .offsetY = 0, .extraLeading = 0, .roundUpThreshold = 0.45}, // TODO
  {.name = "Ubuntu Bold", .ttf = font_ubuntu_bold, .size = 36, .marginX = 22, .offsetY = 6, .extraLeading = 0.25, .roundUpThreshold = 0.6}, // TODO
};
