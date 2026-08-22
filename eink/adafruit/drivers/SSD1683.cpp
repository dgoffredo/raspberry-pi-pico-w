#include <adafruit/drivers/SSD1683.h>
#include <adafruit/HAL.h>

#include <hardware/sync.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace adafruit {

// clang-format off

// Adafruit's stock SSD1683 init. Panels normally supply their own via
// `_epd_init_code`; this is what powerUp() falls back to.
const uint8_t ssd1683_default_init_code[] {
    SSD1683_SW_RESET, 0,           // 0x12 - Software reset
    0xFF, 50,                      // busy wait + 50 ms settle

    SSD1683_DISP_CTRL1, 2,         // 0x21 - Display update control
    0x40,                          // Display update control 1
    0x00,                          // Display update control 2

    SSD1683_WRITE_BORDER, 1, 0x05, // 0x3C - Border waveform control

    SSD1683_DATA_MODE, 1, 0x03,    // 0x11 - RAM data entry mode: X and Y both
                                   //        increment, X-direction counter

    SSD1683_TEMP_CONTROL, 1, 0x80, // 0x18 - use the internal temperature sensor

    0xFE                           // end
};

// clang-format on

SSD1683::SSD1683(int width, int height, async_context_t* ctx,
                 const EPD::Pins& pins)
    : EPD(width, height, ctx, pins) {
  _init();
}

SSD1683::~SSD1683() {
  std::free(_prev_buffer);
}

uint16_t SSD1683::sourceBytes() const {
  const uint16_t h = HEIGHT;
  return (h + 7) / 8;
}

void SSD1683::_init() {
  buffer1_size = uint32_t(sourceBytes()) * uint32_t(WIDTH);
  buffer2_size = buffer1_size;

  // Zeroed, not merely allocated: in the panels' mono mode both the black and
  // the color layer point at buffer1, so nothing ever writes buffer2 -- yet
  // display() still streams it into the second RAM bank, where uninitialized
  // heap would paint noise.
  buffer1 = (uint8_t*)std::calloc(buffer1_size, 1);
  if (buffer1 == nullptr) {
    std::printf("Error: unable to allocate %d bytes for buffer1.\n", int(buffer1_size));
    for (;;) {
      __wfe();
    }
  }
  buffer2 = (uint8_t*)std::calloc(buffer2_size, 1);
  if (buffer2 == nullptr) {
    std::printf("Error: unable to allocate %d bytes for buffer2.\n", int(buffer2_size));
    for (;;) {
      __wfe();
    }
  }
}

/**************************************************************************/
/*!
    @brief wait for busy signal to end
*/
/**************************************************************************/
picoro::Coroutine<void> SSD1683::busy_wait() {
  co_await waitForBusyLow();
}

/**************************************************************************/
/*!
    @brief begin communication with and set up the display.
*/
/**************************************************************************/
picoro::Coroutine<void> SSD1683::begin() {
  co_await EPD::begin();
  setBlackBuffer(0, true);  // black defaults to inverted
  setColorBuffer(1, false); // red defaults to un inverted
  co_await powerDown();
}

/**************************************************************************/
/*!
    @brief signal the display to update
*/
/**************************************************************************/
picoro::Coroutine<void> SSD1683::update() {
  uint8_t buf[1];

  buf[0] = _display_update_val; // varies for mono vs gray4 mode
  EPD_command(SSD1683_DISP_CTRL2, buf, 1);

  EPD_command(SSD1683_MASTER_ACTIVATE);
  co_await busy_wait();
}

/**************************************************************************/
/*!
    @brief start up the display
*/
/**************************************************************************/
picoro::Coroutine<void> SSD1683::powerUp() {
  uint8_t buf[3];

  co_await hardwareReset();
  co_await picoro::sleep_for(_ctx, std::chrono::milliseconds(100));
  co_await busy_wait();

  const uint8_t* init_code = ssd1683_default_init_code;
  if (_epd_init_code != NULL) {
    init_code = _epd_init_code;
  }
  co_await EPD_commandList(init_code);

  // Address the whole frame: every source byte, every gate line.
  setRAMWindow(0, 0, sourceBytes() - 1, WIDTH - 1);

  // Set LUT (if we have one)
  if (_epd_lut_code) {
    co_await EPD_commandList(_epd_lut_code);
  }

  // Driver output control: MUX = number of gate lines, as A[8:0] + 1.
  buf[0] = (WIDTH - 1);
  buf[1] = (WIDTH - 1) >> 8;
  buf[2] = 0x00;
  EPD_command(SSD1683_DRIVER_CONTROL, buf, 3);
}

/**************************************************************************/
/*!
    @brief wind down the display
*/
/**************************************************************************/
picoro::Coroutine<void> SSD1683::powerDown() {
  uint8_t buf[1];

  // Deep sleep. Coming back out of it takes a hardware reset, which powerUp()
  // does unconditionally.
  buf[0] = 0x01;
  EPD_command(SSD1683_DEEP_SLEEP, buf, 1);
  co_await picoro::sleep_for(_ctx, std::chrono::milliseconds(100));

  // Boards with a switched regulator (the eInk Friend) can go further and cut
  // the panel's power altogether. Boards that wire the panel directly cannot,
  // and deep sleep is as far down as they go.
  if (haveEnablePin()) {
    gpio_put(unsigned(_enable_pin), 0);
  }
}

/**************************************************************************/
/*!
    @brief record the current framebuffer as the differential-update baseline
*/
/**************************************************************************/
void SSD1683::snapshotDisplayed() {
  if (_prev_buffer == nullptr) {
    _prev_buffer = (uint8_t*)std::malloc(buffer1_size);
  }
  if (_prev_buffer != nullptr) {
    std::memcpy(_prev_buffer, buffer1, buffer1_size);
  }
}

/**************************************************************************/
/*!
    @brief render the partial waveform into command 0x32's 227 bytes

    The black/white layout (datasheet Figure 6-7) is five 42-byte LUT blocks --
    LUTC, LUTWW, LUTBW, LUTWB, LUTBB -- each holding six groups of seven bytes:

        +0  RP[n]              repeat count for the group
        +1  VS[nA]<<6 | TP[nA] phase A: source level and length in frames
        +2  VS[nB]<<6 | TP[nB]
        +3  VS[nC]<<6 | TP[nC]
        +4  VS[nD]<<6 | TP[nD]
        +5  SR[nAB]            state repeat for phases A and B
        +6  SR[nCD]

    followed by padding, the frame rate at 224, and gate-scan flags at 225-226.

    Every LUT shares one timing skeleton and differs only in its VS levels --
    that is how the vendor's own grayscale waveform for this panel is built,
    and the phases have to line up across LUTs for the frame counter to mean
    the same thing everywhere. VS 00 holds the source at VSS, which against
    VCOM at DC is no net field: that is how a pixel is told to stay put.
*/
/**************************************************************************/
void SSD1683::buildPartialLUT(uint8_t lut[227]) const {
  // Source levels are the datasheet's Table 6-6: 0 is VSS (with VCOM at DC, no
  // net drive), 1 is VSH1, 2 is VSL. Decoding the panel's own grayscale LUT
  // shows VSH1 pushes this glass toward black and VSL toward white.
  enum { LUTC, LUTWW, LUTBW, LUTWB, LUTBB, kNumLUTs };

  const PartialWaveform& w = partial_waveform;

  std::memset(lut, 0, 227);

  // Phase A drives, phase B settles, phases C and D are skipped (TP = 0).
  const uint8_t drive = w.drive_frames & 0x3F;
  const uint8_t settle = w.settle_frames & 0x3F;

  const uint8_t level[kNumLUTs] = {
      uint8_t(w.level_c & 0x3), uint8_t(w.level_ww & 0x3), uint8_t(w.level_bw & 0x3),
      uint8_t(w.level_wb & 0x3), uint8_t(w.level_bb & 0x3),
  };

  for (int i = 0; i < kNumLUTs; ++i) {
    uint8_t* const group = lut + i * 42; // group 0 of this LUT
    group[0] = w.repeat; // RP[0]
    group[1] = uint8_t(level[i] << 6 | drive); // phase A
    group[2] = uint8_t(settle); // phase B: source at VSS while the pixel settles
    group[5] = 1; // SR[0AB]
    group[6] = 1; // SR[0CD]
    // Groups 1 through 5 stay zeroed, so RP = 0 skips them.
  }

  lut[224] = w.frame_rate;
  // 225 and 226 (XON) stay zero: normal gate scan, no all-gates-on phases.
}

/**************************************************************************/
/*!
    @brief flash-free differential update of the mono framebuffer

    Assumes _prev_buffer holds the image currently on the glass. Loads the old
    image into the "red" bank (0x26) and the new one into the black/white bank
    (0x24), and lets the per-pixel waveform selection do the rest. Falls back
    to a full refresh when there is no baseline to diff against.
*/
/**************************************************************************/
picoro::Coroutine<void> SSD1683::displayPartial(bool sleep) {
  co_await displayPartial(0, 0, width(), height(), sleep);
}

void SSD1683::panelBounds(int x, int y, int w, int h, uint16_t* gate_first,
                          uint16_t* gate_last, uint16_t* byte_first,
                          uint16_t* byte_last) const {
  int gate_lo = WIDTH, gate_hi = -1, source_lo = HEIGHT, source_hi = -1;

  // Every corner, because a rotation can swap the axes and reverse either one.
  for (const auto& [px, py] : {std::pair{x, y},
                              std::pair{x + w - 1, y},
                              std::pair{x, y + h - 1},
                              std::pair{x + w - 1, y + h - 1}}) {
    int rx = px;
    int ry = py;
    switch (getRotation()) { // the transform from EPD::drawPixel
      case 1:
        std::swap(rx, ry);
        rx = WIDTH - rx - 1;
        break;
      case 2:
        rx = WIDTH - rx - 1;
        ry = HEIGHT - ry - 1;
        break;
      case 3:
        std::swap(rx, ry);
        ry = HEIGHT - ry - 1;
        break;
    }
    const int gate = WIDTH - 1 - rx;
    gate_lo = std::min(gate_lo, gate);
    gate_hi = std::max(gate_hi, gate);
    source_lo = std::min(source_lo, ry);
    source_hi = std::max(source_hi, ry);
  }

  *gate_first = uint16_t(std::clamp(gate_lo, 0, WIDTH - 1));
  *gate_last = uint16_t(std::clamp(gate_hi, 0, WIDTH - 1));
  // Outward to whole bytes: the source axis is addressed 8 pixels at a time.
  *byte_first = uint16_t(std::clamp(source_lo, 0, HEIGHT - 1) / 8);
  *byte_last = uint16_t(std::clamp(source_hi, 0, HEIGHT - 1) / 8);
}

void SSD1683::writeRAMWindowToEPD(const uint8_t* framebuffer, uint8_t location, bool invert,
                                  uint16_t gate_first, uint16_t gate_last,
                                  uint16_t byte_first, uint16_t byte_last) {
  writeRAMCommand(location);
  dcHigh();
  for (uint16_t gate = gate_first; gate <= gate_last; ++gate) {
    const uint8_t* row = framebuffer + std::size_t(gate) * sourceBytes();
    for (uint16_t byte = byte_first; byte <= byte_last; ++byte) {
      SPItransfer(invert ? uint8_t(~row[byte]) : row[byte]);
    }
  }
  csHigh();
}

picoro::Coroutine<void> SSD1683::displayPartial(int x, int y, int w, int h, bool sleep) {
  if (_prev_buffer == nullptr) {
    // Nothing to diff against; lay down a baseline the honest way. Note that
    // this refreshes the whole screen, window or not: without a baseline there
    // is no way to leave the rest of it alone.
    co_await display(sleep);
    snapshotDisplayed();
    co_return;
  }

  uint16_t gate_first, gate_last, byte_first, byte_last;
  panelBounds(x, y, w, h, &gate_first, &gate_last, &byte_first, &byte_last);

  co_await powerUp();

  uint8_t buf[3];

  // Both banks have to reach the waveform selector. The mono init code that
  // powerUp() just replayed sets 0x40 here, which bypasses one of them.
  buf[0] = partial_waveform.ram_option;
  buf[1] = 0x00;
  EPD_command(SSD1683_DISP_CTRL1, buf, 2);

  // A hand-built differential waveform, and the rails it swings between. Only
  // when asked for: by default `update_val` tells the panel to load its own,
  // and writing these would just be overridden by that load anyway. The
  // datasheet is explicit that whichever came last wins.
  if (!partial_waveform.use_otp_waveform) {
    uint8_t lut[227];
    buildPartialLUT(lut);
    EPD_command(SSD1683_WRITE_LUT, lut, sizeof lut);

    buf[0] = partial_waveform.end_option;
    EPD_command(SSD1683_END_OPTION, buf, 1);
    buf[0] = partial_waveform.gate_voltage;
    EPD_command(SSD1683_GATE_VOLTAGE, buf, 1);
    EPD_command(SSD1683_SOURCE_VOLTAGE, partial_waveform.source_voltage, 3);
    buf[0] = partial_waveform.vcom;
    EPD_command(SSD1683_WRITE_VCOM, buf, 1);
  }

  // A border that stays put; the full-refresh border strobes.
  buf[0] = partial_waveform.border;
  EPD_command(SSD1683_WRITE_BORDER, buf, 1);

  // Narrow to the rectangle. powerUp() has just opened the window to the whole
  // frame, so this has to come after it -- and it is what keeps everything
  // outside undriven.
  setRAMWindow(byte_first, gate_first, byte_last, gate_last);

  // Old image to 0x26, new image to 0x24. The address counter is reset before
  // each stream, since writing a bank leaves it at the end of the window.
  setRAMAddress(byte_first, gate_first);
  writeRAMWindowToEPD(_prev_buffer, 1, partial_waveform.invert_old, gate_first, gate_last,
                      byte_first, byte_last);
  setRAMAddress(byte_first, gate_first);
  writeRAMWindowToEPD(buffer1, 0, false, gate_first, gate_last, byte_first, byte_last);

  buf[0] = partial_waveform.update_val;
  EPD_command(SSD1683_DISP_CTRL2, buf, 1);
  EPD_command(SSD1683_MASTER_ACTIVATE);
  co_await busy_wait();

  // What was the new image is now the baseline -- but only where it was drawn.
  // Outside the window the glass still holds whatever it held before, which
  // may be something this buffer cannot describe at all.
  if (_prev_buffer != nullptr) {
    for (uint16_t gate = gate_first; gate <= gate_last; ++gate) {
      const std::size_t offset = std::size_t(gate) * sourceBytes() + byte_first;
      std::memcpy(_prev_buffer + offset, buffer1 + offset, byte_last - byte_first + 1);
    }
  }

  if (sleep) {
    co_await powerDown();
  }
}

/**************************************************************************/
/*!
    @brief Send the specific command to start writing to EPD display RAM
    @param index The index for which buffer to write (0 or 1 or tri-color
   displays) Ignored for monochrome displays.
    @returns The byte that is read from SPI at the same time as sending the
   command
*/
/**************************************************************************/
uint8_t SSD1683::writeRAMCommand(uint8_t index) {
  if (index == 0) {
    return EPD_command(SSD1683_WRITE_RAM1, false);
  }
  if (index == 1) {
    return EPD_command(SSD1683_WRITE_RAM2, false);
  }
  return 0;
}

/**************************************************************************/
/*!
    @brief Point the RAM address counter at where the next write lands
    @param x X address counter value, in bytes along the source axis
    @param y Y address counter value, i.e. the gate line
*/
/**************************************************************************/
void SSD1683::setRAMAddress(uint16_t x, uint16_t y) {
  uint8_t buf[2];

  // set RAM x address count
  buf[0] = x;
  EPD_command(SSD1683_SET_RAMXCOUNT, buf, 1);

  // set RAM y address count
  buf[0] = y;
  buf[1] = y >> 8;
  EPD_command(SSD1683_SET_RAMYCOUNT, buf, 2);
}

/**************************************************************************/
/*!
    @brief Restrict RAM writes to a rectangle; see the declaration.
*/
/**************************************************************************/
void SSD1683::setRAMWindow(uint16_t x1, uint16_t y1, uint16_t x2,
                           uint16_t y2) {
  uint8_t buf[4];

  // Set ram X start/end position. 6 bits each, in 8-pixel units.
  buf[0] = x1;
  buf[1] = x2;
  EPD_command(SSD1683_SET_RAMXPOS, buf, 2);

  // Set ram Y start/end position. 9 bits each, one gate line per unit.
  buf[0] = y1;
  buf[1] = y1 >> 8;
  buf[2] = y2;
  buf[3] = y2 >> 8;
  EPD_command(SSD1683_SET_RAMYPOS, buf, 4);
}

}  // namespace adafruit
