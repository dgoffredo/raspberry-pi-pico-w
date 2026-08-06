cmake_minimum_required(VERSION 3.12)

set(PICO_BOARD "pico_w" CACHE STRING "The particular Raspberry Pi Pico board")
set(PICO_SDK_PATH "${CMAKE_CURRENT_LIST_DIR}/pico-sdk" CACHE PATH "Path to the Raspberry Pi Pico SDK")

include(${PICO_SDK_PATH}/pico_sdk_init.cmake)

project(rtc CXX C ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)

pico_sdk_init()

# Exempt some tinyusb code from compiler warnings.
if(TARGET tinyusb_common_base)
        set_target_properties(tinyusb_common_base PROPERTIES SYSTEM ON)
endif()

add_compile_options(-Wall -Werror -Wno-psabi)

# add_executable(rtc rtc.cpp ds3231_pico/ds3231/ds3231.cpp)
add_executable(rtc timer.cpp picoline.cpp)

# Enable stricter warnings for our C++ code only.
set_source_files_properties(timer.cpp picoline.cpp
        PROPERTIES COMPILE_OPTIONS "-Wextra;-pedantic")


target_link_libraries(rtc
        pico_stdlib
        pico_time
        pico_async_context_poll

        hardware_i2c
        )

# create map/bin/hex file etc.
pico_add_extra_outputs(rtc)

# map stdio to the USB CDC, not to UART
pico_enable_stdio_usb(rtc 1)
pico_enable_stdio_uart(rtc 0)

