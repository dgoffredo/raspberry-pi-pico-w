#pragma once

// The pictures compiled into the firmware, wrapped in `Image2Bit`. The blobs
// themselves are generated from the files in images/ by add_image(); this
// header is the seam where they become usable, the way fonts.h is for fonts.

#include <image2bit.h>

#include <images/kermit.inc>

inline constexpr Image2Bit kermit{
    .width = kermit_width, .height = kermit_height, .pixels = kermit_pixels};
