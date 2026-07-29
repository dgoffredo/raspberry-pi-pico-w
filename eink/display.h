#pragma once

#include <fonts.h>

#include <picoro/broadcaster.h>

#include <cstdint>

class Display {
public:
    struct Time {
        std::uint8_t hour12;
        std::uint8_t minute;
        enum Meridiem : std::uint8_t { AM, PM } meridiem;
    } time;
    short co2_ppm;
    struct Temperature {
        std::uint8_t value;
        enum Unit : std::uint8_t { Celsius, Fahrenheit } unit;
    } temperature;
    std::uint8_t humidity_percent;
    const FontInfo* font_info;


    void notifyOfUpdate();
    auto waitForUpdateNotification();

    Display();
private:
    struct Void {};
    picoro::Broadcaster<Void> broadcaster;
};

inline
Display::Display() {
    time.hour12 = 12;
    time.minute = 45;
    time.meridiem = Time::PM;
    co2_ppm = 1200;
    temperature.value = 76;
    temperature.unit = Temperature::Fahrenheit;
    humidity_percent = 48;
    font_info = nullptr;
}

inline
void Display::notifyOfUpdate() {
    broadcaster.publish(Void{});
}

inline
auto Display::waitForUpdateNotification() {
    return broadcaster.next();
}
