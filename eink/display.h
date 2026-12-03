#pragma once

#include <fonts.h>
#include <picoline.h>
#include <theme.h>

#include <adafruit/EPD.h>
#include <adafruit/panels/ThinkInk_420_Grayscale4_MFGN.h>

#include <libschrift/schrift.h>

#include <picoro/broadcaster.h>
#include <picoro/coroutine.h>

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
        std::uint8_t hour12;
        std::uint8_t minute;
        enum class Meridiem : std::uint8_t { AM, PM } meridiem;
    } time;
    short co2_ppm;
    struct Temperature {
        float celsius;
        enum class Unit : std::uint8_t { Celsius, Fahrenheit } unit;
        float value() const;
        std::uint8_t display() const;
    } temperature;
    std::uint8_t humidity_percent;

    // Local calendar date, for the clock's header. `day_of_week` is
    // Sunday-based and 1-origin, as `Timezone::localize` produces it; zero
    // means the clock has not been read yet, and the header falls back to
    // saying TIME.
    struct Date {
        std::uint8_t month;
        std::uint8_t day;
        std::uint8_t day_of_week;
    } date;

    // What the readout looks like, and which measurement it is about. Null
    // theme means the first one.
    const Theme* theme;
    Emphasis emphasis;
    // Turn the picture 180 degrees, for reading the box upside down. The panel
    // has no orientation of its own; this is half a turn on top of whatever
    // rotation puts it the right way up (see `kUprightRotation`), applied in
    // `EPD::drawPixel` as it maps a pixel into the frame buffer.
    bool upside_down;
    // Whether the readout says that the battery is low. Chrome, so a change
    // costs a full refresh. Custom messages don't show it.
    bool low_battery;
    // A rectangle in panel coordinates.
    struct Rect {
        int x, y, width, height;
    };

    // How a custom message wants what it just drew put onto the glass: a
    // differential update of only the pixels that changed (no flash, but it
    // ghosts over whatever was there before), or a flushing full refresh.
    enum class Refresh { partial, full };

    // Draws the screen and says how to refresh it.
    //
    // A message may call `eink.setInkMode` first, to draw in something other
    // than mono -- `banner_message` draws in four-level grayscale. Only mono
    // has a differential update, so a message that does this must ask for a
    // full refresh; `display_server` puts the panel back into mono afterwards.
    using CustomMessage =
        std::function<Refresh(adafruit::EPD& eink, const FontInfo& font_info, SFT_Font* font)>;

    // A one-shot redraw of part of the screen, committed with a windowed
    // differential update rather than a full refresh. The function redraws
    // whatever it owns in the frame buffer and returns the rectangle it
    // touched; everything outside that rectangle is never addressed, so it
    // keeps what it was already showing -- including grayscale that a
    // differential waveform could never have produced.
    //
    // Two things the caller owes it. The panel is put into its mono ink mode
    // first, so every pixel redrawn has to be black or white. And the baseline
    // has to describe the rectangle: it does if the last full refresh drew
    // that area in black and white, which is why `Rect` tends to come from the
    // same place that drew it.
    using PartialUpdate =
        std::function<Rect(adafruit::EPD& eink, const FontInfo& font_info, SFT_Font* font)>;

    void requestPartialUpdate(PartialUpdate update);

    // Hand the pending update, if any, to the display server, clearing it.
    PartialUpdate takePartialUpdate();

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
    PartialUpdate partial_update;
    unsigned custom_message_id;
    unsigned full_refresh_id;
    bool dirty;
    bool panel_busy;
};

// Whether the readout's chrome is drawn in four-level grayscale. Grayscale is
// what rescues the icon's thin line art; mono draws the same layout in black
// and white. The grayscale layer is the one part of this design that cannot be
// verified by reading code, so it is switchable from the console rather than
// only at compile time.
void set_chrome_grayscale(bool grayscale);
bool chrome_grayscale();

// How many differential updates before a flushing full refresh. Every partial
// leaves residue and it accumulates, so this trades ghosting against flashing
// -- a judgement that belongs on the glass, not in a constant.
void set_partials_per_full(int partials);
int partials_per_full_setting();

picoro::Coroutine<void> display_server(
    picoline::Console& console,
    adafruit::ThinkInk_420_Grayscale4_MFGN& eink,
    Display& display);

