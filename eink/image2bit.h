#pragma once

// A picture in the panel's own currency: two bits per pixel, four gray levels,
// 0 = paper and 3 = ink -- the same scale `dithered_text.h` dithers onto.
//
// The pixel data is generated from an image file at build time; see
// cmake/AddImage.cmake and images.h.
struct Image2Bit {
  int width;
  int height;
  const unsigned char* pixels;

  // Bytes per row: four pixels to a byte, each row starting on a byte
  // boundary. Matches the packing in tools/image2bit.py.
  constexpr int stride() const { return (width + 3) / 4; }

  // The level, 0..3, of one pixel. Anything outside the picture reads as
  // paper, so a caller may sample freely around the edges.
  constexpr unsigned level(int x, int y) const {
    if (x < 0 || y < 0 || x >= width || y >= height) {
      return 0;
    }
    return (pixels[y * stride() + x / 4] >> (6 - 2 * (x % 4))) & 0x3;
  }
};

