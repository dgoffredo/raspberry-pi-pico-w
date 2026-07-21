#pragma once

#include <hardware/gpio.h>
#include <pico/time.h>

namespace adafruit {

inline
void delay(unsigned long milliseconds) {
    sleep_ms(milliseconds);
}

inline
void digitalWrite(unsigned pin, bool value) {
    gpio_put(pin, value);
}

inline
bool digitalRead(unsigned pin) {
    return gpio_get(pin);
}

} // namespace adafruit
