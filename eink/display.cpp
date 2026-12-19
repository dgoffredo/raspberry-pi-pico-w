#include <display.h>
#include <dithered_text.h>

#include <adafruit/panels/ThinkInk_266_Grayscale4_MFGN.h>

#include <libschrift/schrift.h>

#include <pico/cyw43_arch.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace {

constexpr unsigned mono[] = {adafruit::EPD_WHITE, adafruit::EPD_BLACK};

constexpr int kPartialsPerFull = 20;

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

void drawReadout(adafruit::ThinkInk_266_Grayscale4_MFGN& eink, SFT_Font* font,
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

picoro::Coroutine<void> display_server(picoline::Console& console, adafruit::ThinkInk_266_Grayscale4_MFGN& eink, Display& display) {
  const FontInfo* font_info = nullptr;
  SFT_Font* font = nullptr;
  Display::Time time = {};
  short co2_ppm = 0;
  Display::Temperature temperature = {};
  std::uint8_t humidity_percent = 0;

  bool full_redraw_pending = true;
  int partials_since_full = 0;
  unsigned custom_message_id = 0;
  unsigned full_refresh_id = 0;
  // `begin` leaves the panel at rotation 0, so start out agreeing with it.
  bool upside_down = false;

  co_await withPanel(display, eink.begin(adafruit::THINKINK_MONO));

  for (;; co_await display.waitForUpdate()) {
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

      if (font_changed || full_redraw_pending ||
          partials_since_full >= kPartialsPerFull) {
        co_await withPanel(display, eink.display(true));
        eink.snapshotDisplayed();
        partials_since_full = 0;
        full_redraw_pending = false;
      } else {
        co_await withPanel(display, eink.displayPartial(true));
        ++partials_since_full;
      }
    }
  }
}
