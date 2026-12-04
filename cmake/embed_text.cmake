# Embeds a text file as a NUL-terminated C++ string (spec/23_scripting: the
# `genie` script module, src/scripting/genie_module.py).
#   cmake -DIN=<file> -DOUT=<file.inc> -DNAME=<identifier> -P embed_text.cmake
# Emitted as a byte array, not a string literal: MSVC rejects long literals
# (C2026).
file(READ "${IN}" content HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," content "${content}")
string(REPLACE "0x0d," "" content "${content}") # CRLF checkouts -> LF
# 16 bytes per line (each is 5 characters; CMake regexes have no {n}).
string(REPEAT "0x[0-9a-f][0-9a-f]," 16 row)
string(REGEX REPLACE "(${row})" "\\1\n" content "${content}")
file(WRITE "${OUT}.tmp" "// Generated from ${IN} -- do not edit.\nconst unsigned char ${NAME}Bytes[] = {\n${content}0x00};\nconst char* const ${NAME} = reinterpret_cast<const char*>(${NAME}Bytes);\n")
file(COPY_FILE "${OUT}.tmp" "${OUT}" ONLY_IF_DIFFERENT)
file(REMOVE "${OUT}.tmp")
