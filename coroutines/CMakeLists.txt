cmake_minimum_required(VERSION 3.12)

set(PICO_BOARD "pico2_w" CACHE STRING "The particular Raspberry Pi Pico board" FORCE)
set(PICO_SDK_PATH "./pico-sdk" CACHE PATH "Path to the Raspberry Pi Pico SDK" FORCE)

include(${PICO_SDK_PATH}/pico_sdk_init.cmake)

project(coroutines CXX C ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)

pico_sdk_init()

# Require -Wall cleanliness for all code, including SDK headers.
add_compile_options(-Wall -Werror)

add_executable(coroutines
        coroutines.cpp
        button.cpp
        )

# Enable coroutines (GCC 10 requires a flag) and stricter warnings for our C++ code only.
set_source_files_properties(coroutines.cpp button.cpp button.h secrets.h lwipopts/lwipopts.h
        PROPERTIES COMPILE_OPTIONS -fcoroutines -Wextra -pedantic)

# Make our lwipopts.h visible to lwIP, which includes it.
target_include_directories(coroutines PRIVATE
        ${CMAKE_CURRENT_LIST_DIR}/lwipopts
        )

add_subdirectory(picoro)

target_link_libraries(coroutines
        picoro_broadcaster
        picoro_coroutine
        picoro_debug
        picoro_drivers_sensirion_scd4x
        picoro_drivers_sensirion_sht3x
        picoro_event_loop
        picoro_sleep
        picoro_tcp

        hardware_watchdog
        pico_async_context_poll
        pico_cyw43_arch_lwip_poll
        pico_stdlib
        )

# create map/bin/hex file etc.
pico_add_extra_outputs(coroutines)

# map stdio to the USB CDC, not to UART
pico_enable_stdio_usb(coroutines 1)
pico_enable_stdio_uart(coroutines 0)
