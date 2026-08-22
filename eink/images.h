#pragma once

// The pictures compiled into the firmware, wrapped in `Image2Bit`. The blobs
// themselves are generated from the files in images/ by add_image(); this
// header is the seam where they become usable, the way fonts.h is for fonts.

#include <image2bit.h>

#include <images/ceiling-cat.inc>
#include <images/kermit.inc>

inline constexpr Image2Bit kermit{
    .width = kermit_width, .height = kermit_height, .pixels = kermit_pixels};

inline constexpr Image2Bit ceiling_cat{.width = ceiling_cat_width,
                                       .height = ceiling_cat_height,
                                       .pixels = ceiling_cat_pixels};
