#include <adafruit/drivers/SSD1680.h>
#include <adafruit/HAL.h>

#include <picoro/debug.h>
#include <picoro/gpio.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>

namespace adafruit {

#define EPD_RAM_BW 0x10
#define EPD_RAM_RED 0x13

#define BUSY_WAIT 500

// TODO: yikes
#define co_await picoro::debug("co_await in %s:%d\n", __FILE__, __LINE__), co_await

// clang-format off

// Default init for FPC-A005 and unrecognized SSD1680 panels.
// VCOM, source voltage, and border corrected to match CircuitPython reference.
// Includes full 153-byte waveform LUT for grayscale operation.
const uint8_t ssd1680_default_init_code[] {
    SSD1680_SW_RESET, 0,                         // soft reset
    0xFF, 20,                                    // busy wait + 20 ms settle
    SSD1680_DATA_MODE, 1, 0x03,                  // RAM data entry mode
    SSD1680_WRITE_BORDER, 1, 0x03,               // border color
    SSD1680_WRITE_VCOM, 1, 0x28,                 // VCOM voltage (-2.0 V)
    SSD1680_GATE_VOLTAGE, 1, 0x17,               // gate voltage
    SSD1680_SOURCE_VOLTAGE, 3, 0x41, 0xae, 0x32, // source voltage
    SSD1680_SET_RAMXCOUNT, 1, 1,
    SSD1680_SET_RAMYCOUNT, 2, 0, 0,

    // Full waveform LUT — 153 bytes (5×12 VS + 12×7 timing + 9 FR/XON)
    SSD1680_WRITE_LUT, 153,
    // VS section: 5 rows × 12 bytes
    0x2a, 0x60, 0x15, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // L0
    0x20, 0x60, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // L1
    0x28, 0x60, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // L2
    0x00, 0x60, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // L3
    0x00, 0x90, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // L4
    // Timing section: 12 groups × 7 bytes
    0x00, 0x02, 0x00, 0x05, 0x14, 0x00, 0x00,   // G0
    0x1e, 0x1e, 0x00, 0x00, 0x00, 0x00, 0x01,   // G1
    0x00, 0x02, 0x00, 0x05, 0x14, 0x00, 0x00,   // G2
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   // G3
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   // G4
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   // G5
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   // G6
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   // G7
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   // G8
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   // G9
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   // G10
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   // G11
    // FR / XON section: 9 bytes
    0x24, 0x22, 0x22, 0x22, 0x23, 0x32, 0x00, 0x00, 0x00,

    0xFE // end
};

// Init for MagTag FPC-7519rev.b panels (User ID first byte 0x44 or 0xca).
// Uses GxEPD2_4G (GDEM029T94) LUT: L0/L3 swapped, FS byte 0x60→0x48 for DC
// balance, VCOM raised to 0x24 to reduce over-drive on these panels.
const uint8_t ssd1680_fpc7519_init_code[] {
    SSD1680_SW_RESET, 0,                         // soft reset
    0xFF, 20,                                    // busy wait + 20 ms settle
    SSD1680_DATA_MODE, 1, 0x03,                  // RAM data entry mode
    SSD1680_WRITE_BORDER, 1, 0x03,               // border color
    SSD1680_WRITE_VCOM, 1, 0x24,                 // VCOM voltage (tuned for FPC-7519rev.b)
    SSD1680_GATE_VOLTAGE, 1, 0x17,               // gate voltage
    SSD1680_SOURCE_VOLTAGE, 3, 0x41, 0xae, 0x32, // source voltage
    SSD1680_SET_RAMXCOUNT, 1, 1,                 // colstart = 8 (1 byte = 8 pixels)
    SSD1680_SET_RAMYCOUNT, 2, 0, 0,

    // Full waveform LUT — 153 bytes (5×12 VS + 12×7 timing + 9 FR/XON)
    SSD1680_WRITE_LUT, 153,
    // VS section: 5 rows × 12 bytes
    0x20, 0x48, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // L0 black
    0x08, 0x48, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // L1 lighter gray
    0x02, 0x48, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // L2 darker gray
    0x40, 0x48, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // L3 white
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // L4
    // Timing section: 12 groups × 7 bytes
    0x0a, 0x19, 0x00, 0x03, 0x08, 0x00, 0x00,   // G0
    0x14, 0x01, 0x00, 0x14, 0x01, 0x00, 0x03,   // G1
    0x0a, 0x03, 0x00, 0x08, 0x19, 0x00, 0x00,   // G2
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01,   // G3
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   // G4
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   // G5
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   // G6
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   // G7
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   // G8
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   // G9
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   // G10
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   // G11
    // FR / XON section: 9 bytes
    0x22, 0x22, 0x22, 0x22, 0x22, 0x22, 0x00, 0x00, 0x00,

    0xFE // end
};

// clang-format on

/**************************************************************************/
/*!
    @brief constructor if using external SRAM chip and software SPI
    @param width the width of the display in pixels
    @param height the height of the display in pixels
    @param SID the SID pin to use
    @param SCLK the SCLK pin to use
    @param DC the data/command pin to use
    @param RST the reset pin to use
    @param CS the chip select pin to use
    @param SRCS the SRAM chip select pin to use
    @param MISO the MISO pin to use
    @param BUSY the busy pin to use
  EPD(int width, int height, int16_t DC, int16_t RST, int16_t CS, int16_t BUSY);
*/
/**************************************************************************/
SSD1680::SSD1680(int width, int height, async_context_t* ctx)
    : EPD(width, height, ctx) {
  _init();
}

SSD1680::~SSD1680() {
  if (_prev_buffer) {
    std::free(_prev_buffer);
  }
}

void SSD1680::_init() {
  // Round the height up to a multiple of 8.
  const auto h = height() % 8 == 0 ? height() : height() + 8 - (height() % 8);
  const auto w = width();

  buffer1_size = ((uint32_t)w * (uint32_t)h) / 8;
  buffer2_size = buffer1_size;

  buffer1 = (uint8_t*)std::malloc(buffer1_size);
  buffer2 = (uint8_t*)std::malloc(buffer2_size);
}

/**************************************************************************/
/*!
    @brief wait for busy signal to end
*/
/**************************************************************************/
picoro::Coroutine<void> SSD1680::busy_wait() {
  // Temporarily bypassed to test whether the GPIOSubscriber-based wait below
  // is implicated in the sleep_for hang -- see conversation with Claude,
  // 2026-07-26. Restore this once that's settled.
  /*
  struct PinLow : public picoro::GPIOSubscriber {
    async_context_t* const ctx;
    const unsigned pin;
    std::coroutine_handle<> continuation;

    PinLow(async_context_t* ctx, unsigned pin) : ctx(ctx), pin(pin) {}

    Result handle_events(std::span<const picoro::GPIOEvent> events) override {
      if (std::ranges::any_of(events, [](const auto& event) { return event.mask & GPIO_IRQ_EDGE_FALL; })) {
        continuation.resume(); // destroys `*this`
        return remove_me;
      }
      return keep_me;
    }

    bool await_ready() {
      picoro::gpio_subscribe(ctx, pin, *this);
      const bool ready = !digitalRead(pin);
      if (ready) {
        picoro::gpio_unsubscribe(pin, *this);
      }
      return ready;
    }

    void await_suspend(std::coroutine_handle<> then) {
      continuation = then;
    }

    void await_resume() {}
  };

  // wait for busy pin to go low
  picoro::debug("Waiting for busy pin to go low.\n");
  co_await PinLow(_ctx, _busy_pin);
  picoro::debug("Busy pin went low.\n");
  */

  picoro::debug("Waiting for busy pin to go low.\n");
  while (digitalRead(_busy_pin)) {
    co_await picoro::sleep_for(_ctx, std::chrono::milliseconds(10));
  }
  picoro::debug("Busy pin went low.\n");
}

/**************************************************************************/
/*!
    @brief begin communication with and set up the display.
    @param reset if true the reset pin will be toggled.
*/
/**************************************************************************/
picoro::Coroutine<void> SSD1680::begin() {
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
picoro::Coroutine<void> SSD1680::update() {
  uint8_t buf[1];

  buf[0] = _display_update_val; // varies for mono vs gray4 mode
  EPD_command(SSD1680_DISP_CTRL2, buf, 1);
  EPD_command(SSD1680_MASTER_ACTIVATE);
  co_await busy_wait();
}

/**************************************************************************/
/*!
    @brief start up the display
*/
/**************************************************************************/
picoro::Coroutine<void> SSD1680::powerUp() {
  uint8_t buf[5];

  co_await hardwareReset();
  co_await picoro::sleep_for(_ctx, std::chrono::milliseconds(100));
  co_await busy_wait();

  const uint8_t* init_code;

  if (_epd_init_code != NULL) {
    init_code = _epd_init_code;
  } else {
    init_code = ssd1680_default_init_code;
    // Default init embeds a full LUT; requires Display Mode 1.
    _display_update_val = 0xc7;
  }

  co_await EPD_commandList(init_code);

  uint8_t height = HEIGHT;
  if ((height % 8) != 0) {
    height += 8 - (height % 8);
  }

  // Set ram X start/end postion
  buf[0] = _xram_offset;
  buf[1] = height / 8 - 1 + _xram_offset;
  EPD_command(SSD1680_SET_RAMXPOS, buf, 2);

  // Set ram Y start/end postion
  buf[0] = 0x00;
  buf[1] = 0x00;
  buf[2] = (WIDTH - 1);
  buf[3] = (WIDTH - 1) >> 8;
  EPD_command(SSD1680_SET_RAMYPOS, buf, 4);

  // Apply caller-supplied LUT override if set (takes precedence over embedded
  // LUT)
  if (_epd_lut_code) {
    co_await EPD_commandList(_epd_lut_code);
  }

  // Set display size and driver output control
  buf[0] = (WIDTH - 1);
  buf[1] = (WIDTH - 1) >> 8;
  buf[2] = 0x00;
  EPD_command(SSD1680_DRIVER_CONTROL, buf, 3);
}

/**************************************************************************/
/*!
    @brief wind down the display
*/
/**************************************************************************/
picoro::Coroutine<void> SSD1680::powerDown() {
  uint8_t buf[1];
  buf[0] = 0x01;
  EPD_command(SSD1680_DEEP_SLEEP, buf, 1);
  co_await picoro::sleep_for(_ctx, std::chrono::milliseconds(100));
  gpio_put(_enable_pin, 0);
}

/**************************************************************************/
/*!
    @brief record the current framebuffer as the differential-update baseline
*/
/**************************************************************************/
void SSD1680::snapshotDisplayed() {
  if (_prev_buffer == nullptr) {
    _prev_buffer = (uint8_t*)std::malloc(buffer1_size);
  }
  if (_prev_buffer != nullptr) {
    std::memcpy(_prev_buffer, buffer1, buffer1_size);
  }
}

// clang-format off
// Differential ("Display Mode 2") waveform for partial refresh. This is the
// canonical Waveshare SSD1680 partial LUT (WF_PARTIAL_2IN9 first 153 bytes):
// 5x12 VS + 12x7 timing + 9 FR/XON, written to SSD1680_WRITE_LUT (0x32). Without
// a differential LUT loaded, a Mode-2 activation just replays whatever full-
// refresh waveform is resident and flashes the whole panel.
static const uint8_t ssd1680_partial_lut[153] = {
    0x00,0x40,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00, // VS L0
    0x80,0x80,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00, // VS L1
    0x40,0x40,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00, // VS L2
    0x00,0x80,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00, // VS L3
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00, // VS L4
    0x0A,0x00,0x00,0x00,0x00,0x00,0x02,   // G0
    0x01,0x00,0x00,0x00,0x00,0x00,0x00,   // G1
    0x01,0x00,0x00,0x00,0x00,0x00,0x00,   // G2
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,   // G3
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,   // G4
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,   // G5
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,   // G6
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,   // G7
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,   // G8
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,   // G9
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,   // G10
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,   // G11
    0x22,0x22,0x22,0x22,0x22,0x22,0x00,0x00,0x00, // FR / XON
};
// clang-format on

// Load the differential waveform LUT and its analog rails (the trailing
// EOPT/gate/source/VCOM bytes of the Waveshare partial blob). Reused each
// partial; cheap, and it overrides the OTP full-refresh LUT left by display().
void SSD1680::loadPartialWaveform() {
  uint8_t buf[3];
  EPD_command(SSD1680_WRITE_LUT, ssd1680_partial_lut, sizeof ssd1680_partial_lut);
  buf[0] = 0x22;
  EPD_command(SSD1680_END_OPTION, buf, 1); // 0x3F EOPT
  buf[0] = 0x17;
  EPD_command(SSD1680_GATE_VOLTAGE, buf, 1); // 0x03
  buf[0] = 0x41; buf[1] = 0xB0; buf[2] = 0x32;
  EPD_command(SSD1680_SOURCE_VOLTAGE, buf, 3); // 0x04
  buf[0] = 0x36;
  EPD_command(SSD1680_WRITE_VCOM, buf, 1); // 0x2C
}

/**************************************************************************/
/*!
    @brief flash-free Mode-2 differential update of the mono framebuffer

    Assumes a prior display() left the panel powered and that _prev_buffer holds the currently shown
    image. It loads the new image into the BW bank (0x24) and the old image into the RED bank
    (0x26); the SSD1680 Mode-2 waveform then drives only the pixels that differ. Falls back to a
    full display() if no baseline exists.
*/
/**************************************************************************/
picoro::Coroutine<void> SSD1680::displayPartial(bool sleep) {
  if (_prev_buffer == nullptr) {
    // No baseline to diff against — do a full refresh and record it.
    picoro::debug("No previous buffer: doing a full refresh.\n");
    co_await display(sleep);
    snapshotDisplayed();
    co_return;
  }

  picoro::debug("Waiting for power up.\n");
  co_await powerUp();
  picoro::debug("Powered up.\n");

  uint8_t buf[4];

  // Load the differential (Mode-2) waveform; without it, 0xCF below just replays
  // the resident OTP full-refresh LUT and flashes the whole panel.
  loadPartialWaveform();

  // Non-flashing border for the partial pass (empirical — see _partial_border).
  buf[0] = _partial_border;
  EPD_command(SSD1680_WRITE_BORDER, buf, 1);

  // Address the full frame (same window powerUp() sets). Bytes on the source
  // (X) axis, 8 px each; gate lines on the Y axis.
  uint8_t height = HEIGHT;
  if ((height % 8) != 0) {
    height += 8 - (height % 8);
  }
  buf[0] = _xram_offset;
  buf[1] = height / 8 - 1 + _xram_offset;
  EPD_command(SSD1680_SET_RAMXPOS, buf, 2);

  buf[0] = 0x00;
  buf[1] = 0x00;
  buf[2] = (WIDTH - 1);
  buf[3] = (WIDTH - 1) >> 8;
  EPD_command(SSD1680_SET_RAMYPOS, buf, 4);

  // Old image -> RED bank (0x26), new image -> BW bank (0x24). The counter is
  // reset before each stream.
  setRAMAddress(0, 0);
  writeRAMFramebufferToEPD(_prev_buffer, buffer1_size, 1);
  setRAMAddress(0, 0);
  writeRAMFramebufferToEPD(buffer1, buffer1_size, 0);

  // Display Update Control 2 = 0xCC: enable clock+analog, DISPLAY with Display
  // Mode 2 (differential), and LEAVE analog+OSC powered (unlike 0xCF, which
  // powers them down after every update -- that power-cycling flickers the whole
  // screen and fades the held image between partials). Matches GxEPD2's SSD1680
  // partial path, which stays powered across successive partials.
  buf[0] = 0xCC;
  EPD_command(SSD1680_DISP_CTRL2, buf, 1);
  EPD_command(SSD1680_MASTER_ACTIVATE);
  co_await busy_wait();

  // The new image is now on the panel; it becomes the baseline for next time.
  snapshotDisplayed();

  if (sleep) {
    picoro::debug("Waiting for power down.\n");
    co_await powerDown();
    picoro::debug("Powered down.\n");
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
uint8_t SSD1680::writeRAMCommand(uint8_t index) {
  if (index == 0) {
    return EPD_command(SSD1680_WRITE_RAM1, false);
  }
  if (index == 1) {
    return EPD_command(SSD1680_WRITE_RAM2, false);
  }
  return 0;
}

/**************************************************************************/
/*!
    @brief Some displays require setting the RAM address pointer
    @param x X address counter value
    @param y Y address counter value
*/
/**************************************************************************/
void SSD1680::setRAMAddress(uint16_t x, uint16_t y) {
  (void)x;
  (void)y;

  uint8_t buf[2];

  // set RAM x address count
  buf[0] = _xram_offset;
  EPD_command(SSD1680_SET_RAMXCOUNT, buf, 1);

  // set RAM y address count
  buf[0] = 0;
  buf[1] = 0;
  EPD_command(SSD1680_SET_RAMYCOUNT, buf, 2);
}

}  // namespace adafruit
