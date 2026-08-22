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

// Tuning knobs for the differential ("partial") mono update, kept out of the
// class so a console command can poke them without reaching for the panel
// object. There is one panel per program, and every one of these is here
// because it wants trying on real hardware rather than reasoning about.
//
// The waveform this describes is deliberately the simplest thing that can
// work: one group, one driving phase, one settling phase. Pixels whose old and
// new values agree are not driven at all, which is what keeps a partial from
// disturbing -- or ghosting -- the rest of the picture.
struct PartialWaveform {
  // Length of the driving phase, in frames. The panel's waveforms run at the
  // rate `frame_rate` selects, so at the 50 Hz default each frame is 20 ms.
  // Too few frames and changed pixels come out grey; too many and they bloom.
  uint8_t drive_frames = 16;

  // A quiet phase after the drive, source at VSS. Lets the pixels settle
  // before the panel powers down.
  uint8_t settle_frames = 4;

  // Repeat count for the whole group. 1 is a single pass.
  uint8_t repeat = 1;

  // LUT byte 224. 0x02 = 50 Hz; see the datasheet's Table 6-7.
  uint8_t frame_rate = 0x02;

  // Border (VBD) waveform, 0x3C, during the partial. 0x80 (VBD follows VCOM)
  // is what stopped the 2.66" panel strobing its edge.
  uint8_t border = 0x80;

  // Display Update Control 1 (0x21). Must be 0x00 here: the panels' mono init
  // sets 0x40, which bypasses the second RAM bank as zeroes -- fine for a full
  // refresh that only cares about one bank, fatal for a differential update
  // that needs the driver to compare both.
  uint8_t ram_option = 0x00;

  // The analog rails the waveform swings between: end-of-update option (0x3F),
  // gate (0x03), source VSH1/VSH2/VSL (0x04), and VCOM (0x2C). Defaults are
  // the panel's own grayscale values, which are known to suit this glass.
  // EOPT 0x22 discharges the pixels at the end; 0x07 leaves them floating.
  uint8_t end_option = 0x22;
  uint8_t gate_voltage = 0x17;
  uint8_t source_voltage[3] = {0x41, 0xA8, 0x32};
  uint8_t vcom = 0x30;

  // Use the panel's own waveform instead of the one built below.
  //
  // The OTP holds a differential black/white waveform, temperature-compensated
  // by the panel's own sensor, and `update_val` below can ask for it by name.
  // It is better than anything derived by hand from the datasheet, so it is
  // the default; the builder stays for when ghosting wants attacking directly.
  bool use_otp_waveform = true;

  // Display Update Control 2 (0x22) for the partial, as a list of stages.
  //
  // 0xFC is load-temperature + load-LUT + black/white mode + DISPLAY, leaving
  // the clock and analog powered afterwards. Loading the LUT is what fetches
  // the OTP waveform, so this and `use_otp_waveform` go together.
  //
  // 0xCF is the same minus the load bits and plus the power-down ones: it
  // displays with whatever waveform is already resident, which is what a
  // hand-built LUT needs. Pair it with `use_otp_waveform` off.
  uint8_t update_val = 0xFC;

  // What each of the five waveforms does, as a source level: 0 holds the pixel
  // (source at VSS), 1 drives it toward black (VSH1), 2 toward white (VSL), 3
  // is VSH2. These are knobs rather than constants because which (old, new)
  // bit pair selects which block is a convention the datasheet asserts and the
  // glass gets a vote on -- forcing one block at a time is how you find out
  // empirically which pixels are actually selecting it.
  //
  // The sane configuration is hold/hold for the unchanged pairs and a drive
  // each way for the changed ones.
  uint8_t level_c = 0; // VCOM reference; leave at 0
  uint8_t level_ww = 0; // was white, still white -> hold
  uint8_t level_bw = 2; // was black, now white -> drive white
  uint8_t level_wb = 1; // was white, now black -> drive black
  uint8_t level_bb = 0; // was black, still black -> hold

  // Write the old image into its bank inverted. The black/white bank spells
  // white as 1; the second bank's native meaning is "red", so its sense in
  // differential mode is the obvious thing to have backwards.
  bool invert_old = false;
};

inline PartialWaveform partial_waveform;

/**************************************************************************/
/*!
    @brief  Class for interfacing with SSD1683 EPD drivers
*/
/**************************************************************************/
class SSD1683 : public EPD {
 public:
  SSD1683(int width, int height, async_context_t* ctx, const EPD::Pins& pins);
  ~SSD1683();

  picoro::Coroutine<void> begin();
  picoro::Coroutine<void> powerUp();
  picoro::Coroutine<void> update();
  picoro::Coroutine<void> powerDown();

  // --- Partial (differential) update ------------------------------------
  // Flash-free update of the mono framebuffer. The driver holds two RAM banks
  // -- 0x24 for the new image, 0x26 for the old -- and in black/white mode it
  // picks one of five waveforms per pixel from the pair of bits it finds
  // there: LUTWW, LUTBW, LUTWB, LUTBB, plus LUTC for VCOM. Load a waveform
  // that leaves WW and BB unmoved and only the pixels that actually changed
  // get driven.
  //
  // Usage: a normal display() to lay down a clean baseline, snapshotDisplayed()
  // to record it, then redraw the framebuffer and call displayPartial() for
  // each change. displayPartial() maintains the baseline thereafter.
  //
  // Mono only; grayscale-4 already spends all four waveforms on tone levels.
  picoro::Coroutine<void> displayPartial(bool sleep = false);

  // The same, scoped to a rectangle given in GFX coordinates.
  //
  // Only the gate lines and source bytes the rectangle covers are addressed,
  // so every pixel outside it is left undriven -- and e-ink being bistable,
  // undriven means unchanged. That is what lets a black-and-white field tick
  // over on top of a grayscale picture the differential waveform could not
  // itself have drawn: it never touches it.
  //
  // The rectangle is rounded outward to whole bytes along the source axis (8
  // pixels), since that is the granularity the RAM window addresses. Pixels in
  // that rounding are redrawn along with the rest, so keep the box clear of
  // anything that has to stay grayscale.
  picoro::Coroutine<void> displayPartial(int x, int y, int width, int height,
                                         bool sleep = false);

  // Record the current framebuffer as "what is on the glass" -- the baseline
  // the next displayPartial() diffs against. Call once after the baseline
  // display(); displayPartial() keeps it current from then on.
  void snapshotDisplayed();

  // Whether a baseline exists. Without one, displayPartial() falls back to a
  // full refresh.
  bool haveSnapshot() const {
    return _prev_buffer != nullptr;
  }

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
  // Map a GFX-space rectangle into the controller's own frame: the range of
  // gate lines it covers, and the range of source bytes. Applies the same
  // rotation `drawPixel` does, so the two cannot disagree about where a
  // pixel is.
  void panelBounds(int x, int y, int width, int height, uint16_t* gate_first,
                   uint16_t* gate_last, uint16_t* byte_first, uint16_t* byte_last) const;

  // Stream one rectangle of `framebuffer` into RAM bank `location`. The bytes
  // of each gate line are contiguous, so this is one run per line; the RAM
  // address counter wraps within the window the caller has set.
  void writeRAMWindowToEPD(const uint8_t* framebuffer, uint8_t location, bool invert,
                           uint16_t gate_first, uint16_t gate_last, uint16_t byte_first,
                           uint16_t byte_last);

  uint8_t writeRAMCommand(uint8_t index);
  picoro::Coroutine<void> busy_wait();

  void _init();

  // Render `partial_waveform` into the 227-byte block that command 0x32 wants,
  // in the black/white layout of the datasheet's Figure 6-7.
  void buildPartialLUT(uint8_t lut[227]) const;

  // Copy of the last committed framebuffer: what displayPartial() loads into
  // the "old" bank. Lazily allocated by snapshotDisplayed().
  uint8_t* _prev_buffer = nullptr;

  // Source lines rounded up to a whole number of bytes. The RAM is addressed
  // in 8-pixel units along this axis, and the frame buffer is laid out with
  // this many bytes per gate line.
  uint16_t sourceBytes() const;
};

}  // namespace adafruit
