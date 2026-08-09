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
  {.name = "Comic Sans",
   .ttf = font_comic_sans_bold,
   .size = 46,
   .marginX = 20,
   .offsetY = 20,
   .extraLeading = 0.5,
   .roundUpThreshold = 0.5},
  {.name = "Lato Light",
   .ttf = font_lato_light,
   .size = 50,
   .marginX = 20,
   .offsetY = 20,
   .extraLeading = 0.5,
   .roundUpThreshold = 0.45},
  {.name = "Noto Serif",
   .ttf = font_noto_serif_regular,
   .size = 48,
   .marginX = 20,
   .offsetY = 20,
   .extraLeading = 0.5,
   .roundUpThreshold = 0.4},
  {.name = "Purisa",
   .ttf = font_purisa,
   .size = 42,
   .marginX = 16,
   .offsetY = 20,
   .extraLeading = 0.5,
   .roundUpThreshold = 0.45},
  {.name = "Ubuntu Bold",
   .ttf = font_ubuntu_bold,
   .size = 48,
   .marginX = 30,
   .offsetY = 30,
   .extraLeading = 0.75,
   .roundUpThreshold = 0.6},
};
