# MIT License © 2026 Binary Dice Games
#
# Composes one built-in shader from its dialect line, the dialect prelude and
# its body (spec/66 CLN-6), as a .glsl file for glslc or as a C++ header
# holding the text for sdl3_gl.
#
#   cmake -DPRELUDE=<dialect.glsl> -DBODY=<name.glsl> -DOUT=<file>
#         -DVERSION=<450 | "330 core"> [-DDEFINE=<"NAME VALUE">]
#         [-DNAMESPACE=<ns> -DNAME=<identifier>]
#         -P compose_shader.cmake
#
# DEFINE makes a compile-time variant of the body. With NAME the output is a header defining
# `inline constexpr std::string_view NAME` in NAMESPACE.
file(READ "${PRELUDE}" prelude)
file(READ "${BODY}" body)
# The only file a body includes; glslc and the drivers see one text.
if(body MATCHES "#include \"texture_slots.glsl\"")
  get_filename_component(body_dir "${BODY}" DIRECTORY)
  file(READ "${body_dir}/texture_slots.glsl" table)
  string(REPLACE "#include \"texture_slots.glsl\"\n" "${table}" body "${body}")
endif()
set(define "")
if(DEFINE)
  set(define "#define ${DEFINE}\n")
endif()
set(source "#version ${VERSION}\n${define}${prelude}#line 1\n${body}")
string(REPLACE "\r\n" "\n" source "${source}")

if(NOT DEFINED NAME)
  file(WRITE "${OUT}.tmp" "${source}")
else()
  # Comments are of no use in the shipped text, and drivers need not accept
  # the non-ASCII ones. GLSL has no string literals a "//" could hide in.
  string(REGEX REPLACE "\n//[^\n]*" "\n" source "${source}")
  string(REGEX REPLACE " +//[^\n]*" "" source "${source}")
  string(REGEX REPLACE "\n\n+" "\n" source "${source}")
  # MSVC caps one literal at 16380 characters; adjacent literals join.
  set(literal "")
  string(LENGTH "${source}" length)
  set(at 0)
  while(at LESS length)
    string(SUBSTRING "${source}" ${at} 8000 chunk)
    string(APPEND literal "\nR\"GLSL(${chunk})GLSL\"")
    math(EXPR at "${at} + 8000")
  endwhile()
  file(WRITE "${OUT}.tmp"
    "// Generated from ${BODY} -- do not edit.\n#pragma once\n\n#include <string_view>\n\nnamespace ${NAMESPACE} {\n\ninline constexpr std::string_view ${NAME} =${literal};\n\n} // namespace ${NAMESPACE}\n")
endif()
file(COPY_FILE "${OUT}.tmp" "${OUT}" ONLY_IF_DIFFERENT)
file(REMOVE "${OUT}.tmp")
