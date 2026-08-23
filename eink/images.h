#pragma once

// The pictures compiled into the firmware, wrapped in `Image2Bit`. The blobs
// themselves are generated from the files in images/ by add_image(); this
// header is the seam where they become usable, the way fonts.h is for fonts.

#include <image2bit.h>

#include <images/awesome.inc>
#include <images/calibration.inc>
#include <images/ceiling-cat.inc>
#include <images/derposaurus.inc>
#include <images/kermit.inc>

inline constexpr Image2Bit kermit{
    .width = kermit_width, .height = kermit_height, .pixels = kermit_pixels};

inline constexpr Image2Bit ceiling_cat{.width = ceiling_cat_width,
                                       .height = ceiling_cat_height,
                                       .pixels = ceiling_cat_pixels};

// A ruler for finding the panel's weak gate line: see images/README.
inline constexpr Image2Bit calibration{.width = calibration_width,
                                       .height = calibration_height,
                                       .pixels = calibration_pixels};

inline constexpr Image2Bit awesome{
    .width = awesome_width, .height = awesome_height, .pixels = awesome_pixels};

inline constexpr Image2Bit derposaurus{
    .width = derposaurus_width, .height = derposaurus_height, .pixels = derposaurus_pixels};
