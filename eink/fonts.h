#pragma once

// The typefaces compiled into the firmware, one `FontInfo` each.
//
// A face is not a look: the readout pairs two of these -- numerals and labels
// -- into a `Theme` (theme.h), which is what the font button actually cycles.
// Several faces below appear only as a theme's label weight and are never a
// theme in their own right.
//
// Blobs come from add_font() in CMakeLists.txt, subsetted to FONT_TEXT.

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

  // Where coverage rounds to ink, per face. Not a nicety: 0.45 is what keeps
  // Lato Light's T crossbars and 0.60 is what keeps Ubuntu Bold's counters
  // open, and the wrong one ruins either. Carried by every piece of text the
  // face draws.
  float roundUpThreshold;

  // Em size for the theme-name modal, which sets each name in its own face.
  // A per-face number because the names are different lengths and the faces
  // are different widths; see font_select.cpp, which measures them.
  float modalSize;
};

inline const FontInfo face_arial_black{
    .name = "Arial Black", .ttf = font_arial_black,
    .roundUpThreshold = 0.55, .modalSize = 44};

inline const FontInfo face_comic_sans_bold{
    .name = "Comic Sans", .ttf = font_comic_sans_bold,
    .roundUpThreshold = 0.5, .modalSize = 46};

inline const FontInfo face_ibm_plex_cond_bold{
    .name = "IBM Plex", .ttf = font_ibm_plex_cond_bold,
    .roundUpThreshold = 0.5, .modalSize = 50};

inline const FontInfo face_ibm_plex_sans{
    .name = "IBM Plex Sans", .ttf = font_ibm_plex_sans,
    .roundUpThreshold = 0.5, .modalSize = 48};

inline const FontInfo face_lato_light{
    .name = "Lato Light", .ttf = font_lato_light,
    .roundUpThreshold = 0.45, .modalSize = 50};

inline const FontInfo face_lato_regular{
    .name = "Lato Regular", .ttf = font_lato_regular,
    .roundUpThreshold = 0.45, .modalSize = 50};

inline const FontInfo face_liberation_sans_bold{
    .name = "Liberation Sans Bold", .ttf = font_liberation_sans_bold,
    .roundUpThreshold = 0.5, .modalSize = 46};

inline const FontInfo face_noto_serif_bold{
    .name = "Noto Serif Bold", .ttf = font_noto_serif_bold,
    .roundUpThreshold = 0.45, .modalSize = 48};

inline const FontInfo face_noto_serif_regular{
    .name = "Noto Serif", .ttf = font_noto_serif_regular,
    .roundUpThreshold = 0.4, .modalSize = 48};

inline const FontInfo face_purisa{
    .name = "Purisa", .ttf = font_purisa,
    .roundUpThreshold = 0.45, .modalSize = 42};

inline const FontInfo face_ubuntu_bold{
    .name = "Ubuntu Bold", .ttf = font_ubuntu_bold,
    .roundUpThreshold = 0.6, .modalSize = 48};
