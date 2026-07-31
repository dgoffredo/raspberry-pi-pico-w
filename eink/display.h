#pragma once

#include <fonts.h>
#include <picoline.h>

#include <adafruit/GFX.h>
#include <adafruit/panels/ThinkInk_266_Grayscale4_MFGN.h>

#include <libschrift/schrift.h>

#include <picoro/broadcaster.h>
#include <picoro/coroutine.h>

#include <cstdint>
#include <functional>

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
        float celsius;
        enum class Unit : std::uint8_t { Celsius, Fahrenheit } unit;
        float value() const;
        std::uint8_t display() const;
    } temperature;
    std::uint8_t humidity_percent;
    const FontInfo* font;
    enum class Refresh { partial, full };
    using CustomMessage =
        std::function<Refresh(adafruit::GFX& eink, const FontInfo& font_info, SFT_Font* font)>;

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
    picoline::Console& console,
    adafruit::ThinkInk_266_Grayscale4_MFGN& eink,
    Display& display);

