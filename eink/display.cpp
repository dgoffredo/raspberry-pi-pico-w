#include <display.h>
#include <readout.h>

#include <adafruit/panels/ThinkInk_420_Grayscale4_MFGN.h>

#include <pico/status_led.h>

#include <libschrift/schrift.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace {

// How many differential updates to allow before flushing with a full refresh.
//
// Every partial leaves a little of the old image behind, and it accumulates.
// 20 was inherited from the three-line readout, whose whole screen was about
// 3,000 pixels of ink at em 46. The emphasis readout moves four times that in
// a single update -- around 13,000 pixels when the hero's digits change -- so
// the same count buys four times the residue.
//
// Tunable from the console (`set partials`) because the right value is a
// judgement about how much ghosting is worse than how much flashing, and that
// is not a thing to decide away from the glass.
int partials_per_full = 15;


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
    date = {};
    theme = nullptr;
    emphasis = Emphasis::Co2;
    upside_down = false;
    low_battery = false;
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

// Whether the readout's chrome is drawn in four-level grayscale. False draws
// the same layout in black and white, which is worth having on the console:
// the grayscale layer is the one part of this design that cannot be verified
// by reading code, so being able to A/B it on the glass is worth a flag.
bool chrome_is_grayscale = true;

void set_chrome_grayscale(bool grayscale) { chrome_is_grayscale = grayscale; }
bool chrome_grayscale() { return chrome_is_grayscale; }

void set_partials_per_full(int partials) { partials_per_full = partials; }
int partials_per_full_setting() { return partials_per_full; }

picoro::Coroutine<void> display_server(picoline::Console& console, adafruit::ThinkInk_420_Grayscale4_MFGN& eink, Display& display) {
  // The theme's two faces. They are often the same FontInfo, in which case the
  // same SFT_Font serves both and only one is owned.
  const FontInfo* numerals_info = nullptr;
  const FontInfo* labels_info = nullptr;
  SFT_Font* numerals = nullptr;
  SFT_Font* labels = nullptr;

  const Theme* theme = nullptr;
  Emphasis emphasis = Emphasis::Co2;
  Display::Date date = {};
  bool low_battery = false;
  SensorReading shown = {};

  // Where the fields go, for this theme and this emphasis. Recomputed only
  // when the chrome is redrawn, because it depends on nothing else -- see
  // ReadoutFit.
  ReadoutFit fit = {};
  bool chrome_grayscale_shown = chrome_is_grayscale;

  bool full_redraw_pending = true;
  int partials_since_full = 0;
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

    const Theme* const wanted = display.theme ? display.theme : themes;
    bool theme_changed = false;
    if (wanted != theme) {
      // Free in the right order: when the two faces are the same FontInfo they
      // share one SFT_Font, and freeing it twice is a double free.
      if (labels && labels != numerals) {
        sft_freefont(labels);
      }
      if (numerals) {
        sft_freefont(numerals);
      }
      numerals = labels = nullptr;

      numerals = sft_loadmem(wanted->numerals->ttf.data(), wanted->numerals->ttf.size());
      labels = wanted->labels == wanted->numerals
                   ? numerals
                   : sft_loadmem(wanted->labels->ttf.data(), wanted->labels->ttf.size());
      if (numerals == nullptr || labels == nullptr) {
        console.printf("truetype: failed to load embedded font\n");
        co_return;
      }
      theme = wanted;
      numerals_info = theme->numerals;
      labels_info = theme->labels;
      theme_changed = true;
    }
    (void)labels_info;

    // A one-shot windowed update, which is neither a custom message nor the
    // readout: it redraws part of the frame buffer and commits just that
    // rectangle, leaving the rest of the glass exactly as it was.
    if (Display::PartialUpdate update = display.takePartialUpdate()) {
      // A differential waveform is mono, and `drawPixel` encodes as it draws,
      // so the ink mode has to be right before the update draws anything.
      eink.setInkMode(adafruit::THINKINK_MONO);
      const Display::Rect box = update(eink, *numerals_info, numerals);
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
      if (custom_changed || theme_changed || refresh_requested || rotation_changed) {
        Display::Refresh refresh = display.customMessage()(eink, *numerals_info, numerals);

        // The message is free to draw in another ink mode (the banner draws in
        // grayscale), which rules out a differential update: only mono has one.
        const bool grayscale = eink.getMode() != adafruit::THINKINK_MONO;
        if (refresh == Display::Refresh::partial && (grayscale || rotation_changed)) {
          // Only mono has a differential update, and flipping the screen moves
          // every pixel.
          //
          // A stale baseline deliberately does NOT force a full refresh here,
          // though it used to. A message like the theme or emphasis modal
          // draws a small box and leaves the rest of the frame buffer alone --
          // so outside that box the buffer is byte-identical to the baseline,
          // those pixels are held, and held grayscale stays grayscale. Only
          // inside the box does the baseline have to be right, and there the
          // message has just filled it with paper.
          //
          // What the flag cost was the whole point of the button: the FIRST
          // press after a readout refresh went to a full flash of a second or
          // more, and only later presses felt instant. Tactile response is
          // what a modal is for.
          //
          // The case this gives up is a modal over a genuinely grayscale
          // picture -- the photo clock -- where the box would ghost whatever
          // it covers. The readout's own modal lands on the hero field, which
          // is mono, so there it is not merely acceptable but exact.
          refresh = Display::Refresh::full;
        }

        if (refresh == Display::Refresh::full) {
          co_await withPanel(display, eink.display(true));
          if (grayscale) {
            // Put the panel back for the readout before taking the baseline.
            eink.setInkMode(adafruit::THINKINK_MONO);
          }
          eink.snapshotDisplayed();
          partials_since_full = 0;
        } else {
          co_await withPanel(display, eink.displayPartial(true));
          ++partials_since_full;
        }
        full_redraw_pending = true;
      }
      continue;
    }

    // The readout, in two layers. The chrome -- icon, header, rules -- is
    // grayscale and seldom changes; the fields are mono and change every time
    // the data does. Which layer has to be redrawn is what decides between a
    // full refresh and a differential one.
    const SensorReading latest = sensor_reading_of(display);
    const bool data_changed = shown.time.hour12 != latest.time.hour12 ||
                              shown.time.minute != latest.time.minute ||
                              shown.time.meridiem != latest.time.meridiem ||
                              shown.co2_ppm != latest.co2_ppm ||
                              shown.temperature.display() != latest.temperature.display() ||
                              shown.temperature.unit != latest.temperature.unit ||
                              shown.humidity_percent != latest.humidity_percent;

    // The date is chrome: it changes once a day, at local midnight, and the
    // header it lives in is not something a differential update may touch.
    const bool date_changed = emphasis == Emphasis::Time &&
                              (date.month != latest.date.month || date.day != latest.date.day ||
                               date.day_of_week != latest.date.day_of_week);
    const bool low_battery_changed = low_battery != display.low_battery;
    const bool emphasis_changed = emphasis != display.emphasis;
    const bool chrome_mode_changed = chrome_grayscale_shown != chrome_is_grayscale;

    // Ghosting is what the periodic flush is for: a differential waveform
    // leaves a little of the old image behind every time, and only a full
    // refresh clears it.
    const bool chrome_stale = theme_changed || emphasis_changed || date_changed ||
                              low_battery_changed || chrome_mode_changed || full_redraw_pending ||
                              partials_since_full >= partials_per_full;

    if (!data_changed && !chrome_stale) {
      continue;
    }

    shown = latest;
    emphasis = display.emphasis;
    date = latest.date;
    low_battery = display.low_battery;

    if (chrome_stale) {
      chrome_grayscale_shown = chrome_is_grayscale;
      fit = readout_fit(numerals, labels, *theme, emphasis, shown.temperature.unit);

      // Ink mode first, and it must STAY set until the refresh: `display()`
      // uses whichever init code and update value the mode last installed, so
      // switching back to mono before the refresh would put the grayscale
      // chrome on the glass through the mono waveform.
      draw_chrome(eink, labels, *theme, emphasis, date, chrome_grayscale_shown,
                  low_battery);

      // The fields go down on top of it, still in that mode but in black and
      // white only. That costs nothing: EPD_WHITE is 0b00 and EPD_BLACK is
      // 0b11 in grayscale against 0b00 and 0b01 in mono, and only bit 0
      // reaches the bank a differential update diffs -- so these pixels land
      // in buffer 1 exactly as mono would have written them.
      draw_fields(eink, numerals, labels, *theme, emphasis, fit, shown);

      co_await withPanel(display, eink.display(true));

      // Now put the panel back for the partials that follow, and take the
      // baseline.
      //
      // Over grayscale chrome that baseline is a half-truth, and it is worth
      // being precise about which half. EPD_WHITE and EPD_BLACK encode the
      // same in bank 1 in both ink modes, so wherever the chrome drew paper or
      // full ink the baseline is exactly right. EPD_LIGHT and EPD_DARK do not:
      // light sets the bit and dark clears it, so the baseline reads them as
      // black and white respectively. It is wrong precisely at the icon's
      // mid-tones and the header's gray.
      //
      // That is survivable, and it is why there is no longer a flag guarding
      // it. A differential update drives a pixel only where the frame buffer
      // DIFFERS from the baseline, and nothing ever redraws the chrome in
      // mono -- so those pixels are always held, and a held pixel keeps
      // whatever it is showing. The half-truth is never consulted.
      eink.setInkMode(adafruit::THINKINK_MONO);
      eink.snapshotDisplayed();
      partials_since_full = 0;
      full_redraw_pending = false;
      continue;
    }

    // Only the numbers moved. Redraw them and diff: outside the rectangles the
    // frame buffer still equals the baseline, so those pixels are held, and a
    // held pixel keeps whatever it is showing -- grayscale included.
    eink.setInkMode(adafruit::THINKINK_MONO);

    draw_fields(eink, numerals, labels, *theme, emphasis, fit, shown);
    co_await withPanel(display, eink.displayPartial(true));
    ++partials_since_full;
  }
}
