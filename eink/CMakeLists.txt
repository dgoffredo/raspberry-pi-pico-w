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

# --- Font pipeline: TTF -> subset + fixed-weight static TTF -> constexpr header
# Mirrors the Adafruit-GFX-Library Makefile pipeline, but out-of-source and
# wired into the build so the header regenerates when the font/text/weight
# change. Tunable via these cache variables:
set(FONT_SRC "/usr/share/fonts/truetype/ubuntu/Ubuntu-B.ttf")
# set(FONT_SRC "/usr/share/fonts/truetype/msttcorefonts/Comic_Sans_MS_Bold.ttf")
# set(FONT_SRC "/usr/share/fonts/truetype/lato/Lato-Regular.ttf")
# set(FONT_SRC "/usr/share/fonts/truetype/lato/Lato-Light.ttf")
# Leading space is intentional: the space glyph must be in the subset or words
# lose their spacing (it has no outline but carries the advance width).
set(FONT_TEXT " 0123456789.%CO₂°:ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"
        CACHE STRING "Glyphs to keep in the subset (keep a space!)")
set(FONT_WEIGHT "700" CACHE STRING "wght axis value to pin (700 = bold)")

# The whole pipeline uses ONE tool suite: fonttools (Debian/Ubuntu:
# `sudo apt install fonttools`). `fonttools subset` is exactly pyftsubset, and
# `fonttools varLib.instancer` pins the axes -- both are entry points of the same
# package, so a new user needs a single install. Serialization is done by CMake
# itself (cmake/bin2c.cmake), so no xxd/sed either.
find_program(FONTTOOLS_EXE fonttools REQUIRED)

set(FONT_TTF "${CMAKE_CURRENT_BINARY_DIR}/font-subset.ttf")
set(FONT_INC "${CMAKE_CURRENT_BINARY_DIR}/font-subset.inc")

# Is FONT_SRC a variable font? Only those have an 'fvar' table and need the
# instancer to pin them to a static master; running the instancer on an already-
# static font (e.g. Comic Sans) crashes with KeyError: 'fvar'. Detect at
# configure time by listing the font's tables (still just the fonttools suite).
execute_process(
        COMMAND "${FONTTOOLS_EXE}" ttx -l "${FONT_SRC}"
        OUTPUT_VARIABLE _font_tables
        ERROR_QUIET
        RESULT_VARIABLE _ttx_rc)
if(NOT _ttx_rc EQUAL 0)
        message(FATAL_ERROR "fonttools could not read FONT_SRC='${FONT_SRC}' (rc=${_ttx_rc})")
endif()
string(FIND "${_font_tables}" "fvar" _fvar_pos)

# Stage 1: subset to the used glyphs (`fonttools subset` == pyftsubset). For a
# VARIABLE font, also instance a fixed weight -- pinning every axis (wght + wdth)
# drops the variation tables and yields a static font libschrift can read (it has
# no variable-font support). Subset BEFORE instancing to shrink GPOS first and
# dodge a fontTools OTLOffsetOverflow crash. Static fonts skip instancing.
# Build via temp files, moving into place only on success, so a crash mid-
# pipeline never leaves a corrupt font-subset.ttf.
if(_fvar_pos GREATER_EQUAL 0)
        # NOTE: assumes the variable font's only axes are wght+wdth (true for
        # Ubuntu). A font with an extra unpinned axis would instance to a still-
        # variable font that libschrift renders as its default master; add that
        # axis to the instancer line if you hit that.
        add_custom_command(
                OUTPUT "${FONT_TTF}"
                COMMAND "${FONTTOOLS_EXE}" subset "${FONT_SRC}" "--text=${FONT_TEXT}"
                        "--output-file=${FONT_TTF}.var.tmp"
                COMMAND "${FONTTOOLS_EXE}" varLib.instancer "${FONT_TTF}.var.tmp"
                        "wght=${FONT_WEIGHT}" "wdth=100" -o "${FONT_TTF}.tmp"
                COMMAND "${CMAKE_COMMAND}" -E rename "${FONT_TTF}.tmp" "${FONT_TTF}"
                COMMAND "${CMAKE_COMMAND}" -E rm -f "${FONT_TTF}.var.tmp"
                DEPENDS "${FONT_SRC}" "${CMAKE_CURRENT_LIST_FILE}"
                COMMENT "Font: subsetting + instancing (variable) -> font-subset.ttf"
                VERBATIM)
else()
        message(STATUS "FONT_SRC=${FONT_SRC} is a static font; skipping instancing "
                "(FONT_WEIGHT=${FONT_WEIGHT} ignored -- static fonts have no axes to pin).")
        add_custom_command(
                OUTPUT "${FONT_TTF}"
                COMMAND "${FONTTOOLS_EXE}" subset "${FONT_SRC}" "--text=${FONT_TEXT}"
                        "--output-file=${FONT_TTF}.tmp"
                COMMAND "${CMAKE_COMMAND}" -E rename "${FONT_TTF}.tmp" "${FONT_TTF}"
                DEPENDS "${FONT_SRC}" "${CMAKE_CURRENT_LIST_FILE}"
                COMMENT "Font: subsetting (static) -> font-subset.ttf"
                VERBATIM)
endif()

# Stage 2: serialize the static TTF to a constexpr byte-array header.
add_custom_command(
        OUTPUT "${FONT_INC}"
        COMMAND "${CMAKE_COMMAND}"
                -DINPUT=${FONT_TTF} -DOUTPUT=${FONT_INC} -DNAME=font_subset_ttf
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/bin2c.cmake"
        DEPENDS "${FONT_TTF}" "${CMAKE_CURRENT_SOURCE_DIR}/cmake/bin2c.cmake"
        COMMENT "Font: serializing -> font-subset.inc"
        VERBATIM)

add_executable(eink eink.cpp libschrift/schrift.c "${FONT_INC}")

# Resolve `#include <font-subset.inc>` to the generated header in the build dir,
# and mark it header-only so it establishes the dependency without being compiled.
target_include_directories(eink PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
set_source_files_properties("${FONT_INC}" PROPERTIES HEADER_FILE_ONLY TRUE)

# Enable stricter warnings for our C++ code only.
set_source_files_properties(eink.cpp
        PROPERTIES COMPILE_OPTIONS "-Werror")

add_subdirectory(adafruit)

target_link_libraries(eink
        adafruit

        pico_status_led
        pico_stdlib
        pico_time

        hardware_gpio
        )

# create map/bin/hex file etc.
pico_add_extra_outputs(eink)

# map stdio to the USB CDC, not to UART
pico_enable_stdio_usb(eink 1)
pico_enable_stdio_uart(eink 0)

