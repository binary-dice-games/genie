# Embeds a text file as a C++ raw string literal (spec/23_scripting: the
# `genie` script module, src/scripting/genie_module.py).
#   cmake -DIN=<file> -DOUT=<file.inc> -DNAME=<identifier> -P embed_text.cmake
file(READ "${IN}" content)
file(WRITE "${OUT}.tmp" "// Generated from ${IN} -- do not edit.\nconst char* const ${NAME} = R\"genie_embed(${content})genie_embed\";\n")
file(COPY_FILE "${OUT}.tmp" "${OUT}" ONLY_IF_DIFFERENT)
file(REMOVE "${OUT}.tmp")
