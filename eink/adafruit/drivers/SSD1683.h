#pragma once

// Driver for the Solomon Systech SSD1683, translated from Adafruit's
// `Adafruit_SSD1683` into this project's coroutine flavor (see SSD1680.h for
// the same treatment of its smaller sibling).
//
// The chip drives 400 source outputs by 300 gate outputs, with two 400x300-bit
// RAM banks (nominally "black/white" and "red"). In the geometry this driver
// inherits from Adafruit, `WIDTH` counts gate lines (300) and `HEIGHT` counts
// source lines (400); the panel class then applies a GFX rotation so that
// callers see the usual 400x300 landscape. RAM addressing follows: the X axis
// is the source axis in units of 8 pixels (0..49) and the Y axis is the gate
// line (0..299).

#include <adafruit/EPD.h>
#include <stdint.h>

namespace adafruit {

#define SSD1683_DRIVER_CONTROL 0x01
#define SSD1683_GATE_VOLTAGE 0x03
#define SSD1683_SOURCE_VOLTAGE 0x04
#define SSD1683_PROGOTP_INITIAL 0x08
#define SSD1683_PROGREG_INITIAL 0x09
#define SSD1683_READREG_INITIAL 0x0A
#define SSD1683_BOOST_SOFTSTART 0x0C
#define SSD1683_DEEP_SLEEP 0x10
#define SSD1683_DATA_MODE 0x11
#define SSD1683_SW_RESET 0x12
#define SSD1683_HV_READY 0x14
#define SSD1683_VCI_DETECT 0x15
#define SSD1683_PROGRAM_WSOTP 0x16
#define SSD1683_PROGRAM_AUTO 0x17
#define SSD1683_TEMP_CONTROL 0x18
#define SSD1683_TEMP_WRITE 0x1A
#define SSD1683_TEMP_READ 0x1B
#define SSD1683_TEMP_CONTROLEXT 0x1C
#define SSD1683_MASTER_ACTIVATE 0x20
#define SSD1683_DISP_CTRL1 0x21
#define SSD1683_DISP_CTRL2 0x22
#define SSD1683_WRITE_RAM1 0x24
#define SSD1683_WRITE_RAM2 0x26
#define SSD1683_READ_RAM1 0x27
#define SSD1683_SENSE_VCOM 0x28
#define SSD1683_SENSEDUR_VCOM 0x29
#define SSD1683_PROGOTP_VCOM 0x2A
#define SSD1683_WRITE_VCOM 0x2C
#define SSD1683_READ_OTP 0x2D
#define SSD1683_READ_USERID 0x2E
#define SSD1683_READ_STATUS 0x2F
#define SSD1683_WRITE_LUT 0x32
#define SSD1683_WRITE_BORDER 0x3C
#define SSD1683_END_OPTION 0x3F
#define SSD1683_SET_RAMXPOS 0x44
#define SSD1683_SET_RAMYPOS 0x45
#define SSD1683_SET_RAMXCOUNT 0x4E
#define SSD1683_SET_RAMYCOUNT 0x4F

// Init sequence used when a panel does not supply its own.
extern const uint8_t ssd1683_default_init_code[];

/**************************************************************************/
/*!
    @brief  Class for interfacing with SSD1683 EPD drivers
*/
/**************************************************************************/
class SSD1683 : public EPD {
 public:
  SSD1683(int width, int height, async_context_t* ctx, const EPD::Pins& pins);

  picoro::Coroutine<void> begin();
  picoro::Coroutine<void> powerUp();
  picoro::Coroutine<void> update();
  picoro::Coroutine<void> powerDown();

 protected:
  // Argument to Display Update Control 2 (0x22), i.e. which stages Master
  // Activation runs. Panels override it per ink mode: 0xF7 loads the OTP
  // waveform and displays, while 0xCF displays with whatever LUT is already
  // resident (which is what a panel wants after writing its own via 0x32).
  uint8_t _display_update_val = 0xF7;

  // Restrict subsequent RAM writes to a rectangle. Coordinates are in the
  // controller's own frame, *not* GFX's: x is the source axis in bytes (8
  // pixels each, 0..HEIGHT/8-1) and y is the gate line (0..WIDTH-1).
  //
  // powerUp() sets this to the whole frame, so a full display() need not
  // bother. It is the hook for the windowed updates the chip supports:
  // narrowing the window and writing only those bytes is how you avoid
  // re-sending 15 kB per refresh. Note that a *fast, non-flashing* windowed
  // refresh additionally needs a differential waveform loaded via 0x32 --
  // that LUT hunt is the deferred half of this work (compare
  // SSD1680::displayPartial).
  void setRAMWindow(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2);
  void setRAMAddress(uint16_t x, uint16_t y);

 private:
  uint8_t writeRAMCommand(uint8_t index);
  picoro::Coroutine<void> busy_wait();

  void _init();

  // Source lines rounded up to a whole number of bytes. The RAM is addressed
  // in 8-pixel units along this axis, and the frame buffer is laid out with
  // this many bytes per gate line.
  uint16_t sourceBytes() const;
};

}  // namespace adafruit
