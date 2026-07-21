cmake_minimum_required(VERSION 3.12)

set(PICO_BOARD "pico2_w" CACHE STRING "The particular Raspberry Pi Pico board")
set(PICO_SDK_PATH "./pico-sdk" CACHE PATH "Path to the Raspberry Pi Pico SDK")

include(${PICO_SDK_PATH}/pico_sdk_init.cmake)

project(eink CXX C ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)

pico_sdk_init()

# Require -Wall cleanliness for all code, including SDK headers.
add_compile_options(-Wall -Werror)

add_executable(eink eink.cpp libschrift/schrift.c)

# Enable stricter warnings for our C++ code only.
set_source_files_properties(eink.cpp
        PROPERTIES COMPILE_OPTIONS "-Werror")

add_subdirectory(adafruit)

target_link_libraries(eink
        adafruit

        pico_stdlib
        pico_time

        hardware_gpio
        )

# create map/bin/hex file etc.
pico_add_extra_outputs(eink)

# map stdio to the USB CDC, not to UART
pico_enable_stdio_usb(eink 1)
pico_enable_stdio_uart(eink 0)

