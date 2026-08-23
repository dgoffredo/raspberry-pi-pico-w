#include <display.h>
#include <dithered_text.h>

#include <adafruit/panels/ThinkInk_420_Grayscale4_MFGN.h>

#include <pico/status_led.h>

#include <libschrift/schrift.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace {

constexpr unsigned mono[] = {adafruit::EPD_WHITE, adafruit::EPD_BLACK};

constexpr int kPartialsPerFull = 20;

// The rotation that puts the panel the way up the readout is laid out for.
//
// The 4.2" panel's native geometry is portrait -- 300 gate lines by 400 source
// lines -- so its `begin` turns it a quarter turn to the 400x300 landscape the
// readout assumes, and everything here is relative to that. Reading the box
// upside down is another half turn on top. (The 2.66" panel was already
// landscape natively, which is why this used to be 0.)
constexpr std::uint8_t kUprightRotation = 1;
constexpr std::uint8_t kUpsideDownRotation = kUprightRotation + 2;

template <typename T>
picoro::Coroutine<T> withPanel(Display& display, picoro::Coroutine<T> inner)
{
    struct LEDGuard {
        LEDGuard() {
            colored_status_led_set_on_with_color(
                PICO_COLORED_STATUS_LED_COLOR_FROM_RGB(0x01, 0x00, 0x01));
        }
        ~LEDGuard() { colored_status_led_set_state(false); }
    };

    // LEDGuard led_guard;

    Display::PanelGuard guard(display);

    co_return co_await inner;
}

void drawReadout(adafruit::ThinkInk_420_Grayscale4_MFGN& eink, SFT_Font* font,
                 const FontInfo& font_info, const Display::Time& time, short co2_ppm,
                 const Display::Temperature& temperature,
                 std::uint8_t humidity_percent) {
  using dithered_text::appendFixedWidthDigits;

  char co2[32];
  char* p = appendFixedWidthDigits(co2, co2 + sizeof co2, unsigned(co2_ppm), 4);
  p += std::snprintf(p, co2 + sizeof co2 - p, " ppm CO₂");

  char temp_and_time[32];
  p = appendFixedWidthDigits(temp_and_time, temp_and_time + sizeof temp_and_time,
                             temperature.display(), 2);
  p += std::snprintf(p, temp_and_time + sizeof temp_and_time - p, "°%c ",
                     temperature.unit == Display::Temperature::Unit::Celsius ? 'C' : 'F');
  p = appendFixedWidthDigits(p, temp_and_time + sizeof temp_and_time, time.hour12, 2);
  p += std::snprintf(p, temp_and_time + sizeof temp_and_time - p, ":");
  p = appendFixedWidthDigits(p, temp_and_time + sizeof temp_and_time, time.minute, 2,
                             /*zeroFill=*/true);
  p += std::snprintf(p, temp_and_time + sizeof temp_and_time - p, " %s",
                     time.meridiem == Display::Time::Meridiem::AM ? "AM" : "PM");

  char humid[32];
  p = appendFixedWidthDigits(humid, humid + sizeof humid, humidity_percent, 2);
  p += std::snprintf(p, humid + sizeof humid - p, "%% Humidity");

  const dithered_text::TextLine lines[] = {
      {co2, font_info.size},
      {temp_and_time, font_info.size},
      {humid, font_info.size},
  };
  const dithered_text::Layout layout{
      .marginX = font_info.marginX,
      .offsetY = font_info.offsetY,
      .extraLeading = font_info.extraLeading,
      .dither = false,
      .roundUpThreshold = font_info.roundUpThreshold,
  };

  eink.clearBuffer();
  dithered_text::render(
      font, eink.width(), eink.height(), lines, mono,
      [&](int x, int y, unsigned color) { eink.drawPixel(x, y, color); }, layout);
}

}  // namespace

float Display::Temperature::value() const {
  if (unit == Unit::Celsius) {
    return celsius;
  } else {
    return celsius * 9 / 5 + 32;
  }
}

std::uint8_t Display::Temperature::display() const {
  return std::round(std::clamp(value(), 0.0f, 99.0f));
}

Display::Display() {
    time.hour12 = 12;
    time.minute = 45;
    time.meridiem = Time::Meridiem::PM;
    co2_ppm = 1200;
    temperature.celsius = 24.44;
    temperature.unit = Temperature::Unit::Fahrenheit;
    humidity_percent = 48;
    font = nullptr;
    upside_down = false;
    custom_message_id = 0;
    full_refresh_id = 0;
    dirty = false;
    panel_busy = false;
}

void Display::requestPartialUpdate(PartialUpdate update) {
    partial_update = std::move(update);
}

Display::PartialUpdate Display::takePartialUpdate() {
    return std::exchange(partial_update, nullptr);
}

void Display::setCustomMessage(CustomMessage message) {
    custom_message = std::move(message);
    ++custom_message_id;
}

void Display::clearCustomMessage() {
    custom_message = nullptr;
    ++custom_message_id;
}

const Display::CustomMessage& Display::customMessage() const {
    return custom_message;
}

unsigned Display::customMessageID() const {
    return custom_message_id;
}

void Display::requestFullRefresh() {
    ++full_refresh_id;
}

unsigned Display::fullRefreshID() const {
    return full_refresh_id;
}

Display::UpdateAwaitable::UpdateAwaitable(Display& display)
: display(display), inner(display.broadcaster.next()) {}

bool Display::UpdateAwaitable::await_ready() {
    return display.dirty;
}

void Display::UpdateAwaitable::await_suspend(std::coroutine_handle<> continuation) {
    inner.await_suspend(continuation);
}

void Display::UpdateAwaitable::await_resume() {
    display.dirty = false;
}

void Display::notifyOfUpdate() {
    dirty = true;
    broadcaster.publish(Void{});
}

Display::UpdateAwaitable Display::waitForUpdate() {
    return UpdateAwaitable(*this);
}

bool Display::panelBusy() const {
    return panel_busy;
}

Display::PanelIdleAwaitable::PanelIdleAwaitable(Display& display)
: display(display), inner(display.panel_idle_broadcaster.next()) {}

bool Display::PanelIdleAwaitable::await_ready() {
    return !display.panel_busy;
}

void Display::PanelIdleAwaitable::await_suspend(std::coroutine_handle<> continuation) {
    inner.await_suspend(continuation);
}

void Display::PanelIdleAwaitable::await_resume() {}

Display::PanelIdleAwaitable Display::waitForPanelIdle() {
    return PanelIdleAwaitable(*this);
}

Display::PanelGuard::PanelGuard(Display& display) : display(display) {
    display.panel_busy = true;
}

Display::PanelGuard::~PanelGuard() {
    // Clear the flag before publishing, so a waiter resumed from here sees an
    // idle panel rather than the one it was waiting on.
    display.panel_busy = false;
    display.panel_idle_broadcaster.publish(Void{});
}

picoro::Coroutine<void> display_server(picoline::Console& console, adafruit::ThinkInk_420_Grayscale4_MFGN& eink, Display& display) {
  const FontInfo* font_info = nullptr;
  SFT_Font* font = nullptr;
  Display::Time time = {};
  short co2_ppm = 0;
  Display::Temperature temperature = {};
  std::uint8_t humidity_percent = 0;

  bool full_redraw_pending = true;
  int partials_since_full = 0;
  // Whether the glass still holds something `snapshotDisplayed`'s baseline
  // describes. A grayscale refresh leaves a picture the mono framebuffer has
  // no way to express, so nothing may be updated differentially against it.
  bool baseline_stale = false;
  unsigned custom_message_id = 0;
  unsigned full_refresh_id = 0;
  // `begin` leaves the panel upright, so start out agreeing with it.
  bool upside_down = false;

  co_await withPanel(display, eink.begin(adafruit::THINKINK_MONO));

  for (;; co_await display.waitForUpdate()) {
    // Flipping moves every pixel, so the next update has to be a full refresh
    // rather than a partial one -- a partial over an inverted image ghosts the
    // old picture badly.
    bool rotation_changed = false;
    if (upside_down != display.upside_down) {
      upside_down = display.upside_down;
      eink.setRotation(upside_down ? kUpsideDownRotation : kUprightRotation);
      rotation_changed = true;
      full_redraw_pending = true;
    }

    const FontInfo* const wanted = display.font ? display.font : fonts;
    bool font_changed = false;
    if (wanted != font_info) {
      if (font) {
        sft_freefont(font);
        font = nullptr;
      }
      font = sft_loadmem(wanted->ttf.data(), wanted->ttf.size());
      if (font == nullptr) {
        console.printf("truetype: failed to load embedded font\n");
        co_return;
      }
      font_info = wanted;
      font_changed = true;
    }

    // A one-shot windowed update, which is neither a custom message nor the
    // readout: it redraws part of the frame buffer and commits just that
    // rectangle, leaving the rest of the glass exactly as it was.
    if (Display::PartialUpdate update = display.takePartialUpdate()) {
      // A differential waveform is mono, and `drawPixel` encodes as it draws,
      // so the ink mode has to be right before the update draws anything.
      eink.setInkMode(adafruit::THINKINK_MONO);
      const Display::Rect box = update(eink, *font_info, font);
      if (box.width > 0 && box.height > 0) {
        // Both banks, in full, even though only `box` changed.
        //
        // The RAM window bounds addressing, not the refresh: the panel scans
        // the whole frame regardless, so anything stale in RAM gets driven.
        // Writing a window and leaving the rest alone put the grayscale
        // picture's two bit-planes in front of a differential waveform, which
        // read them as (old, new) pairs and painted a negated Kermit.
        //
        // Sending both banks in full costs about 30 kB of SPI and makes the
        // rest of the screen safe by construction instead of by assumption:
        // outside `box` the baseline and the frame buffer are identical, and
        // a differential waveform holds a pixel whose old and new agree. Held
        // means undriven, and undriven grayscale stays grayscale.
        co_await withPanel(display, eink.displayPartial(true));
        ++partials_since_full;
      }
      continue;
    }

    const bool custom_changed = custom_message_id != display.customMessageID();
    custom_message_id = display.customMessageID();

    const bool refresh_requested = full_refresh_id != display.fullRefreshID();
    full_refresh_id = display.fullRefreshID();
    if (refresh_requested) {
      full_redraw_pending = true;
    }

    if (display.customMessage()) {
      if (custom_changed || font_changed || refresh_requested || rotation_changed) {
        Display::Refresh refresh = display.customMessage()(eink, *font_info, font);

        // The message is free to draw in another ink mode (the banner draws in
        // grayscale), which rules out a differential update: only mono has one.
        const bool grayscale = eink.getMode() != adafruit::THINKINK_MONO;
        if (refresh == Display::Refresh::partial &&
            (grayscale || rotation_changed || baseline_stale)) {
          // A partial over a picture the baseline does not describe ghosts the
          // old one badly -- and flipping the screen moves every pixel.
          refresh = Display::Refresh::full;
        }

        if (refresh == Display::Refresh::full) {
          co_await withPanel(display, eink.display(true));
          if (grayscale) {
            // Put the panel back for the readout, and take a baseline anyway.
            // It describes the glass only where the message drew in black and
            // white -- meaningless over the grayscale, but exactly right for
            // the rectangle a windowed partial update is allowed to touch.
            // `baseline_stale` still bars a *full-screen* partial, which would
            // diff the gray areas and get them wrong.
            eink.setInkMode(adafruit::THINKINK_MONO);
            eink.snapshotDisplayed();
            baseline_stale = true;
          } else {
            eink.snapshotDisplayed();
            baseline_stale = false;
          }
          partials_since_full = 0;
        } else {
          co_await withPanel(display, eink.displayPartial(true));
          ++partials_since_full;
        }
        full_redraw_pending = true;
      }
      continue;
    }

    const bool data_changed =
        time.hour12 != display.time.hour12 ||
        time.minute != display.time.minute ||
        time.meridiem != display.time.meridiem ||
        co2_ppm != display.co2_ppm ||
        temperature.display() != display.temperature.display() ||
        temperature.unit != display.temperature.unit ||
        humidity_percent != display.humidity_percent;

    if (data_changed || font_changed || full_redraw_pending) {
      time = display.time;
      co2_ppm = display.co2_ppm;
      temperature = display.temperature;
      humidity_percent = display.humidity_percent;

      drawReadout(eink, font, *font_info, time, co2_ppm, temperature, humidity_percent);

      if (font_changed || full_redraw_pending || baseline_stale ||
          partials_since_full >= kPartialsPerFull) {
        co_await withPanel(display, eink.display(true));
        eink.snapshotDisplayed();
        baseline_stale = false;
        partials_since_full = 0;
        full_redraw_pending = false;
      } else {
        co_await withPanel(display, eink.displayPartial(true));
        ++partials_since_full;
      }
    }
  }
}
