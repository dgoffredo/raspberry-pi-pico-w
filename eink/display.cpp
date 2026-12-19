#include <display.h>
#include <readout.h>

#include <adafruit/panels/ThinkInk_266_Grayscale4_MFGN.h>

#include <libschrift/schrift.h>

#include <picoro/sleep.h>

#include <pico/cyw43_arch.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

namespace {

int max_partials = 20;

std::uint8_t settle_frames = 2;

template <typename T>
picoro::Coroutine<T> withPanel(Display& display, picoro::Coroutine<T> inner)
{
    // TODO
    /*struct Guard {
        Guard() { cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, 1); }
        ~Guard() { cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, 0); }
    } guard;*/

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
    theme = themes;
    layout = Layout::Header;
    mono_chrome = false;
    emphasis = Emphasis::Co2;
    upside_down = false;
    custom_message_id = 0;
    full_refresh_id = 0;
    dirty = false;
    panel_busy = false;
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

void set_partial_settle(std::uint8_t frames) { settle_frames = frames; }
std::uint8_t partial_settle() { return settle_frames; }

void set_partials_per_full(int partials) { max_partials = partials; }
int partials_per_full() { return max_partials; }

picoro::Coroutine<void> display_server(async_context_t* ctx, picoline::Console& console, adafruit::ThinkInk_266_Grayscale4_MFGN& eink, Display& display) {
  const Theme* theme = nullptr;
  SFT_Font* numerals = nullptr;
  SFT_Font* labels = nullptr;  // often the same as `numerals`
  Layout layout = {};
  bool mono_chrome = false;
  Emphasis emphasis = {};
  ReadoutFit fit = {};
  SensorReading shown = {};

  bool full_redraw_pending = true;
  int partials_since_full = 0;
  unsigned custom_message_id = 0;
  unsigned full_refresh_id = 0;
  // `begin` leaves the panel at rotation 0, so start out agreeing with it.
  bool upside_down = false;

  co_await withPanel(display, eink.begin(adafruit::THINKINK_MONO));

  for (;; co_await display.waitForUpdate()) {
    // `notifyOfUpdate` resumes us on top of whoever called it, and drawing
    // text takes most of the stack. Start over from the event loop.
    co_await picoro::sleep_for(ctx, std::chrono::milliseconds(1));

    // Flipping moves every pixel, so the next update has to be a full refresh
    // rather than a partial one -- a partial over an inverted image ghosts the
    // old picture badly.
    bool rotation_changed = false;
    if (upside_down != display.upside_down) {
      upside_down = display.upside_down;
      eink.setRotation(upside_down ? 2 : 0);
      rotation_changed = true;
      full_redraw_pending = true;
    }

    eink.settle_frames = settle_frames;

    const bool theme_changed = theme != display.theme;
    if (theme_changed) {
      theme = display.theme;
      if (labels != numerals) {
        sft_freefont(labels);
      }
      sft_freefont(numerals);
      numerals = sft_loadmem(theme->numerals->ttf.data(), theme->numerals->ttf.size());
      labels = theme->labels == theme->numerals
                   ? numerals
                   : sft_loadmem(theme->labels->ttf.data(), theme->labels->ttf.size());
      if (numerals == nullptr || labels == nullptr) {
        console.printf("truetype: failed to load embedded font\n");
        co_return;
      }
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
        Display::Refresh refresh = display.customMessage()(eink, *theme->numerals, numerals);
        const bool grayscale = eink.getMode() != adafruit::THINKINK_MONO;
        if (rotation_changed || grayscale) {
          refresh = Display::Refresh::full;
        }
        if (refresh == Display::Refresh::full) {
          co_await withPanel(display, eink.display(true));
          if (grayscale) {
            // Before taking the baseline, which has to be in mono's terms.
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

    const SensorReading latest = sensor_reading_of(display);
    const bool data_changed =
        shown.time.hour12 != latest.time.hour12 ||
        shown.time.minute != latest.time.minute ||
        shown.time.meridiem != latest.time.meridiem ||
        shown.co2_ppm != latest.co2_ppm ||
        shown.temperature.display() != latest.temperature.display() ||
        shown.temperature.unit != latest.temperature.unit ||
        shown.humidity_percent != latest.humidity_percent;

    // Whether something has changed that a partial update cannot draw.
    const bool chrome_changed =
        layout != display.layout ||
        (display.layout == Layout::Header &&
         (emphasis != display.emphasis || mono_chrome != display.mono_chrome ||
          (display.emphasis == Emphasis::Time && shown.date != latest.date)));

    if (!data_changed && !chrome_changed && !theme_changed && !full_redraw_pending) {
      continue;
    }

    const bool full = chrome_changed || theme_changed || full_redraw_pending ||
                      partials_since_full >= max_partials;
    shown = latest;
    layout = display.layout;
    mono_chrome = display.mono_chrome;
    emphasis = display.emphasis;

    if (layout == Layout::Lines) {
      eink.clearBuffer();
      draw_lines(eink, numerals, *theme->numerals, shown);
    } else {
      if (full) {
        // The mode has to stay put until after the refresh.
        eink.setInkMode(mono_chrome ? adafruit::THINKINK_MONO
                                    : adafruit::THINKINK_GRAYSCALE4);
        eink.clearBuffer();
        fit = readout_fit(numerals, labels, *theme, emphasis);
        draw_chrome(eink, labels, *theme, emphasis, shown.date);
      }
      draw_fields(eink, numerals, labels, *theme, fit, shown);
    }

    if (full) {
      co_await withPanel(display, eink.display(true));
      // Before taking the baseline, which has to be in mono's terms.
      eink.setInkMode(adafruit::THINKINK_MONO);
      eink.snapshotDisplayed();
      partials_since_full = 0;
      full_redraw_pending = false;
    } else {
      co_await withPanel(display, eink.displayPartial(true));
      ++partials_since_full;
    }
  }
}
