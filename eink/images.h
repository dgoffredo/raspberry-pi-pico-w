#pragma once

// The pictures compiled into the firmware, wrapped in `Image2Bit`. The blobs
// themselves are generated from the files in images/ by add_image(); this
// header is the seam where they become usable, the way fonts.h is for fonts.

#include <image2bit.h>

#include <images/awesome.inc>
#include <images/calibration.inc>
#include <images/ceiling-cat.inc>
#include <images/derposaurus.inc>
#include <images/icon-co2.inc>
#include <images/icon-humidity.inc>
#include <images/icon-temperature.inc>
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

// The readout's mode indicators, 60x60 line art. Sixty pixels is a floor: at
// 48 the molecule loses its bonds and its hollow centre and reads as two dots,
// which is what keeps the header band the height it is. Drawn as grayscale
// chrome, never as mono text -- line this thin does not survive a threshold.
//
// Sources are Noun Project SVGs (noun-carbon-dioxide-15244,
// noun-temperature-1979336, noun-hygrometer-3983382), rasterized at high
// density and downsampled; their attribution band is cropped off, so the
// attribution lives here.
inline constexpr Image2Bit icon_co2{
    .width = icon_co2_width, .height = icon_co2_height, .pixels = icon_co2_pixels};

inline constexpr Image2Bit icon_temperature{.width = icon_temperature_width,
                                            .height = icon_temperature_height,
                                            .pixels = icon_temperature_pixels};

inline constexpr Image2Bit icon_humidity{.width = icon_humidity_width,
                                         .height = icon_humidity_height,
                                         .pixels = icon_humidity_pixels};
