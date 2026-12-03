# SPDX-License-Identifier: MIT
#
# Copyright (c) 2025-2026 OpenMV, LLC.
#
# Embeds a text file in the library as a byte array (no string-literal size limits, nothing to
# escape), normalizing line endings to LF so a CRLF checkout embeds the same bytes. Run at build
# time:
#
#   cmake -DINPUT=<file> -DOUTPUT=<file.cpp> -DSYMBOL=<name> -P EmbedText.cmake
#
# and declare the result as: extern const char <name>[]; extern const int <name>Size;

file(READ "${INPUT}" hex HEX)
string(REGEX REPLACE "(..)" "0x\\1," bytes "${hex}")
string(REPLACE "0x0d,0x0a," "0x0a," bytes "${bytes}")
string(REGEX REPLACE "((0x..,){16})" "\\1\n    " bytes "${bytes}")

file(WRITE "${OUTPUT}.tmp"
"// Generated from ${INPUT} by EmbedText.cmake. Do not edit.\n\n"
"extern const char ${SYMBOL}[];\n"
"extern const int ${SYMBOL}Size;\n\n"
"const char ${SYMBOL}[] = {\n    ${bytes}\n};\n"
"const int ${SYMBOL}Size = int(sizeof(${SYMBOL}));\n")
file(COPY_FILE "${OUTPUT}.tmp" "${OUTPUT}" ONLY_IF_DIFFERENT)
file(REMOVE "${OUTPUT}.tmp")
