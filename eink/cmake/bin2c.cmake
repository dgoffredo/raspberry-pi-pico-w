# bin2c.cmake -- serialize a binary file into a constexpr C++ byte array header.
#
# Run as a script:
#   cmake -DINPUT=<file> -DOUTPUT=<file.inc> -DNAME=<identifier> -P bin2c.cmake
#
# Emits:  constexpr unsigned char <NAME>[] = { 0x.., 0x.., ... };
# The consumer uses `sizeof <NAME>` for the length (no separate _len needed).

if(NOT DEFINED INPUT OR NOT DEFINED OUTPUT OR NOT DEFINED NAME)
  message(FATAL_ERROR "bin2c.cmake requires -DINPUT, -DOUTPUT and -DNAME")
endif()

# Read the file as a flat lowercase hex string, split into byte pairs, and
# join as "0xNN, 0xNN, ...". All C++-level string ops -- no per-byte loop.
file(READ "${INPUT}" hex HEX)
string(REGEX MATCHALL ".." bytes "${hex}")
list(TRANSFORM bytes PREPEND "0x")
list(JOIN bytes ", " body)

file(WRITE "${OUTPUT}" "constexpr unsigned char ${NAME}[] = {\n${body}\n};\n")
