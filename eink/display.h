#pragma once

#include <fonts.h>
#include <picoline.h>
#include <theme.h>

#include <adafruit/EPD.h>
#include <adafruit/panels/ThinkInk_266_Grayscale4_MFGN.h>

#include <libschrift/schrift.h>

#include <picoro/broadcaster.h>
#include <picoro/coroutine.h>

#include <pico/async_context.h>

#include <cstdint>
#include <functional>

class Display {
    struct Void {};
    picoro::Broadcaster<Void> broadcaster;
    picoro::Broadcaster<Void> panel_idle_broadcaster;

    class UpdateAwaitable {
        Display& display;
        picoro::NextAwaitable<Void> inner;

    public:
        explicit UpdateAwaitable(Display& display);
        bool await_ready();
        void await_suspend(std::coroutine_handle<> continuation);
        void await_resume();
    };

    class PanelIdleAwaitable {
        Display& display;
        picoro::NextAwaitable<Void> inner;

    public:
        explicit PanelIdleAwaitable(Display& display);
        bool await_ready();
        void await_suspend(std::coroutine_handle<> continuation);
        void await_resume();
    };

public:
    struct Time {
        std::uint8_t hour;  // 0 to 23
        std::uint8_t minute;
        enum class Format : std::uint8_t { TwelveHour, TwentyFourHour } format;
        bool operator==(const Time&) const = default;
    } time;
    short co2_ppm;
    struct Temperature {
        float celsius;
        enum class Unit : std::uint8_t { Celsius, Fahrenheit } unit;
        float value() const;
        std::uint8_t display() const;
    } temperature;
    std::uint8_t humidity_percent;
    // The local date. Zeroes until the clock has been read.
    struct Date {
        std::uint8_t month;
        std::uint8_t day;
        std::uint8_t day_of_week;  // 1 is Sunday
        bool operator==(const Date&) const = default;
    } date;
    const Theme* theme;
    Layout layout;
    // Draw the parts of the readout that seldom change in black and white too.
    // It costs them their antialiasing, and spares the slow grayscale refresh.
    bool mono_chrome;
    Emphasis emphasis;
    // Turn the picture 180 degrees, for reading the box upside down. The panel
    // has no orientation of its own; this is GFX rotation 2, applied in
    // `EPD::drawPixel` as it maps a pixel into the frame buffer.
    bool upside_down;
    // A rectangle in panel coordinates.
    struct Rect {
        int x, y, width, height;
    };

    enum class Refresh { partial, full };

    // Draws the screen and says how to refresh it.
    //
    // A message may call `eink.setInkMode` first, to draw in something other
    // than mono. Only mono has a differential update, so a message that does
    // this gets a full refresh regardless, and `display_server` puts the panel
    // back into mono afterwards.
    using CustomMessage =
        std::function<Refresh(adafruit::EPD& eink, const FontInfo& font_info, SFT_Font* font)>;

    void setCustomMessage(CustomMessage message);
    void clearCustomMessage();
    const CustomMessage& customMessage() const;
    unsigned customMessageID() const;

    void requestFullRefresh();
    unsigned fullRefreshID() const;

    void notifyOfUpdate();
    UpdateAwaitable waitForUpdate();

    // True while `display_server` is driving the panel. Every panel operation
    // ends by putting the panel into deep sleep, so when this is false the
    // panel is already asleep and it is safe to reset the microcontroller.
    bool panelBusy() const;

    // Suspends until the panel is idle, resuming immediately if it already is.
    //
    // CAUTION: the waiter is resumed from ~PanelGuard, which runs as the
    // `withPanel` coroutine completes -- so the continuation runs nested
    // inside `display_server`'s own resumption, not on a fresh stack. A waiter
    // that suspends promptly (as `enter_bootsel` does, on a sleep) unwinds
    // back out harmlessly. One that instead does real work -- above all one
    // that touches the panel -- would be re-entering the display server while
    // it is still finishing an operation.
    PanelIdleAwaitable waitForPanelIdle();

    // Marks the panel busy for as long as it exists, and on destruction wakes
    // anything waiting in `waitForPanelIdle`. `display_server` wraps each
    // panel operation in one of these.
    class PanelGuard {
        Display& display;

    public:
        explicit PanelGuard(Display& display);
        ~PanelGuard();
        PanelGuard(const PanelGuard&) = delete;
        PanelGuard& operator=(const PanelGuard&) = delete;
    };

    Display();

private:
    CustomMessage custom_message;
    unsigned custom_message_id;
    unsigned full_refresh_id;
    bool dirty;
    bool panel_busy;
};

// How hard each partial update touches up the black and white pixels. See
// `SSD1680::settle_frames`. Tunable because the right value is a judgement to
// be made by looking at the glass.
void set_partial_settle(std::uint8_t frames);
std::uint8_t partial_settle();

// How many partial updates before a full refresh clears up their ghosts.
void set_partials_per_full(int partials);
int partials_per_full();

picoro::Coroutine<void> display_server(
    async_context_t* ctx,
    picoline::Console& console,
    adafruit::ThinkInk_266_Grayscale4_MFGN& eink,
    Display& display);

