/*!
 * @file EPD.cpp
 *
 * @mainpage Adafruit EPD driver
 *
 * @section intro_sec Introduction
 *
 * This is the documentation for Adafruit's EPD driver for the
 * Arduino platform.  It is designed specifically to work with the
 * Adafruit EPD breakouts.
 *
 * These displays use SPI to communicate, 6 pins are required to
 * interface
 *
 * Adafruit invests time and resources providing this open source code,
 * please support Adafruit and open-source hardware by purchasing
 * products from Adafruit!
 *
 * @section dependencies Dependencies
 *
 * This library depends on <a
 * href="https://github.com/adafruit/Adafruit-GFX-Library"> GFX</a>
 * being present on your system. Please make sure you have installed the latest
 * version before using this library.
 *
 * @section author Author
 *
 * Written by Dean Miller for Adafruit Industries.
 *
 * @section license License
 *
 * BSD license, all text here must be included in any redistribution.
 *
 */

#include <adafruit/EPD.h>
#include <adafruit/HAL.h>

#include <picoro/debug.h>
#include <picoro/gpio.h>

#include <hardware/spi.h>
#include <pico/stdlib.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace adafruit {

// constructor for hardware SPI - we indicate DataCommand, ChipSelect, Reset
/**************************************************************************/
/*!
    @brief constructor if using on-chip RAM and hardware SPI
    @param width the width of the display in pixels
    @param height the height of the display in pixels
    @param DC the data/command pin to use
    @param RST the reset pin to use
    @param CS the chip select pin to use
    @param BUSY the busy pin to use
*/
/**************************************************************************/
EPD::EPD(int width, int height, async_context_t* ctx, const Pins& pins)
    : GFX(width, height), _ctx(ctx), _spi(SPI_INSTANCE(pins.spi_index)) {
    // See <https://learn.adafruit.com/adafruit-eink-display-breakouts/pinouts#eink-breakout-friend-3031132>.
    // Remember that these are the GP pin numbers, not the physical pin numbers.
    const unsigned pin_SCK = pins.sck_gpio;
    const unsigned pin_MOSI = pins.mosi_gpio;
    const unsigned pin_ECS = pins.chip_select_gpio;
    const unsigned pin_DC = pins.data_command_gpio;
    const unsigned pin_RST = pins.reset_gpio;
    const unsigned pin_BUSY = pins.busy_gpio;
    const int pin_ENABLE = pins.enable_gpio;
    // The breakout has no pad for the SPI peripheral's CSn, and MISO serves
    // only its SD card and SRAM, so neither is wired.

  _cs_pin = pin_ECS;
  _reset_pin = pin_RST;
  _dc_pin = pin_DC;
  _busy_pin = pin_BUSY;
  _enable_pin = pin_ENABLE;

    unsigned baudrate = 4000000;
    spi_init(_spi, baudrate);
    // mode zero
    spi_set_format(_spi, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);

    gpio_set_function(pin_SCK,  GPIO_FUNC_SPI);
    gpio_set_function(pin_MOSI, GPIO_FUNC_SPI);

    // ECS: chip select, idle deasserted (HIGH).
    gpio_init(pin_ECS);
    gpio_put(pin_ECS, 1);
    gpio_set_dir(pin_ECS, GPIO_OUT);

    // D/C: default to data (HIGH); each transfer sets the level it needs.
    gpio_init(pin_DC);
    gpio_put(pin_DC, 1);
    gpio_set_dir(pin_DC, GPIO_OUT);

    // RST: active LOW, so idle HIGH (not held in reset).
    gpio_init(pin_RST);
    gpio_put(pin_RST, 1);
    gpio_set_dir(pin_RST, GPIO_OUT);

    // BUSY: input from the display (HIGH = busy). The panel drives this
    // push-pull, so no pull is needed *while it is powered* -- but on boards
    // with an enable pin, powerDown() cuts the breakout's regulator and then
    // nothing drives the pin at all. Edge IRQs armed on a floating input
    // produce a wakeup storm, so pull it up: the panel's driver trivially
    // overrides a ~50k pull when powered, and the pin reads a defined level
    // when it isn't. Harmless on boards that keep the panel powered.
    gpio_init(pin_BUSY);
    gpio_set_dir(pin_BUSY, GPIO_IN);
    gpio_pull_up(pin_BUSY);

    // ENABLE: the Adafruit breakout board (eInk Friend) has a power regulator
    // and SRAM. Bringing the ENABLE pin low shuts off all power to the display
    // and supporting circuitry. Boards that wire the panel directly have no
    // such pin, and then there is nothing here to set up.
    if (pin_ENABLE >= 0) {
      gpio_init(unsigned(pin_ENABLE));
      gpio_put(unsigned(pin_ENABLE), 1);
      gpio_set_dir(unsigned(pin_ENABLE), GPIO_OUT);
    }

  buffer1_size = buffer2_size = 0;
  buffer1 = buffer2 = color_buffer = black_buffer = NULL;
}

/**************************************************************************/
/*!
    @brief default destructor
*/
/**************************************************************************/
EPD::~EPD() {
  if (buffer1 != NULL) {
    std::free(buffer1);
    buffer1 = NULL;
  }
  if (buffer2 != NULL) {
    std::free(buffer2);
    buffer2 = NULL;
  }
}

/**************************************************************************/
/*!
    @brief begin communication with and set up the display.
    @param reset if true the reset pin will be toggled.
*/
/**************************************************************************/
picoro::Coroutine<void> EPD::begin() {
  setBlackBuffer(0, true);  // black defaults to inverted
  setColorBuffer(1, false); // red defaults to not inverted

  layer_colors[EPD_WHITE] = 0b00;
  layer_colors[EPD_BLACK] = 0b01;
  layer_colors[EPD_RED] = 0b10;
  layer_colors[EPD_GRAY] = 0b10;
  layer_colors[EPD_DARK] = 0b01;
  layer_colors[EPD_LIGHT] = 0b10;

  // Serial.println("set pins");
  // set pin directions
  // TODO: already did that
  // pinMode(_dc_pin, OUTPUT);
  // pinMode(_cs_pin, OUTPUT);

  csHigh();

  // TODO: used to be:
  // if (!spi_dev->begin()) {
  //   return;
  // }

  // Serial.println("hard reset");
  co_await hardwareReset();

  // Serial.println("busy");
  // TODO: already did that
  // if (_busy_pin >= 0) {
  //   pinMode(_busy_pin, INPUT);
  // }
  // Serial.println("done!");
}

/**************************************************************************/
/*!
    @brief reset Perform a hardware reset
*/
/**************************************************************************/
picoro::Coroutine<void> EPD::hardwareReset() {
  if (haveEnablePin()) {
    // Restore power to the display, and give the regulator a moment.
    gpio_put(unsigned(_enable_pin), 1);
    co_await picoro::sleep_for(_ctx, std::chrono::milliseconds(1));
  }

  // TODO: redundant: pinMode(_reset_pin, OUTPUT);
  digitalWrite(_reset_pin, 1);
  co_await picoro::sleep_for(_ctx, std::chrono::milliseconds(10));
  digitalWrite(_reset_pin, 0);
  co_await picoro::sleep_for(_ctx, std::chrono::milliseconds(10));
  digitalWrite(_reset_pin, 1);
  co_await picoro::sleep_for(_ctx, std::chrono::milliseconds(10));
}

/**************************************************************************/
/*!
    @brief suspend until the BUSY pin goes low
*/
/**************************************************************************/
picoro::Coroutine<void> EPD::waitForBusyLow() {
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

  picoro::debug("Waiting for busy pin to go low.\n");
  co_await PinLow(_ctx, _busy_pin);
  picoro::debug("Busy pin went low.\n");
}

/**************************************************************************/
/*!
    @brief draw a single pixel on the screen
        @param x the x axis position
        @param y the y axis position
        @param color the color of the pixel
*/
/**************************************************************************/
void EPD::drawPixel(int16_t x, int16_t y, uint16_t color) {
  // std::printf("%s:%d EPD::drawPixel(%d, %d, %d)\n", __FILE__, __LINE__, int(x), int(y), int(color)); stdio_flush();
  if ((x < 0) || (x >= width()) || (y < 0) || (y >= height()))
    return;
  // std::printf("%s:%d\n", __FILE__, __LINE__); stdio_flush();

  uint8_t *black_pBuf, *color_pBuf;
  // Serial.printf("(%d, %d) -> ", x, y);

  // check rotation, move pixel around if necessary
  switch (getRotation()) {
    case 1:
  // std::printf("%s:%d\n", __FILE__, __LINE__); stdio_flush();
      std::swap(x, y);
      x = WIDTH - x - 1;
      break;
    case 2:
  // std::printf("%s:%d\n", __FILE__, __LINE__); stdio_flush();
      x = WIDTH - x - 1;
      y = HEIGHT - y - 1;
      break;
    case 3:
  // std::printf("%s:%d\n", __FILE__, __LINE__); stdio_flush();
      std::swap(x, y);
      y = HEIGHT - y - 1;
      break;
  }

  // deal with non-8-bit heights
  uint16_t _HEIGHT = HEIGHT;
  // std::printf("%s:%d\n", __FILE__, __LINE__); stdio_flush();
  if (_HEIGHT % 8 != 0) {
    // std::printf("%s:%d\n", __FILE__, __LINE__); stdio_flush();
    _HEIGHT += 8 - (_HEIGHT % 8);
  }
  // Serial.printf("(%d, %d) : ", x, y);

  uint16_t addr;
  // std::printf("%s:%d\n", __FILE__, __LINE__); stdio_flush();
  addr = ((uint32_t)(WIDTH - 1 - x) * (uint32_t)_HEIGHT + y) / 8;
  // std::printf("%s:%d\n", __FILE__, __LINE__); stdio_flush();
  // Serial.printf("0x%0x\n\r",addr);

  color_pBuf = color_buffer + addr;
  // std::printf("%s:%d\n", __FILE__, __LINE__); stdio_flush();
  black_pBuf = black_buffer + addr;
  // std::printf("%s:%d\n", __FILE__, __LINE__); stdio_flush();

  bool color_bit, black_bit;

  black_bit = layer_colors[color] & 0x1;
  // std::printf("%s:%d\n", __FILE__, __LINE__); stdio_flush();
  color_bit = layer_colors[color] & 0x2;
  // std::printf("%s:%d\n", __FILE__, __LINE__); stdio_flush();

  uint8_t bit_idx;
  bit_idx = y;
  // std::printf("%s:%d\n", __FILE__, __LINE__); stdio_flush();

  if ((color_bit && colorInverted) || (!color_bit && !colorInverted)) {
    // std::printf("%s:%d\n", __FILE__, __LINE__); stdio_flush();
    *color_pBuf &= ~(1 << (7 - bit_idx % 8));
  } else {
    // std::printf("%s:%d\n", __FILE__, __LINE__); stdio_flush();
    *color_pBuf |= (1 << (7 - bit_idx % 8));
  }

  if ((black_bit && blackInverted) || (!black_bit && !blackInverted)) {
    // std::printf("%s:%d\n", __FILE__, __LINE__); stdio_flush();
    *black_pBuf &= ~(1 << (7 - bit_idx % 8));
  } else {
    // std::printf("%s:%d\n", __FILE__, __LINE__); stdio_flush();
    *black_pBuf |= (1 << (7 - bit_idx % 8));
  }
  // std::printf("%s:%d\n", __FILE__, __LINE__); stdio_flush();
}

void EPD::writeRAMFramebufferToEPD(uint8_t* framebuffer,
                                            uint32_t framebuffer_size,
                                            uint8_t EPDlocation,
                                            bool invertdata) {
  // write image
  writeRAMCommand(EPDlocation);
  dcHigh();
  // Serial.printf("Writing from RAM location %04x: \n", &framebuffer);

  for (uint32_t i = 0; i < framebuffer_size; i++) {
    uint8_t d = framebuffer[i];
    if (invertdata)
      d = ~d;

    /*
    Serial.printf("%02x", d);
    if ((i+1) % (WIDTH/8) == 0)
      Serial.println();
    */

    SPItransfer(d);
  }
  //  Serial.println();
  csHigh();
  return;
}

/**************************************************************************/
/*!
    @brief Transfer the data stored in the buffer(s) to the display
*/
/**************************************************************************/
picoro::Coroutine<void> EPD::display(bool sleep) {
#ifdef EPD_DEBUG
  Serial.println("  Powering Up");
#endif

  co_await powerUp();

#ifdef EPD_DEBUG
  Serial.println("  Set RAM address");
#endif

  // Set X & Y ram counters
  setRAMAddress(0, 0);

#ifdef EPD_DEBUG
  Serial.println("  Write RAM buff to EPD");
#endif
  writeRAMFramebufferToEPD(buffer1, buffer1_size, 0);

  if (buffer2_size != 0) {
    // oh there's another buffer eh?
    co_await picoro::sleep_for(_ctx, std::chrono::milliseconds(2));

    // Set X & Y ram counters
    setRAMAddress(0, 0);

    writeRAMFramebufferToEPD(buffer2, buffer2_size, 1);
  }

#ifdef EPD_DEBUG
  Serial.println("  Update");
#endif
  co_await update();

  if (sleep) {
#ifdef EPD_DEBUG
    Serial.println("  Powering Down");
#endif
    co_await powerDown();
  }
}

/**************************************************************************/
/*!
    @brief Determine whether the black pixel data is the first or second buffer
    @param index 0 or 1, for primary or secondary value
    @param inverted Whether to invert the logical value
*/
/**************************************************************************/
void EPD::setBlackBuffer(int8_t index, bool inverted) {
  if (index == 0) {
    black_buffer = buffer1;
  }
  if (index == 1) {
    black_buffer = buffer2;
  }
  blackInverted = inverted;
}

/**************************************************************************/
/*!
    @brief Determine whether the color pixel data is the first or second buffer
    @param index 0 or 1, for primary or secondary value
    @param inverted Whether to invert the logical value
*/
/**************************************************************************/
void EPD::setColorBuffer(int8_t index, bool inverted) {
  if (index == 0) {
    color_buffer = buffer1;
  }
  if (index == 1) {
    color_buffer = buffer2;
  }
  colorInverted = inverted;
}

/**************************************************************************/
/*!
    @brief clear all data buffers
*/
/**************************************************************************/
void EPD::clearBuffer() {
  if (black_buffer) {
    if (blackInverted) {
      std::memset(black_buffer, 0xFF, buffer1_size);
    } else {
      std::memset(black_buffer, 0x00, buffer1_size);
    }
  }
  if (color_buffer) {
    if (colorInverted) {
      std::memset(color_buffer, 0xFF, buffer2_size);
    } else {
      std::memset(color_buffer, 0x00, buffer2_size);
    }
  }
}

/**************************************************************************/
/*!
    @brief clear the display twice to remove any spooky ghost images
*/
/**************************************************************************/
picoro::Coroutine<void> EPD::clearDisplay() {
  clearBuffer();
  co_await display();
  co_await picoro::sleep_for(_ctx, std::chrono::milliseconds(100));
  co_await display();
}

/**************************************************************************/
/*!
 */
/**************************************************************************/
picoro::Coroutine<void> EPD::EPD_commandList(const uint8_t* init_code) {
  uint8_t buf[250];

  while (init_code[0] != 0xFE) {
    uint8_t cmd = init_code[0];
    init_code++;
    uint8_t num_args = init_code[0];
    init_code++;
    if (cmd == 0xFF) {
      co_await busy_wait();
      co_await picoro::sleep_for(_ctx, std::chrono::milliseconds(num_args));
      continue;
    }
    if (num_args > sizeof(buf)) {
      std::printf("ERROR - buf not large enough!\n");
      while (1)
        delay(10);
    }

    for (int i = 0; i < num_args; i++) {
      buf[i] = init_code[0];
      init_code++;
    }
    EPD_command(cmd, buf, num_args);
  }
}

/**************************************************************************/
/*!
    @brief send an EPD command followed by data
    @param c the command to send
    @param buf the buffer of data to send
    @param len the length of the data buffer
*/
/**************************************************************************/
void EPD::EPD_command(uint8_t c, const uint8_t* buf, uint16_t len) {
  EPD_command(c, false);
  EPD_data(buf, len);
}

/**************************************************************************/
/*!
    @brief send an EPD command with no data
    @param c the command to send
    @param end if true the cs pin will be pulled high following the transaction.
   If false the cs pin will remain low.
    @returns the data byte read over the SPI bus
*/
/**************************************************************************/
uint8_t EPD::EPD_command(uint8_t c, bool end) {
  // SPI
  csHigh();
  dcLow();
  csLow();

  uint8_t data = SPItransfer(c);
#ifdef EPD_DEBUG
  Serial.print(F("\tCommand: 0x"));
  Serial.println(c, HEX);
#endif

  if (end) {
    csHigh();
  }

  return data;
}

/**************************************************************************/
/*!
    @brief send data to the display
    @param buf the data buffer to send
    @param len the length of the data buffer
*/
/**************************************************************************/
void EPD::EPD_data(const uint8_t* buf, uint16_t len) {
  // SPI
  dcHigh();

#ifdef EPD_DEBUG
  Serial.print("\tData: ");
#endif
  for (uint16_t i = 0; i < len; i++) {
    SPItransfer(buf[i]);
#ifdef EPD_DEBUG
    Serial.print("0x");
    Serial.print(buf[i], HEX);
    Serial.print(", ");
#endif
  }

#ifdef EPD_DEBUG
  Serial.println();
#endif

  csHigh();
}

/**************************************************************************/
/*!
    @brief send data to the display
    @param data the data byte to send
*/
/**************************************************************************/
void EPD::EPD_data(uint8_t data) {
  // SPI
  csHigh();
  dcHigh();
  csLow();

#ifdef DEBUG
  Serial.print("Data: ");
  Serial.print("0x");
  Serial.println(data, HEX);
#endif
  SPItransfer(data);

  csHigh();
}

/**************************************************************************/
/*!
    @brief transfer a single byte over SPI.
    @param d the data to send
    @returns the data byte read
*/
/**************************************************************************/
uint8_t EPD::SPItransfer(uint8_t d) {
  // Serial.print("-> 0x"); Serial.println((byte)d, HEX);
  // TODO: was: return spi_dev->transfer(d);
  uint8_t rx;
  (void) spi_write_read_blocking(_spi, &d, &rx, 1);
  return rx;
}

/**************************************************************************/
/*!
    @brief set chip select pin high
*/
/**************************************************************************/
void EPD::csHigh() {
  digitalWrite(_cs_pin, 1);
}

/**************************************************************************/
/*!
    @brief set chip select pin low
*/
/**************************************************************************/
void EPD::csLow() {
  digitalWrite(_cs_pin, 0);
}

/**************************************************************************/
/*!
    @brief set data/command pin high
*/
/**************************************************************************/
void EPD::dcHigh() {
  digitalWrite(_dc_pin, 1);
}

/**************************************************************************/
/*!
    @brief set data/command pin low
*/
/**************************************************************************/
void EPD::dcLow() {
  digitalWrite(_dc_pin, 0);
}

}  // namespace adafruit
