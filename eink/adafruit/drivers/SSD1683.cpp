#include <adafruit/drivers/SSD1683.h>
#include <adafruit/HAL.h>

#include <hardware/sync.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>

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
