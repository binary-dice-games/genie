# MIT License © 2026 Binary Dice Games
#
# genie_compile_shader_to_header(GLSL_SOURCE STAGE VAR_NAME OUT_HEADER)
#
# Compiles GLSL_SOURCE (a .glsl file) to SPIR-V via glslc, then embeds the
# result as a C++ byte-array header at OUT_HEADER (see bin2header.cmake),
# defining `<VAR_NAME>`/`<VAR_NAME>_size`. STAGE is glslc's -fshader-stage
# value ("vertex" or "fragment").
#
# Only called when GENIE_ENABLE_SDL3_GPU is ON (src/imgui/shaders/CMakeLists.txt)
# -- requires `glslc` (Ubuntu/Debian: `apt-get install glslc`, part of the
# shaderc package) on PATH.

find_program(GENIE_GLSLC glslc)
if(NOT GENIE_GLSLC)
  message(FATAL_ERROR
    "glslc not found -- required to build genie's deferred-rendering shaders "
    "(GENIE_ENABLE_SDL3_GPU=ON). Install it (Ubuntu/Debian: "
    "`apt-get install glslc`, part of the shaderc package) or set "
    "GENIE_ENABLE_SDL3_GPU=OFF.")
endif()

function(genie_compile_shader_to_header GLSL_SOURCE STAGE VAR_NAME OUT_HEADER)
  # NAME_WE strips the *longest* extension, so "geometry.vert.glsl" and
  # "geometry.frag.glsl" (a vertex/fragment pair sharing one base name) both
  # collapse to "geometry" -- appending STAGE (already distinct per call)
  # keeps the two intermediate .spv paths from colliding.
  get_filename_component(shader_name "${GLSL_SOURCE}" NAME_WE)
  set(spv_file "${CMAKE_CURRENT_BINARY_DIR}/${shader_name}_${STAGE}.spv")

  add_custom_command(
    OUTPUT "${spv_file}"
    COMMAND "${GENIE_GLSLC}" -fshader-stage=${STAGE} "${GLSL_SOURCE}" -o "${spv_file}"
    DEPENDS "${GLSL_SOURCE}"
    COMMENT "Compiling shader ${GLSL_SOURCE} -> ${spv_file}"
    VERBATIM)

  add_custom_command(
    OUTPUT "${OUT_HEADER}"
    COMMAND "${CMAKE_COMMAND}" -DIN_FILE=${spv_file} -DOUT_FILE=${OUT_HEADER} -DVAR_NAME=${VAR_NAME}
            -P "${CMAKE_SOURCE_DIR}/cmake/bin2header.cmake"
    DEPENDS "${spv_file}" "${CMAKE_SOURCE_DIR}/cmake/bin2header.cmake"
    COMMENT "Embedding ${spv_file} as ${OUT_HEADER}"
    VERBATIM)
endfunction()
