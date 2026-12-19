#pragma once

/*!
 * @file EPD.h
 *
 * This is a library for our EPD displays based on EPD drivers.
 * Designed specifically to work with Adafruit EPD displays.
 *
 * These displays use SPI to communicate, 4 or 5 pins are required to
 * interface
 *
 * Adafruit invests time and resources providing this open source code,
 * please support Adafruit and open-source hardware by purchasing
 * products from Adafruit!
 *
 * Written by Dean Miller for Adafruit Industries.
 *
 * BSD license, all text here must be included in any redistribution.
 *
 */

// #define EPD_DEBUG

#include <adafruit/GFX.h>

#include <picoro/coroutine.h>
#include <picoro/sleep.h>

#include <hardware/spi.h>

namespace adafruit {

// Value for a `Pins` member that this board does not wire up.
inline constexpr int no_pin = -1;

/**************************************************************************/
/*!
    @brief available EPD colors
*/
/**************************************************************************/
enum {
  EPD_WHITE,  ///< white color
  EPD_BLACK,  ///< black color
  EPD_RED,    ///< red color
  EPD_GRAY,   ///< gray color ('red' on grayscale)
  EPD_DARK,   ///< darker color
  EPD_LIGHT,  ///< lighter color
  EPD_YELLOW, ///< fourth color on some displays
  EPD_NUM_COLORS
};

typedef enum {
  THINKINK_STANDARD = 0, // 99% of panels use this setup!
  THINKINK_UC8179 = 1,   // .... except for UC8179?
} thinkink_sramentrymode_t;

typedef enum {
  THINKINK_MONO,
  THINKINK_TRICOLOR,
  THINKINK_GRAYSCALE4,
  THINKINK_MONO_PARTIAL,
  THINKINK_QUADCOLOR,
} thinkinkmode_t;

/**************************************************************************/
/*!
    @brief  Class for interfacing with Adafruit EPD display breakouts.
*/
/**************************************************************************/
class EPD : public GFX {
 public:
  struct Pins {
    unsigned spi_index;
    unsigned sck_gpio;
    unsigned mosi_gpio;
    unsigned chip_select_gpio;
    unsigned data_command_gpio;
    unsigned reset_gpio;
    unsigned busy_gpio;
    // Power-enable for the display's regulator, as on the eInk Friend
    // breakout. Boards that wire the panel directly (e.g. the Feather RP2040
    // ThinkInk's 24-pin connector) have nothing to switch, so leave this at
    // `no_pin` and the driver skips the power gating entirely.
    int enable_gpio = no_pin;
  };

  EPD(int width, int height, async_context_t* ctx, const Pins& pins);
  ~EPD();

  picoro::Coroutine<void> begin();
  void drawPixel(int16_t x, int16_t y, uint16_t color) override;
  void clearBuffer();
  picoro::Coroutine<void> clearDisplay();
  void setBlackBuffer(int8_t index, bool inverted);
  void setColorBuffer(int8_t index, bool inverted);
  picoro::Coroutine<void> display(bool sleep = false);

  thinkinkmode_t getMode() {
    return inkmode;
  }

  // Select the ink mode -- how many tones a pixel can hold, and hence which
  // init sequence, waveform, buffer layout and color table the panel uses.
  //
  // This is bookkeeping only: nothing is sent to the panel, since `powerUp()`
  // resets it and resends all of that at the next `display()` anyway. It is
  // therefore safe to call between drawing operations, and it must be called
  // *before* whatever it is meant to affect is drawn -- `drawPixel` maps a
  // color onto the RAM banks as it goes, so pixels already in the framebuffer
  // keep the encoding of the mode that was in force when they were drawn.
  //
  // A panel that has only the one ink mode has nothing to do but record it.
  virtual void setInkMode(thinkinkmode_t mode) {
    inkmode = mode;
  }

 protected:
  void writeRAMFramebufferToEPD(uint8_t* buffer, uint32_t buffer_size,
                                uint8_t EPDlocation, bool invertdata = false);

  /**************************************************************************/
  /*!
    @brief Send the specific command to start writing to EPD display RAM
    @param index The index for which buffer to write (0 or 1 or tri-color
    displays) Ignored for monochrome displays.
    @returns The byte that is read from SPI at the same time as sending the
    command
  */
  /**************************************************************************/
  virtual uint8_t writeRAMCommand(uint8_t index) = 0;

  /**************************************************************************/
  /*!
    @brief Some displays require setting the RAM address pointer
    @param x X address counter value
    @param y Y address counter value
  */
  /**************************************************************************/
  virtual void setRAMAddress(uint16_t x, uint16_t y) = 0;

  virtual picoro::Coroutine<void> busy_wait() = 0;

  // Suspend until the BUSY pin reads low, i.e. until the panel finishes
  // whatever it is doing. Resumes immediately if it is already low. This is
  // what a driver's `busy_wait()` wants unless it has a reason to do
  // otherwise.
  picoro::Coroutine<void> waitForBusyLow();

  // True if this board switches the display's power; see `Pins::enable_gpio`.
  bool haveEnablePin() const {
    return _enable_pin >= 0;
  }

  /**************************************************************************/
  /*!
    @brief start up the display
  */
  /**************************************************************************/
  virtual picoro::Coroutine<void> powerUp() = 0;

  /**************************************************************************/
  /*!
    @brief signal the display to update
  */
  /**************************************************************************/
  virtual picoro::Coroutine<void> update() = 0;

  /**************************************************************************/
  /*!
    @brief wind down the display
  */
  /**************************************************************************/
  virtual picoro::Coroutine<void> powerDown() = 0;
  picoro::Coroutine<void> hardwareReset();
  picoro::Coroutine<void> EPD_commandList(const uint8_t* init_code);

  // The event loop this display's coroutines suspend into. Set once, at
  // construction, and read by every `co_await picoro::sleep_for(_ctx, ...)`
  // call in this hierarchy.
  async_context_t* _ctx;

  spi_inst_t * _spi;

  int16_t _dc_pin, ///< data/command pin
      _reset_pin, ///< reset pin
      _cs_pin, ///< chip select pin
      _busy_pin, ///< busy pin
      _enable_pin; ///< enable pin (breakout board power regulator)

  const uint8_t* _epd_init_code = NULL;
  const uint8_t* _epd_lut_code = NULL;
  const uint8_t* _epd_partial_init_code = NULL;
  const uint8_t* _epd_partial_lut_code = NULL;

  uint16_t default_refresh_delay = 15000;

  bool blackInverted; ///< is black channel inverted
  bool colorInverted; ///< is red channel inverted

  uint8_t layer_colors[EPD_NUM_COLORS];

  uint32_t buffer1_size; ///< size of the primary buffer
  uint32_t buffer2_size; ///< size of the secondary buffer
  uint8_t* buffer1; ///< the pointer to the primary buffer if using on-chip ram
  uint8_t*
      buffer2; ///< the pointer to the secondary buffer if using on-chip ram
  uint8_t*
      color_buffer; ///< the pointer to the color buffer if using on-chip ram
  uint8_t*
      black_buffer; ///< the pointer to the black buffer if using on-chip ram

  void EPD_command(uint8_t c, const uint8_t* buf, uint16_t len);
  uint8_t EPD_command(uint8_t c, bool end = true);
  void EPD_data(const uint8_t* buf, uint16_t len);
  void EPD_data(uint8_t data);

  uint8_t SPItransfer(uint8_t c);

  thinkinkmode_t inkmode; // Ink mode passed to begin()

#if defined(BUSIO_USE_FAST_PINIO)
  BusIO_PortReg *csPort, *dcPort;
  BusIO_PortMask csPinMask, dcPinMask;
#endif

  void csLow();
  void csHigh();
  void dcHigh();
  void dcLow();
};

}  // namespace adafruit
