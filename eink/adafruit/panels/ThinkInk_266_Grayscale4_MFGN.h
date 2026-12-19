#pragma once

#include <adafruit/drivers/SSD1680.h>

#include <cstring>

namespace adafruit {

// clang-format off

// NOTE: non-const so the border byte (index kGray4BorderIndex) can be patched
// at runtime for the edge-noise diagnostic. See setBorderByte().
static uint8_t ti_266mfgn_gray4_init_code[] {
    SSD1680_SW_RESET, 0, // soft reset
    0xFF, 100,          // busy wait
    SSD1680_DRIVER_CONTROL, 3, 0x27, 0x01, 0x00, // Driver output
    SSD1680_DATA_MODE, 1, 0x03, // Ram data entry mode
    // Border (VBD) waveform. Values tested against the dithered-text layout:
    //   0x04 = Adafruit original ("follow-LUT"); noisy edge speckle in gray4.
    //   0xC0 = HiZ/float: cleanest edge, no ripple, but faint & may drift long-term.
    //   0x60 = fixed VSL: uniform, drift-free, but a subtle settling ripple.
    //   0x40 = fixed VSS: untested with text — candidate for uniform w/o ripple.
    SSD1680_WRITE_BORDER, 1, 0x60, // <-- active choice

    SSD1680_SET_RAMXCOUNT, 1, 1,
    SSD1680_SET_RAMYCOUNT, 2, 0, 0,

    0x3F, 1, 0x22, // ???
    SSD1680_GATE_VOLTAGE, 1, 0x17, // Set gate voltage
    SSD1680_SOURCE_VOLTAGE, 3, 0x41, 0xAE, 0x32,   // Set source voltage
    SSD1680_WRITE_VCOM, 1, 0x28,   // Vcom Voltage

    0xFE // EOM
};

static const uint8_t ti_266mfgn_monopart_init_code[] {
  SSD1680_SW_RESET, 0, // soft reset
    0xFF, 20,          // busy wait
    SSD1680_DRIVER_CONTROL, 3, 0x27, 0x01, 0x00, // Driver output
    SSD1680_DATA_MODE, 1, 0x03, // Ram data entry mode
    SSD1680_DISP_CTRL1, 2, 0x00, 0x80, // Display update

    SSD1680_SET_RAMXCOUNT, 1, 1,
    SSD1680_SET_RAMYCOUNT, 2, 0, 0,
    SSD1680_WRITE_BORDER, 1, 0x05, // border color

    0x3F, 1, 0x22, // ???
    SSD1680_GATE_VOLTAGE, 1, 0x17, // Set gate voltage
    SSD1680_SOURCE_VOLTAGE, 3, 0x41, 0x00, 0x32,   // Set source voltage
    SSD1680_WRITE_VCOM, 1, 0x36,   // Vcom Voltage
    0xFE // EOM
};

static const uint8_t ti_266mfgn_monofull_init_code[] {
  SSD1680_SW_RESET, 0, // soft reset
    0xFF, 20,          // busy wait
    SSD1680_DRIVER_CONTROL, 3, 0x27, 0x01, 0x00, // Driver output
    SSD1680_DATA_MODE, 1, 0x03, // Ram data entry mode
    SSD1680_DISP_CTRL1, 2, 0x00, 0x80, // Display update

    SSD1680_SET_RAMXCOUNT, 1, 1,
    SSD1680_SET_RAMYCOUNT, 2, 0, 0,
    SSD1680_WRITE_BORDER, 1, 0x05, // border color

    SSD1680_DISP_CTRL2, 1, 0x20, // read LUT?
    SSD1680_TEMP_CONTROL, 1, 0x80, // read temp

    0xFE
};



static const uint8_t ti_266mfgn_monofull_lut_code[] = {
  0x32, 153,
  0x80, 0x66, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x40, 0x0, 0x0, 0x0,
  0x10, 0x66, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x20, 0x0, 0x0, 0x0,
  0x80, 0x66, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x40, 0x0, 0x0, 0x0,
  0x10, 0x66, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x20, 0x0, 0x0, 0x0,
  0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
  0x0, 0x0, 0x0, 0x0, 0x14, 0x8, 0x0, 0x0,
  0x0, 0x0, 0x1, 0xA, 0xA, 0x0, 0xA, 0xA,
  0x0, 0x1, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
  0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
  0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
  0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
  0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
  0x0, 0x0, 0x0, 0x0, 0x14, 0x8, 0x0, 0x1,
  0x0, 0x0, 0x1, 0x0, 0x0, 0x0, 0x0, 0x0,
  0x0, 0x1, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
  0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
  0x44, 0x44, 0x44, 0x44, 0x44, 0x44, 0x0, 0x0, 0x0,
  0xFE
};

static const uint8_t ti_266mfgn_monopart_lut_code[] = {
  0xFE // EOM
};

// The SSD1680's waveform register is 153 bytes: five rows of voltages (60),
// twelve groups of timings (84), frame rates (6), and gate scan options (3).
// Adafruit_EPD's table for this panel is 233 bytes. Its frame rates are 80 bytes
// late, off the end, so the controller saw zeros, which the datasheet does not
// define, and a refresh took 13 seconds instead of 3. This is the same waveform
// with the frame rates in their place, as in CircuitPython's adafruit_ssd1680.
//
// G0 drives each tone in advance by the opposite of what G2 will, so that the
// net charge is zero. G1 is the flashing: all ink and then all paper, twice.
// Only G2 differs between the tones in the end: 0, 2, 7, or 27 frames.
//
// "inline" rather than "static" so that `setGrayFlashes` and `setInkMode` agree
// on which one they mean, whichever source files they are compiled in.
inline uint8_t ti_266mfgn_gray4_lut_code[] = {
  0x32, 153,
  0x00, 0x60, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // VS L0, white
  0x20, 0x60, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // VS L1, light
  0x28, 0x60, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // VS L2, dark
  0x2A, 0x60, 0x15, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // VS L3, black
  0x00, 0x90, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // VS L4, VCOM
  0x00, 0x02, 0x00, 0x05, 0x14, 0x00, 0x00, // G0
  0x1E, 0x1E, 0x00, 0x00, 0x00, 0x00, 0x01, // G1
  0x00, 0x02, 0x00, 0x05, 0x14, 0x00, 0x00, // G2
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // G3
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // G4
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // G5
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // G6
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // G7
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // G8
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // G9
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // G10
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // G11
  0x24, 0x22, 0x22, 0x22, 0x23, 0x32, // FR: 50 Hz, but 100 Hz for G1
  0x00, 0x00, 0x00, // XON

  0xFE // EOM
};

// clang-format on

class ThinkInk_266_Grayscale4_MFGN : public SSD1680 {
 public:
  ThinkInk_266_Grayscale4_MFGN(async_context_t* ctx, const EPD::Pins& pins)
      : SSD1680(296, 152, ctx, pins) {}

  // Index of the WRITE_BORDER argument byte in ti_266mfgn_gray4_init_code.
  static constexpr int kGray4BorderIndex = 14;

  // Patch the grayscale border (VBD) waveform byte. Takes effect on the next
  // display(), since display()->powerUp() resends the init list. Diagnostic
  // helper for hunting the edge-noise border value.
  void setBorderByte(uint8_t v) {
    ti_266mfgn_gray4_init_code[kGray4BorderIndex] = v;
  }

  // How many times a grayscale refresh flashes the panel, 1 or 2. It balances
  // charge either way, but flashes are also what clears ghosts. One saves 0.6
  // seconds.
  static int grayFlashes() { return ti_266mfgn_gray4_lut_code[kGray4FlashIndex] + 1; }
  static void setGrayFlashes(int flashes) {
    ti_266mfgn_gray4_lut_code[kGray4FlashIndex] = uint8_t(flashes - 1);
  }
  // The repeat count of G1, after the command, its length, the voltages, and G0.
  static constexpr int kGray4FlashIndex = 2 + 5 * 12 + 7 + 6;

  // The flush-stripped grayscale LUT above paints 4 levels from a white
  // baseline with no flash; the normal LUT is the full flushing refresh. Only
  // meaningful in GRAYSCALE4.
  // void begin(thinkinkmode_t mode = THINKINK_GRAYSCALE4) {
  picoro::Coroutine<void> begin(thinkinkmode_t mode = THINKINK_MONO) {
    co_await SSD1680::begin();

    setInkMode(mode);

    setRotation(0);

    co_await powerDown();
  }

  // Everything that distinguishes the two ink modes -- and nothing that does
  // not, so a caller can switch modes mid-drawing without disturbing the
  // rotation or having to `co_await` anything. See `EPD::setInkMode`.
  //
  // With one exception: this panel's two modes use opposite polarity in
  // `buffer1` (paper is 0 in grayscale and 1 in mono), so switching between
  // them inverts it. That keeps paper paper and ink ink, which is what lets a
  // mono differential update follow a grayscale refresh: the baseline has to
  // say, in mono's terms, what is on the glass. The two middle tones have no
  // mono encoding. Light comes out as ink and dark as paper, which is harmless
  // for as long as nothing is drawn over them.
  //
  // It also marks the pixels that hold a middle tone, for partial updates to
  // leave alone until something is drawn there; see `SSD1680::anyProtected`.
  // So the switch to mono belongs after the grayscale refresh, not before.
  // White and black are not marked. Left alone, white turns grainy.
  //
  // Going the other way `buffer2` is stale, so a grayscale picture has to
  // start from a cleared buffer.
  void setInkMode(thinkinkmode_t mode) override {
    const bool was_inverted = blackInverted;
    inkmode = mode; // Preserve ink mode for ImageReader or others

    // Column offset ("colstart" in CircuitPython) into the controller's source
    // RAM. Newer revisions of the SSD1680 on these panels shift the visible
    // window, so leaving this at 0 leaves an unaddressed strip of controller RAM
    // that shows power-on garbage as edge noise (thickest along the bottom).
    // Units are bytes (8 px each), i.e. this is CircuitPython's colstart / 8.
    // If a band remains, adjust: try 2, then 3 (positive shifts the written
    // window toward the bottom). See adafruit forums viewtopic.php?t=221744.
    // NOTE: this is the GRAYSCALE4 value. Mono wants 0 (offset 1 leaves the top
    // 8px strip unaddressed -> black bar); overridden in the mono branch below.
    _xram_offset = 1;

    if (mode == THINKINK_GRAYSCALE4) {
      setColorBuffer(1, false); // layer 0 inverted
      setBlackBuffer(0, false); // layer 1 inverted

      _epd_init_code = ti_266mfgn_gray4_init_code;
      _epd_lut_code = ti_266mfgn_gray4_lut_code;

      layer_colors[EPD_WHITE] = 0b00;
      layer_colors[EPD_BLACK] = 0b11;
      layer_colors[EPD_RED] = 0b01;
      layer_colors[EPD_GRAY] = 0b10;
      layer_colors[EPD_LIGHT] = 0b01;
      layer_colors[EPD_DARK] = 0b10;

      _display_update_val = 0xC7;
      default_refresh_delay = 3000;
    } else if (mode == THINKINK_MONO) {
      _xram_offset = 0; // mono maps the visible window from byte 0 (no top bar)
      _epd_init_code = ti_266mfgn_monofull_init_code;
      // No LUT of our own; the update value below fetches the panel's. This
      // also drops the grayscale LUT on the way back from THINKINK_GRAYSCALE4.
      _epd_lut_code = nullptr;
      //_epd_lut_code = ti_266mfgn_monofull_lut_code;
      //_epd_partial_init_code = ti_266mfgn_monopart_init_code;
      //_epd_partial_lut_code = ti_266mfgn_monopart_lut_code;
      // No mono color has its color bit set, so drawing clears `buffer2`.
      setColorBuffer(1, false);
      setBlackBuffer(0, true);

      layer_colors[EPD_WHITE] = 0b00;
      layer_colors[EPD_BLACK] = 0b01;
      layer_colors[EPD_RED] = 0b01;
      layer_colors[EPD_GRAY] = 0b01;
      layer_colors[EPD_LIGHT] = 0b00;
      layer_colors[EPD_DARK] = 0b01;

      _display_update_val = 0xF4;
      default_refresh_delay = 1000;
    }

    if (blackInverted != was_inverted) {
      if (mode == THINKINK_MONO) {
        // The two buffers agree on white and on black, and differ on the rest.
        for (uint32_t i = 0; i < buffer2_size; ++i) {
          buffer2[i] ^= buffer1[i];
        }
      }
      for (uint32_t i = 0; i < buffer1_size; ++i) {
        buffer1[i] = ~buffer1[i];
      }
    }
  }
};

}  // namespace adafruit
