cmake_minimum_required(VERSION 3.12)

set(PICO_BOARD "adafruit_feather_rp2040" CACHE STRING "The particular rp2040/rp2350 compatible board")
# set(PICO_BOARD "pico2_w" CACHE STRING "The particular Raspberry Pi Pico board")
# set(PICO_PLATFORM "rp2350-riscv" CACHE STRING "The target platform on the Pico board")
set(PICO_SDK_PATH "${CMAKE_CURRENT_LIST_DIR}/pico-sdk" CACHE PATH "Path to the Raspberry Pi Pico SDK")

include(${PICO_SDK_PATH}/pico_sdk_init.cmake)

project(eink CXX C ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 23)

# MPU-protect the far end of the stack. Set before pico_sdk_init(), because the
# SDK's own sources are what read it.
add_compile_definitions(PICO_USE_STACK_GUARDS=1)

pico_sdk_init()

if(TARGET tinyusb_common_base)
        set_target_properties(tinyusb_common_base PROPERTIES SYSTEM ON)
endif()

# The stack is 4 KB, so any single frame over 1 KB is worth a second look.
add_compile_options(-Wall -Werror -Wno-psabi -Wframe-larger-than=1024)

include(cmake/AddFont.cmake)
include(cmake/AddImage.cmake)

# The comma is for the clock header's date, "SATURDAY, AUG 22".
set(FONT_TEXT " !,0123456789.-%CO₂°:ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz")

add_font(font_comic_sans_bold
        OUTPUT fonts/comic-sans-bold.inc
        SOURCE "/usr/share/fonts/truetype/msttcorefonts/Comic_Sans_MS_Bold.ttf"
        GLYPHS "${FONT_TEXT}")

add_font(font_ubuntu_bold
        OUTPUT fonts/ubuntu-bold.inc
        SOURCE "/usr/share/fonts/truetype/ubuntu/Ubuntu-B.ttf"
        GLYPHS "${FONT_TEXT}"
        WEIGHT 700)

add_font(font_lato_regular
        OUTPUT fonts/lato-regular.inc
        SOURCE "/usr/share/fonts/truetype/lato/Lato-Regular.ttf"
        GLYPHS "${FONT_TEXT}")

add_font(font_lato_light
        OUTPUT fonts/lato-light.inc
        SOURCE "/usr/share/fonts/truetype/lato/Lato-Light.ttf"
        GLYPHS "${FONT_TEXT}")

add_font(font_purisa
        OUTPUT fonts/purisa.inc
        SOURCE "/usr/share/fonts/truetype/tlwg/Purisa.ttf"
        GLYPHS "${FONT_TEXT}")

add_font(font_noto_serif_regular
        OUTPUT fonts/noto-serif-regular.inc
        SOURCE "/usr/share/fonts/truetype/noto/NotoSerif-Regular.ttf"
        GLYPHS "${FONT_TEXT}")

# The label faces. A theme pairs one of these with its numerals when the
# primary face cannot carry a header at label size -- Lato Light loses the
# crossbars of its T's, Noto Serif loses its hairlines, Arial Black closes its
# counters. See theme.cpp.
add_font(font_noto_serif_bold
        OUTPUT fonts/noto-serif-bold.inc
        SOURCE "/usr/share/fonts/truetype/noto/NotoSerif-Bold.ttf"
        GLYPHS "${FONT_TEXT}")

add_font(font_liberation_sans_bold
        OUTPUT fonts/liberation-sans-bold.inc
        SOURCE "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf"
        GLYPHS "${FONT_TEXT}")

add_font(font_ibm_plex_sans
        OUTPUT fonts/ibm-plex-sans.inc
        SOURCE "/usr/share/fonts/truetype/ibm-plex/IBMPlexSans-Regular.ttf"
        GLYPHS "${FONT_TEXT}")

# Numerals for the two themes the firmware did not have.
add_font(font_ibm_plex_cond_bold
        OUTPUT fonts/ibm-plex-cond-bold.inc
        SOURCE "/usr/share/fonts/truetype/ibm-plex/IBMPlexSansCondensed-Bold.ttf"
        GLYPHS "${FONT_TEXT}")

add_font(font_arial_black
        OUTPUT fonts/arial-black.inc
        SOURCE "/usr/share/fonts/truetype/msttcorefonts/Arial_Black.ttf"
        GLYPHS "${FONT_TEXT}")

# The readout's mode indicators, drawn in four-level grayscale as chrome.
# Sixty pixels is a floor, not a preference: at 48 the molecule loses its bonds
# and its hollow centre and reads as two dots.
add_image(image_icon_co2
        OUTPUT images/icon-co2.inc
        SOURCE "${CMAKE_CURRENT_LIST_DIR}/images/icon-co2.png"
        SYMBOL icon_co2
        DITHER none) # line art, already four levels

add_image(image_icon_temperature
        OUTPUT images/icon-temperature.inc
        SOURCE "${CMAKE_CURRENT_LIST_DIR}/images/icon-temperature.png"
        SYMBOL icon_temperature
        DITHER none)

add_image(image_icon_humidity
        OUTPUT images/icon-humidity.inc
        SOURCE "${CMAKE_CURRENT_LIST_DIR}/images/icon-humidity.png"
        SYMBOL icon_humidity
        DITHER none)

add_image(image_kermit
        OUTPUT images/kermit.inc
        SOURCE "${CMAKE_CURRENT_LIST_DIR}/images/kermit-gray4-floyd-steinberg.png"
        SYMBOL kermit
        DITHER none) # already four levels; see images/README

add_image(image_calibration
        OUTPUT images/calibration.inc
        SOURCE "${CMAKE_CURRENT_LIST_DIR}/images/calibration.png"
        SYMBOL calibration
        DITHER none) # already four levels, and must stay exact

add_image(image_awesome
        OUTPUT images/awesome.inc
        SOURCE "${CMAKE_CURRENT_LIST_DIR}/images/awesome-gray4-floyd-steinberg.png"
        SYMBOL awesome
        DITHER none) # already four levels; its transparency flattens to paper

add_image(image_derposaurus
        OUTPUT images/derposaurus.inc
        SOURCE "${CMAKE_CURRENT_LIST_DIR}/images/derposaurus.png"
        SYMBOL derposaurus
        DITHER none) # already four levels; its transparency flattens to paper

add_image(image_ceiling_cat
        OUTPUT images/ceiling-cat.inc
        SOURCE "${CMAKE_CURRENT_LIST_DIR}/images/ceiling-cat.png"
        SYMBOL ceiling_cat
        DITHER blue-noise) # continuous tone; the build dithers it

file(GLOB ACETIMEC_SOURCES CONFIGURE_DEPENDS
        ${CMAKE_CURRENT_LIST_DIR}/acetimec/src/acetimec/*.c
        ${CMAKE_CURRENT_LIST_DIR}/acetimec/src/zonedb2025/*.c)

add_library(acetimec STATIC
        ${ACETIMEC_SOURCES}
        ${CMAKE_CURRENT_LIST_DIR}/acetimec/src/zoneinfo/zone_info_utils.c)

target_include_directories(acetimec SYSTEM PUBLIC
        ${CMAKE_CURRENT_LIST_DIR}/acetimec/src)

# acetimec's atc_processor_create_abbreviation calls strncpy with the size of
# the destination and then terminates the string by hand on the very next line.
# That is correct, but -O3 inlines the caller, the bound becomes a constant, and
# -Wstringop-truncation fires on the strncpy without crediting the line after
# it. Hence release-only, and hence not our bug to fix.
target_compile_options(acetimec PRIVATE -Wno-stringop-truncation)

add_executable(eink eink.cpp banner.cpp battery.cpp button.cpp display.cpp ds3231.cpp font_select.cpp image.cpp photo_clock.cpp picoline.cpp readout.cpp settings.cpp theme.cpp timezone.cpp vbat.cpp libschrift/schrift.c)

# Enable stricter warnings for our C++ code only.
#
# picoro/src/dormant.cpp is deliberately not in this list: it leans on SDK
# macros (fixed_bitset_init and friends) that are GCC statement expressions,
# which -pedantic rejects.
set_source_files_properties(eink.cpp banner.cpp battery.cpp button.cpp display.cpp ds3231.cpp font_select.cpp image.cpp photo_clock.cpp picoline.cpp readout.cpp settings.cpp theme.cpp timezone.cpp vbat.cpp
        PROPERTIES COMPILE_OPTIONS "-Wextra;-pedantic")

# Two frames are over the 1 KB line already and known to be fine: `main`, which
# holds Timezone and friends for the life of the program, and libschrift's
# rasterizer. Raised, not waived -- 2 KB still catches anything alarming.
# APPEND, so this doesn't clobber the COMPILE_OPTIONS set just above.
set_property(SOURCE eink.cpp libschrift/schrift.c
        APPEND PROPERTY COMPILE_OPTIONS "-Wframe-larger-than=2048")

# add_executable(eink troubleshoot.cpp)

set_source_files_properties(troubleshoot.cpp
        PROPERTIES COMPILE_OPTIONS "-Wextra;-pedantic")

# Make our lwipopts.h visible to lwIP, which includes it.
target_include_directories(eink PRIVATE
        ${CMAKE_CURRENT_LIST_DIR}/lwipopts
        )

# The SDK default is 0x800, which is not enough once `main` holds objects like
# `Timezone`. 0x1000 fills SCRATCH_Y exactly.
target_compile_definitions(eink PRIVATE
        PICO_STACK_SIZE=0x1000

        # The Adafruit Feather RP2040 ThinkInk has a fancy color LED, and a
        # slightly different internal pin layout than the original Adafruit
        # Feather RP2040 whose board header we use: its NeoPixel is on GPIO21
        # (not GPIO16, which here is EPD_BUSY), behind a power gate on GPIO20
        # that `pico_status_led` raises in `status_led_init`. The board header
        # guards both with #ifndef, so these win.
        PICO_DEFAULT_WS2812_PIN=21
        PICO_DEFAULT_WS2812_POWER_PIN=20

        # We use the CYW43 only for the on-board LED, so the driver does not
        # need lwIP. Undefined, this defaults to 1 and pulls in the TCP/IP
        # stack along with its timers.
        CYW43_LWIP=0

        # SDK 2.3.0 added a workaround (on by default for RP2350, which uses
        # software spin locks due to errata E2) that inserts an extra `__wfe()`
        # into the blocking sync waits, to swallow the spurious event that
        # `spin_unlock` emits. It appears to lose real wakeups: the poll
        # context oversleeps, so console output stalls until an unrelated
        # interrupt happens to wake the core. 0 restores the 2.2.0 behavior,
        # where those waits spin instead of sleeping -- costs idle power, not
        # correctness.
        PICO_SYNC_RP2350_SPIN_LOCK_WORKAROUND=0
        )

add_subdirectory(adafruit)
add_subdirectory(picoro)

target_link_libraries(eink
        acetimec
        adafruit
        font_arial_black
        font_comic_sans_bold
        font_ibm_plex_cond_bold
        font_ibm_plex_sans
        font_lato_light
        font_lato_regular
        font_liberation_sans_bold
        font_noto_serif_bold
        font_noto_serif_regular
        font_purisa
        font_ubuntu_bold

        image_icon_co2
        image_icon_humidity
        image_icon_temperature

        image_awesome
        image_calibration
        image_ceiling_cat
        image_derposaurus
        image_kermit

        picoro_broadcaster
        picoro_coroutine
        picoro_dormant
        picoro_drivers_sensirion_scd4x
        picoro_drivers_sensirion_sht3x
        picoro_event_loop
        picoro_gpio
        picoro_sleep

        pico_low_power
        pico_status_led
        # pico_cyw43_arch_poll
        pico_stdlib
        pico_time

        hardware_adc
        hardware_flash
        hardware_gpio
        hardware_i2c
        hardware_pll
        hardware_spi
        pico_flash
        )

# create map/bin/hex file etc.
pico_add_extra_outputs(eink)

# map stdio to the USB CDC, not to UART
pico_enable_stdio_usb(eink 1)
pico_enable_stdio_uart(eink 0)

