# AddFont.cmake -- add_font(): turn a TTF/OTF into a constexpr byte-array header
# and expose it as a linkable INTERFACE library.
#
#   add_font(<name>
#            OUTPUT  <include-path>   # e.g. fonts/foo.inc -- location under the
#                                     #   build dir AND the #include spelling
#            SOURCE  <font-file>      # e.g. /usr/share/fonts/foo.ttf
#            GLYPHS  <text>           # characters to keep in the subset
#            [WEIGHT <n>]             # wght axis to pin (default 400); variable
#                                     #   fonts only -- ignored for static fonts
#            [KERNING <file>]         # pairs for a font that defines no kerning;
#                                     #   see gpos2kern.py
#            [SYMBOL <identifier>])   # C++ array name in the header (default <name>)
#
# Creates an INTERFACE library target <name>. A consumer that links it --
#   target_link_libraries(<consumer> <name>)
# -- can then `#include <OUTPUT>` and use the `SYMBOL` array (length via
# `sizeof SYMBOL`); the header is (re)generated as part of building the consumer.
#
# The whole pipeline uses ONE tool suite: fonttools (Debian/Ubuntu:
# `sudo apt install fonttools`). `fonttools subset` is exactly pyftsubset, and
# `fonttools varLib.instancer` pins the axes -- both entry points of the same
# package. Serialization is done by CMake itself (bin2c.cmake), so no xxd/sed.

find_program(FONTTOOLS_EXE fonttools REQUIRED)

# gpos2kern.py imports fonttools, so it needs the Python that has it.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
execute_process(
        COMMAND "${Python3_EXECUTABLE}" -c "import fontTools"
        ERROR_QUIET RESULT_VARIABLE _rc)
if(NOT _rc EQUAL 0)
  message(FATAL_ERROR "add_font: ${Python3_EXECUTABLE} cannot import fontTools")
endif()

# Directory of this module, captured at include() time so the function can find
# bin2c.cmake regardless of which directory calls add_font().
set(_ADD_FONT_DIR "${CMAKE_CURRENT_LIST_DIR}")

function(add_font name)
  cmake_parse_arguments(PARSE_ARGV 1 FONT "" "OUTPUT;SOURCE;GLYPHS;WEIGHT;KERNING;SYMBOL" "")

  if(NOT FONT_OUTPUT)
    message(FATAL_ERROR "add_font(${name}): OUTPUT is required")
  endif()
  if(NOT FONT_SOURCE)
    message(FATAL_ERROR "add_font(${name}): SOURCE is required")
  endif()
  if(NOT FONT_GLYPHS)
    message(FATAL_ERROR "add_font(${name}): GLYPHS is required")
  endif()
  if(NOT FONT_WEIGHT)
    set(FONT_WEIGHT 400) # "regular" by convention
  endif()
  if(NOT FONT_SYMBOL)
    set(FONT_SYMBOL "${name}")
  endif()

  if(FONT_KERNING)
    get_filename_component(FONT_KERNING "${FONT_KERNING}" ABSOLUTE)
  endif()

  set(inc "${CMAKE_CURRENT_BINARY_DIR}/${FONT_OUTPUT}")
  set(ttf "${inc}.ttf") # intermediate: subsetted (+ instanced) static TTF
  get_filename_component(_dir "${inc}" DIRECTORY)
  file(MAKE_DIRECTORY "${_dir}") # OUTPUT may name a subdir (fonts/foo.inc)

  # Is SOURCE a variable font? Only those have an 'fvar' table and need the
  # instancer to pin them to a static master; running the instancer on an
  # already-static font (e.g. Comic Sans) crashes with KeyError: 'fvar'. Detect
  # at configure time by listing the font's tables (still just fonttools).
  execute_process(
          COMMAND "${FONTTOOLS_EXE}" ttx -l "${FONT_SOURCE}"
          OUTPUT_VARIABLE _tables ERROR_QUIET RESULT_VARIABLE _rc)
  if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "add_font(${name}): fonttools could not read SOURCE='${FONT_SOURCE}' (rc=${_rc})")
  endif()
  string(FIND "${_tables}" "fvar" _fvar_pos)

  # Stage 1: subset to the used glyphs (`fonttools subset` == pyftsubset). For a
  # VARIABLE font, also instance a fixed weight -- pinning every axis (wght+wdth)
  # drops the variation tables and yields a static font libschrift can read (it
  # has no variable-font support). Subset BEFORE instancing to shrink GPOS first
  # and dodge a fontTools OTLOffsetOverflow crash. Build via temp files, moving
  # into place only on success, so a crash never leaves a corrupt .ttf.
  #
  # In between, gpos2kern.py puts the kerning where libschrift looks for it.
  if(_fvar_pos GREATER_EQUAL 0)
    # NOTE: assumes the variable font's only axes are wght+wdth (true for
    # Ubuntu). A font with an extra unpinned axis would instance to a still-
    # variable font that libschrift renders as its default master; add that
    # axis to the instancer line if you hit that.
    add_custom_command(
            OUTPUT "${ttf}"
            COMMAND "${FONTTOOLS_EXE}" subset "${FONT_SOURCE}" "--text=${FONT_GLYPHS}"
                    "--output-file=${ttf}.var.tmp"
            COMMAND "${FONTTOOLS_EXE}" varLib.instancer "${ttf}.var.tmp"
                    "wght=${FONT_WEIGHT}" "wdth=100" -o "${ttf}.gpos.tmp"
            COMMAND "${Python3_EXECUTABLE}" "${_ADD_FONT_DIR}/gpos2kern.py"
                    "${ttf}.gpos.tmp" "${ttf}.tmp" ${FONT_KERNING}
            COMMAND "${CMAKE_COMMAND}" -E rename "${ttf}.tmp" "${ttf}"
            COMMAND "${CMAKE_COMMAND}" -E rm -f "${ttf}.var.tmp" "${ttf}.gpos.tmp"
            DEPENDS "${FONT_SOURCE}" "${_ADD_FONT_DIR}/AddFont.cmake"
                    "${_ADD_FONT_DIR}/gpos2kern.py" ${FONT_KERNING}
            COMMENT "Font ${name}: subset + instance (variable) -> ${FONT_OUTPUT}.ttf"
            VERBATIM)
  else()
    message(STATUS "add_font(${name}): SOURCE is static; WEIGHT=${FONT_WEIGHT} ignored "
            "(static fonts have no axes to pin).")
    add_custom_command(
            OUTPUT "${ttf}"
            COMMAND "${FONTTOOLS_EXE}" subset "${FONT_SOURCE}" "--text=${FONT_GLYPHS}"
                    "--output-file=${ttf}.gpos.tmp"
            COMMAND "${Python3_EXECUTABLE}" "${_ADD_FONT_DIR}/gpos2kern.py"
                    "${ttf}.gpos.tmp" "${ttf}.tmp" ${FONT_KERNING}
            COMMAND "${CMAKE_COMMAND}" -E rename "${ttf}.tmp" "${ttf}"
            COMMAND "${CMAKE_COMMAND}" -E rm -f "${ttf}.gpos.tmp"
            DEPENDS "${FONT_SOURCE}" "${_ADD_FONT_DIR}/AddFont.cmake"
                    "${_ADD_FONT_DIR}/gpos2kern.py" ${FONT_KERNING}
            COMMENT "Font ${name}: subset (static) -> ${FONT_OUTPUT}.ttf"
            VERBATIM)
  endif()

  # Stage 2: serialize the static TTF to a constexpr byte-array header.
  add_custom_command(
          OUTPUT "${inc}"
          COMMAND "${CMAKE_COMMAND}"
                  -DINPUT=${ttf} -DOUTPUT=${inc} -DNAME=${FONT_SYMBOL}
                  -P "${_ADD_FONT_DIR}/bin2c.cmake"
          DEPENDS "${ttf}" "${_ADD_FONT_DIR}/bin2c.cmake"
          COMMENT "Font ${name}: serialize -> ${FONT_OUTPUT}"
          VERBATIM)

  # Wrap the generated header in an INTERFACE library. Linking it gives a
  # consumer both the include dir (so `#include <OUTPUT>` resolves) and the
  # build-time dependency on generation (the header is a header-only source of
  # the consumer). This mirrors the old inline exe wiring, per font.
  set_source_files_properties("${inc}" PROPERTIES HEADER_FILE_ONLY TRUE GENERATED TRUE)
  add_library(${name} INTERFACE)
  target_sources(${name} INTERFACE "${inc}")
  target_include_directories(${name} INTERFACE "${CMAKE_CURRENT_BINARY_DIR}")
endfunction()
