#pragma once

// The 4.2" 400x300 black/white panel Adafruit calls "MFGN", driven by an
// SSD1683. Translated from Adafruit's ThinkInk_420_Grayscale4_MFGN, with
// begin() made a coroutine to match this project's drivers.
//
// The panel is constructed 300 x 400 -- gate lines by source lines, the
// controller's own frame -- and then rotated by 1 so callers see 400 wide by
// 300 tall.

#include <adafruit/drivers/SSD1683.h>

namespace adafruit {

// clang-format off

static const uint8_t ti_420mfgn_monofull_init_code[] {
    SSD1683_SW_RESET, 0,           // soft reset
    0xFF, 50,                      // busy wait + 50 ms settle

    SSD1683_DISP_CTRL1, 2,         // display update control
    0x40,                          // control 1: invert the BW RAM's sense
    0x00,                          // control 2

    SSD1683_WRITE_BORDER, 1, 0x05, // border (VBD) waveform

    SSD1683_DATA_MODE, 1, 0x03,    // RAM data entry mode: X and Y increment

    0xFE // end
};

static const uint8_t ti_420mfgn_gray4_init_code[] {
    SSD1683_SW_RESET, 0,           // soft reset
    0xFF, 50,                      // busy wait + 50 ms settle

    SSD1683_DISP_CTRL1, 2,         // display update control
    0x00,                          // control 1
    0x00,                          // control 2

    SSD1683_WRITE_BORDER, 1, 0x03, // border (VBD) waveform

    SSD1683_BOOST_SOFTSTART, 4, 0x8B, 0x9C, 0xA4, 0x0F,

    SSD1683_DATA_MODE, 1, 0x03,    // RAM data entry mode: X and Y increment

    // The analog rails the grayscale waveform below is trimmed for. In the
    // vendor's LUT blob these are the trailing bytes, LUT[227] and
    // LUT[229..232]; the waveform proper is the 227 bytes of
    // ti_420mfgn_gray4_lut_code.
    SSD1683_END_OPTION, 1, 0x07,   // LUT[227]
    SSD1683_GATE_VOLTAGE, 1, 0x17,
    SSD1683_SOURCE_VOLTAGE, 3, 0x41, 0xA8, 0x32, // LUT[229~231]
    SSD1683_WRITE_VCOM, 1, 0x30,   // LUT[232]

    0xFE // end
};

static const uint8_t ti_420mfgn_gray4_lut_code[] = {
    0x32, 227,  0x01, 0x0A, 0x1B, 0x0F, 0x03, 0x01, 0x01, 0x05, 0x0A, 0x01,
    0x0A, 0x01, 0x01, 0x01, 0x05, 0x08, 0x03, 0x02, 0x04, 0x01, 0x01, 0x01,
    0x04, 0x04, 0x02, 0x00, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x01,
    0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x01, 0x0A, 0x1B, 0x0F,
    0x03, 0x01, 0x01, 0x05, 0x4A, 0x01, 0x8A, 0x01, 0x01, 0x01, 0x05, 0x48,
    0x03, 0x82, 0x84, 0x01, 0x01, 0x01, 0x84, 0x84, 0x82, 0x00, 0x01, 0x01,
    0x01, 0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00,
    0x01, 0x01, 0x01, 0x0A, 0x1B, 0x8F, 0x03, 0x01, 0x01, 0x05, 0x4A, 0x01,
    0x8A, 0x01, 0x01, 0x01, 0x05, 0x48, 0x83, 0x82, 0x04, 0x01, 0x01, 0x01,
    0x04, 0x04, 0x02, 0x00, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x01,
    0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x01, 0x8A, 0x1B, 0x8F,
    0x03, 0x01, 0x01, 0x05, 0x4A, 0x01, 0x8A, 0x01, 0x01, 0x01, 0x05, 0x48,
    0x83, 0x02, 0x04, 0x01, 0x01, 0x01, 0x04, 0x04, 0x02, 0x00, 0x01, 0x01,
    0x01, 0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00,
    0x01, 0x01, 0x01, 0x8A, 0x9B, 0x8F, 0x03, 0x01, 0x01, 0x05, 0x4A, 0x01,
    0x8A, 0x01, 0x01, 0x01, 0x05, 0x48, 0x03, 0x42, 0x04, 0x01, 0x01, 0x01,
    0x04, 0x04, 0x42, 0x00, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x01,
    0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00,
    0x00,
    0xFE // end
};

// clang-format on

class ThinkInk_420_Grayscale4_MFGN : public SSD1683 {
 public:
  ThinkInk_420_Grayscale4_MFGN(async_context_t* ctx, const EPD::Pins& pins)
      : SSD1683(300, 400, ctx, pins) {}

  picoro::Coroutine<void> begin(thinkinkmode_t mode = THINKINK_MONO) {
    co_await SSD1683::begin();

    setInkMode(mode);

    // Landscape: 400 wide by 300 tall.
    setRotation(1);
    default_refresh_delay = 9000;

    co_await powerDown();
  }

  // Everything that distinguishes the two ink modes -- and nothing that does
  // not, so a caller can switch modes mid-drawing without disturbing the
  // rotation or having to `co_await` anything. See `EPD::setInkMode`.
  void setInkMode(thinkinkmode_t mode) override {
    inkmode = mode; // Preserve ink mode for ImageReader or others

    if (mode == THINKINK_GRAYSCALE4) {
      // Two bits per pixel, split across the two RAM banks: the black layer is
      // bit 0 (bank 1 / 0x24) and the color layer is bit 1 (bank 2 / 0x26).
      setColorBuffer(1, true);
      setBlackBuffer(0, true);

      _epd_init_code = ti_420mfgn_gray4_init_code;
      _epd_lut_code = ti_420mfgn_gray4_lut_code;

      layer_colors[EPD_WHITE] = 0b00;
      layer_colors[EPD_BLACK] = 0b11;
      layer_colors[EPD_RED] = 0b01;
      layer_colors[EPD_GRAY] = 0b10;
      layer_colors[EPD_LIGHT] = 0b01;
      layer_colors[EPD_DARK] = 0b10;

      // Display with the LUT we just wrote, rather than reloading the OTP one.
      _display_update_val = 0xCF;
    } else if (mode == THINKINK_MONO) {
      _epd_init_code = ti_420mfgn_monofull_init_code;
      setColorBuffer(0, true); // layer 0 uninverted
      setBlackBuffer(0, true); // only one buffer

      layer_colors[EPD_WHITE] = 0b00;
      layer_colors[EPD_BLACK] = 0b01;
      layer_colors[EPD_RED] = 0b01;
      layer_colors[EPD_GRAY] = 0b01;
      layer_colors[EPD_LIGHT] = 0b00;
      layer_colors[EPD_DARK] = 0b01;

      // No LUT of our own: the update value below fetches the panel's, and
      // leaving the grayscale one installed would upload 227 bytes for
      // nothing on the way back from THINKINK_GRAYSCALE4.
      _epd_lut_code = nullptr;

      // Load temperature, load the OTP waveform, display.
      _display_update_val = 0xF7;
    }
  }
};

}  // namespace adafruit
