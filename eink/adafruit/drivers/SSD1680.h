#pragma once

#include <adafruit/EPD.h>
#include <stdint.h>

namespace adafruit {

#define SSD1680_DRIVER_CONTROL 0x01
#define SSD1680_GATE_VOLTAGE 0x03
#define SSD1680_SOURCE_VOLTAGE 0x04
#define SSD1680_PROGOTP_INITIAL 0x08
#define SSD1680_PROGREG_INITIAL 0x09
#define SSD1680_READREG_INITIAL 0x0A
#define SSD1680_BOOST_SOFTSTART 0x0C
#define SSD1680_DEEP_SLEEP 0x10
#define SSD1680_DATA_MODE 0x11
#define SSD1680_SW_RESET 0x12
#define SSD1680_TEMP_CONTROL 0x18
#define SSD1680_TEMP_WRITE 0x1A
#define SSD1680_MASTER_ACTIVATE 0x20
#define SSD1680_DISP_CTRL1 0x21
#define SSD1680_DISP_CTRL2 0x22
#define SSD1680_WRITE_RAM1 0x24
#define SSD1680_WRITE_RAM2 0x26
#define SSD1680_WRITE_VCOM 0x2C
#define SSD1680_READ_OTP 0x2D
#define SSD1680_READ_STATUS 0x2F
#define SSD1680_WRITE_LUT 0x32
#define SSD1680_WRITE_BORDER 0x3C
#define SSD1680_END_OPTION 0x3F
#define SSD1680_SET_RAMXPOS 0x44
#define SSD1680_SET_RAMYPOS 0x45
#define SSD1680_SET_RAMXCOUNT 0x4E
#define SSD1680_SET_RAMYCOUNT 0x4F

// Init sequences
extern const uint8_t ssd1680_default_init_code[];
extern const uint8_t ssd1680_fpc7519_init_code[];

/**************************************************************************/
/*!
    @brief  Class for interfacing with SSD1680 EPD drivers
*/
/**************************************************************************/
class SSD1680 : public EPD {
 public:
  SSD1680(int width, int height, async_context_t* ctx, const EPD::Pins& pins);
  ~SSD1680();

  picoro::Coroutine<void> begin();
  picoro::Coroutine<void> powerUp();
  picoro::Coroutine<void> update();

  // How long the panel was busy with the most recent full refresh.
  static inline int last_update_ms = 0;

  picoro::Coroutine<void> powerDown();

  // --- Partial (Mode-2 differential) update -----------------------------
  // Flash-free update of the mono framebuffer: the SSD1680 diffs the "new"
  // BW bank (0x24) against the "old" bank (0x26) and only drives pixels that
  // changed. Mono only (grayscale-4 can't do differential cleanly).
  //
  // Usage: do a normal full display() to lay down a clean baseline, call
  // snapshotDisplayed() to record it as the diff baseline, then for each
  // change redraw the framebuffer and call displayPartial().
  picoro::Coroutine<void> displayPartial(bool sleep = false);

  // Record the current framebuffer as "what's on the panel" — the baseline the
  // next displayPartial() diffs against. Call once after the baseline full
  // display(); displayPartial() maintains it automatically thereafter.
  void snapshotDisplayed();

  // How many frames a partial update spends, after driving the pixels that
  // changed, pushing every black and white pixel toward what it already should
  // be. That is what keeps the text crisp and clears the ghosts. Zero skips it.
  //
  // It never touches the middle tones of a grayscale refresh, unless they have
  // been drawn over since. It would push them to black or white, and within
  // twenty updates it does. See `anyProtected`.
  uint8_t settle_frames = 2;

 protected:

  int8_t _xram_offset = 1;
  uint8_t _display_update_val = 0xF4;

  // Copy of the last-committed framebuffer, held in the "old" bank for
  // differential partial updates. Lazily allocated by snapshotDisplayed().
  uint8_t* _prev_buffer = nullptr;

  // Border (0x3C) waveform used during a partial update. Empirical, like the
  // full-refresh border hunt; 0x80 (VBD follows VCOM) avoids the edge strobe.
  uint8_t _partial_border = 0x80;

 private:
  uint8_t writeRAMCommand(uint8_t index);
  void setRAMAddress(uint16_t x, uint16_t y);
  picoro::Coroutine<void> busy_wait();

  // The steps of a partial update. `combined` is the whole thing in one go, for
  // when there is no grayscale on the screen to protect. Otherwise it has to be
  // two, because the panel picks a pixel's waveform by two bits, and there are
  // five things to tell apart: turn black, turn white, stay black, stay white,
  // and leave alone.
  enum class PartialPass { combined, drive, settle };
  void loadPartialWaveform(PartialPass pass);
  picoro::Coroutine<void> runPartialPass(PartialPass pass);

  // In mono, `buffer2` has nothing to show, and instead marks the pixels that
  // still hold a middle tone: `setInkMode` sets their bits, and drawing a pixel
  // clears its bit.
  bool anyProtected() const;

  void _init();
};

}  // namespace adafruit
