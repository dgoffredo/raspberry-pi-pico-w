#pragma once

#include <adafruit/GFX.h>
#include <adafruit/panels/ThinkInk_266_Grayscale4_MFGN.h>
#include <fonts.h>

#include <picoro/broadcaster.h>
#include <picoro/coroutine.h>

#include <libschrift/schrift.h>

#include <cstdint>
#include <functional>

/* Notes:

The display coroutine is responsible for updating the eink display. Its signature is

    picoro::Coroutine<void> display_server(
        async_context_t* ctx,
        adafruit::ThinkInk_266_Grayscale4_MFGN& eink,
        Display& display);

display_server keeps its own versions of the following state:

- Time
- co2_ppm
- Temperature
- humidity_percent
- FontInfo
- SFT_Font

display_server is an infinite loop. Each time around the loop, it does the following:

- Is display.font different from my version? If so, free my SFT_Font (if necessary) and load the
  SFT_Font corresponding to display.font, and update my FontInfo. If display.font is null, pick a
  default. The idea is that there is at most one SFT_Font loaded into memory at a time, and there is
  exactly one when it comes time to update the eink.
- Is display.custom_message not null? If so, then call the function with eink and the loaded font,
  and perform the resulting refresh operation. Skip the rest of the loop and wait for an update
  notification.
- If any of display's time, co2_ppm, temperature, humidity_percent, or font changed, then we're
  going to update the display. The question is whether to do a partial update or a full update.
    - If the font changed, or if we have performed N partial refreshes since the last full refresh,
      redraw the most recent data in display and do a full refresh.
    - Otherwise, redraw the most recent data in display and do a partial refresh.
- wait for an update notification

*/

class Display {
    struct Void {};
    picoro::Broadcaster<Void> broadcaster;

    class UpdateAwaitable {
        Display& display;
        picoro::NextAwaitable<Void> inner;

    public:
        explicit UpdateAwaitable(Display& display);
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
        std::uint8_t value;
        enum class Unit : std::uint8_t { Celsius, Fahrenheit } unit;
    } temperature;
    std::uint8_t humidity_percent;
    const FontInfo* font;
    enum class Refresh { partial, full };
    using CustomMessage = std::function<Refresh(adafruit::GFX& eink, SFT_Font* font)>;

    void setCustomMessage(CustomMessage message);
    void clearCustomMessage();
    const CustomMessage& customMessage() const;
    unsigned customMessageID() const;

    void requestFullRefresh();
    unsigned fullRefreshID() const;

    void notifyOfUpdate();
    UpdateAwaitable waitForUpdate();

    Display();

private:
    CustomMessage custom_message;
    unsigned custom_message_id;
    unsigned full_refresh_id;
    bool dirty;
};

picoro::Coroutine<void> display_server(
    adafruit::ThinkInk_266_Grayscale4_MFGN& eink,
    Display& display);

