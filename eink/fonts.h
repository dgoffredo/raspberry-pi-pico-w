#pragma once

// The typefaces compiled into the firmware. `Theme` (theme.h) pairs them up;
// several are here only to set a theme's labels.

#include <fonts/arial-black.inc>
#include <fonts/comic-sans-bold.inc>
#include <fonts/ibm-plex-cond-bold.inc>
#include <fonts/ibm-plex-sans.inc>
#include <fonts/lato-light.inc>
#include <fonts/lato-regular.inc>
#include <fonts/liberation-sans-bold.inc>
#include <fonts/noto-serif-bold.inc>
#include <fonts/noto-serif-regular.inc>
#include <fonts/purisa.inc>
#include <fonts/ubuntu-bold.inc>

#include <span>

struct FontInfo {
  const char* name;
  std::span<const unsigned char> ttf;
  float roundUpThreshold;

  // How to set three lines of text in this face, for `Layout::Lines`. The size
  // is also the theme-name modal's. Only a theme's numerals need these.
  float size = 0;
  int marginX = 0;
  int offsetY = 0;
  float extraLeading = 0;
};

inline const FontInfo face_arial_black{
    .name = "Arial Black", .ttf = font_arial_black, .roundUpThreshold = 0.55,
    .size = 31, .marginX = 12, .offsetY = 8};

inline const FontInfo face_comic_sans_bold{
    .name = "Comic Sans", .ttf = font_comic_sans_bold, .roundUpThreshold = 0.5,
    .size = 36, .marginX = 12};

inline const FontInfo face_ibm_plex_cond_bold{
    .name = "IBM Plex", .ttf = font_ibm_plex_cond_bold, .roundUpThreshold = 0.5,
    .size = 38, .marginX = 22};

inline const FontInfo face_ibm_plex_sans{
    .name = "IBM Plex Sans", .ttf = font_ibm_plex_sans, .roundUpThreshold = 0.5};

inline const FontInfo face_lato_light{
    .name = "Lato Light", .ttf = font_lato_light, .roundUpThreshold = 0.45,
    .size = 38, .marginX = 14, .offsetY = 3};

inline const FontInfo face_lato_regular{
    .name = "Lato Regular", .ttf = font_lato_regular, .roundUpThreshold = 0.45};

inline const FontInfo face_liberation_sans_bold{
    .name = "Liberation Sans Bold", .ttf = font_liberation_sans_bold, .roundUpThreshold = 0.5};

inline const FontInfo face_noto_serif_bold{
    .name = "Noto Serif Bold", .ttf = font_noto_serif_bold, .roundUpThreshold = 0.45};

inline const FontInfo face_noto_serif_regular{
    .name = "Noto Serif", .ttf = font_noto_serif_regular, .roundUpThreshold = 0.4,
    .size = 36, .marginX = 18};

inline const FontInfo face_purisa{
    .name = "Purisa", .ttf = font_purisa, .roundUpThreshold = 0.45,
    .size = 32, .marginX = 14};

inline const FontInfo face_ubuntu_bold{
    .name = "Ubuntu Bold", .ttf = font_ubuntu_bold, .roundUpThreshold = 0.6,
    .size = 36, .marginX = 22, .offsetY = 6, .extraLeading = 0.25};
