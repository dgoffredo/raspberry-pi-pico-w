# AddImage.cmake -- add_image(): turn a picture into a two-bits-per-pixel
# constexpr array header and expose it as a linkable INTERFACE library.
#
#   add_image(<name>
#             OUTPUT  <include-path>   # e.g. images/kermit.inc -- location under
#                                      #   the build dir AND the #include spelling
#             SOURCE  <image-file>     # anything Pillow can open
#             [WIDTH  <px>]            # resize before quantizing (see below)
#             [HEIGHT <px>]
#             [DITHER blue-noise|floyd-steinberg|none]  # default blue-noise
#             [SYMBOL <identifier>])   # C++ name prefix (default <name>)
#
# Creates an INTERFACE library target <name>. A consumer that links it --
#   target_link_libraries(<consumer> <name>)
# -- can then `#include <OUTPUT>` and use `<SYMBOL>_pixels`, `<SYMBOL>_width`
# and `<SYMBOL>_height`; the header is (re)generated as part of building the
# consumer. Wrap those into an `Image2Bit` in images.h, the way fonts.h wraps
# the generated font blobs.
#
# WIDTH/HEIGHT resize BEFORE quantizing, which is the only order that works:
# scaling a quantized picture resamples its four levels back into tones the
# panel cannot show. An image that is already four evenly spaced grays comes
# through untouched whatever DITHER says, since there is no error to diffuse.
#
# Prefer an ordered dither (blue-noise, the default) over error diffusion for
# anything that will be edited: error diffusion couples the whole picture, so
# changing one region reshuffles the dither everywhere downstream of it, while
# an ordered mask depends only on position.
#
# The tool is tools/image2bit.py, which needs Pillow and numpy (Debian/Ubuntu:
# `sudo apt install python3-pil python3-numpy`).

find_package(Python3 COMPONENTS Interpreter REQUIRED)

execute_process(
        COMMAND "${Python3_EXECUTABLE}" -c "import PIL, numpy"
        RESULT_VARIABLE _pillow_rc ERROR_QUIET)
if(NOT _pillow_rc EQUAL 0)
  message(FATAL_ERROR "AddImage.cmake: ${Python3_EXECUTABLE} cannot import PIL and numpy; "
          "install them (apt install python3-pil python3-numpy)")
endif()

# Directory of this module, captured at include() time so the function can find
# the tool regardless of which directory calls add_image().
set(_ADD_IMAGE_DIR "${CMAKE_CURRENT_LIST_DIR}")

function(add_image name)
  cmake_parse_arguments(PARSE_ARGV 1 IMAGE "" "OUTPUT;SOURCE;WIDTH;HEIGHT;DITHER;SYMBOL" "")

  if(NOT IMAGE_OUTPUT)
    message(FATAL_ERROR "add_image(${name}): OUTPUT is required")
  endif()
  if(NOT IMAGE_SOURCE)
    message(FATAL_ERROR "add_image(${name}): SOURCE is required")
  endif()
  if(NOT IMAGE_DITHER)
    set(IMAGE_DITHER "blue-noise")
  endif()
  if(NOT IMAGE_SYMBOL)
    set(IMAGE_SYMBOL "${name}")
  endif()

  set(inc "${CMAKE_CURRENT_BINARY_DIR}/${IMAGE_OUTPUT}")
  get_filename_component(_dir "${inc}" DIRECTORY)
  file(MAKE_DIRECTORY "${_dir}") # OUTPUT may name a subdir (images/foo.inc)

  set(_size "")
  if(IMAGE_WIDTH)
    list(APPEND _size --width "${IMAGE_WIDTH}")
  endif()
  if(IMAGE_HEIGHT)
    list(APPEND _size --height "${IMAGE_HEIGHT}")
  endif()

  set(_tool "${_ADD_IMAGE_DIR}/../tools/image2bit.py")
  add_custom_command(
          OUTPUT "${inc}"
          COMMAND "${Python3_EXECUTABLE}" "${_tool}"
                  --input "${IMAGE_SOURCE}" --output "${inc}"
                  --name "${IMAGE_SYMBOL}" --dither "${IMAGE_DITHER}" ${_size}
          DEPENDS "${IMAGE_SOURCE}" "${_tool}" "${_ADD_IMAGE_DIR}/AddImage.cmake"
          COMMENT "Image ${name}: quantize to 2 bpp -> ${IMAGE_OUTPUT}"
          VERBATIM)

  set_source_files_properties("${inc}" PROPERTIES HEADER_FILE_ONLY TRUE GENERATED TRUE)
  add_library(${name} INTERFACE)
  target_sources(${name} INTERFACE "${inc}")
  target_include_directories(${name} INTERFACE "${CMAKE_CURRENT_BINARY_DIR}")
endfunction()
