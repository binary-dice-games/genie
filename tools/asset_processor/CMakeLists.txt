# genie_asset_processor -- CLI entry point for genie's build-time asset
# baking pipeline (spec/13_asset_toolchains/DESIGN.md, src/toolchains/). Built
# and run automatically as part of a normal `cmake --build` (see the top-level
# CMakeLists.txt's genie_demo_assets target) and runnable by hand for iterating on
# asset content without a full engine rebuild.
add_executable(genie_asset_processor main.cpp)
target_include_directories(genie_asset_processor PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(genie_asset_processor PRIVATE genie_toolchains gflags)
set_target_properties(genie_asset_processor PROPERTIES FOLDER tools)

# Bakes glslc's resolved absolute path in as --glslc's default (mirroring
# cmake/CompileShader.cmake's identical find_program() call), so the tool
# works out of the box in the same environments GENIE_ENABLE_SDL3_GPU
# already requires glslc for, without depending on PATH being set the same
# way at run time as it was at build time. Soft/optional here (unlike
# CompileShader.cmake's FATAL_ERROR): this tool must still build even on a
# machine with no shader assets and no glslc -- it only fails at *run* time,
# and only if a .meta file actually asks for the shader toolchain.
# A relocatable release (GENIE_RELOCATABLE) runs glslc from PATH instead:
# the build machine's path means nothing where the release is unpacked.
find_program(GENIE_ASSET_PROCESSOR_GLSLC glslc)
if(GENIE_ASSET_PROCESSOR_GLSLC AND NOT GENIE_RELOCATABLE)
  target_compile_definitions(genie_asset_processor PRIVATE
      GENIE_GLSLC_PATH="${GENIE_ASSET_PROCESSOR_GLSLC}")
endif()
