cmake_minimum_required(VERSION 3.12)

set(PICO_BOARD "pico2_w" CACHE STRING "The particular Raspberry Pi Pico board" FORCE)
set(PICO_SDK_PATH "${CMAKE_CURRENT_LIST_DIR}/pico-sdk" CACHE PATH "Path to the Raspberry Pi Pico SDK" FORCE)

include(${PICO_SDK_PATH}/pico_sdk_init.cmake)

project(coroutines CXX C ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)

pico_sdk_init()

# TinyUSB's headers use flexible array members and anonymous structs, which
# -pedantic rejects. Treating them as system headers silences the diagnostics
# without weakening the warnings for our own code.
if(TARGET tinyusb_common_base)
        set_target_properties(tinyusb_common_base PROPERTIES SYSTEM ON)
endif()

# Require -Wall cleanliness for all code, including SDK headers.
add_compile_options(-Wall -Werror)

add_executable(coroutines
        coroutines.cpp
        button.cpp
        )

# Stricter warnings for our C++ code only. The options have to be one
# semicolon-separated value: CMake reads everything after PROPERTIES as
# name/value pairs, so bare `-Wextra -pedantic` would be taken as a property
# named "-Wextra" with value "-pedantic", and silently ignored.
set_source_files_properties(coroutines.cpp button.cpp button.h secrets.h lwipopts/lwipopts.h
        PROPERTIES COMPILE_OPTIONS "-Wextra;-pedantic")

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
