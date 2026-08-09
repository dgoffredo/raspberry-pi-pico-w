add_library(adafruit STATIC
        EPD.cpp
        GFX.cpp
        drivers/SSD1680.cpp
        drivers/SSD1683.cpp)

# Headers are included with angle brackets relative to the project root, e.g.
# <adafruit/EPD.h>, <adafruit/HAL.h>, <adafruit/drivers/SSD1680.h>. That root
# is the parent of this directory. PUBLIC so that consumers (eink.cpp) and this
# library's own sources resolve the includes exactly the same way.
target_include_directories(adafruit PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/..)

target_link_libraries(adafruit PUBLIC
        picoro_coroutine
        picoro_gpio
        picoro_sleep

        pico_stdlib
        pico_time
        hardware_gpio
        hardware_spi
        hardware_sync
        )
