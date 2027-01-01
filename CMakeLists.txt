# https://cliutils.gitlab.io/modern-cmake/

cmake_minimum_required(VERSION 3.10...3.27)

project(
  Genie
  VERSION 0.1.0
  LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED True)

option(GENIE_BUILD_TESTS "Build the genie tests" ON)
option(GENIE_BUILD_BENCHMARKS "Build the standalone benchmarks (tests/bench, not run by ctest)" OFF)

# ── Player-only build (spec/20_webassembly/DESIGN.md "Player-only build") ──────────────────────
# Game mode only: no editor, player overlay, MCP server or asset tools. The
# browser and Android builds default to it.
if(EMSCRIPTEN OR ANDROID)
  set(genie_player_default ON)
else()
  set(genie_player_default OFF)
endif()
option(GENIE_PLAYER_ONLY "Build genie as a game player only" ${genie_player_default})

# ── Release build (docs/releases.md) ────────────────────────────────────────
# Compiles in no build-tree path (demo project, asset baker, sketch
# resources, glslc): the app finds them beside its executable, as laid out
# by `cmake --install` and the CPack archive (cmake/Release.cmake).
option(GENIE_RELOCATABLE "Build a relocatable release: files are found beside the executable" OFF)

# ── Script debugger (spec/58_script_debugger/DESIGN.md section 7) ───────────
# The DAP server VS Code attaches to. Compiled out of release player builds
# (a shipped game carries no code-execution socket); enable it by hand to
# debug one. The browser build cannot pause its main thread, so never there.
string(TOUPPER "${CMAKE_BUILD_TYPE}" genie_build_type_upper)
if(GENIE_PLAYER_ONLY AND (GENIE_RELOCATABLE OR genie_build_type_upper STREQUAL "RELEASE"
                          OR genie_build_type_upper STREQUAL "MINSIZEREL"))
  set(genie_script_debugger_default OFF)
else()
  set(genie_script_debugger_default ON)
endif()
option(GENIE_ENABLE_SCRIPT_DEBUGGER "Build the script debugger (DAP server for VS Code)"
       ${genie_script_debugger_default})
if(EMSCRIPTEN AND GENIE_ENABLE_SCRIPT_DEBUGGER)
  message(STATUS "GENIE_ENABLE_SCRIPT_DEBUGGER is not supported in the browser build: turned off")
  set(GENIE_ENABLE_SCRIPT_DEBUGGER OFF CACHE BOOL "Build the script debugger (DAP server for VS Code)" FORCE)
endif()
if(GENIE_ENABLE_SCRIPT_DEBUGGER)
  add_compile_definitions(GENIE_ENABLE_SCRIPT_DEBUGGER=1)
endif()

# ── Build speed (docs/building.md "Build speed") ────────────────────────────
# All of this must precede every add_subdirectory() so it applies to targets
# created below, vendored ones included.
option(GENIE_ENABLE_PCH "Precompile the common headers" ON)
if(MSVC)
  # One compiler process per 3 GB of RAM, at most one per core: more than
  # that can exhaust memory and freeze the machine.
  cmake_host_system_information(RESULT genie_cores QUERY NUMBER_OF_LOGICAL_CORES)
  cmake_host_system_information(RESULT genie_ram_mb QUERY TOTAL_PHYSICAL_MEMORY)
  math(EXPR genie_default_jobs "${genie_ram_mb} / 3072")
  if(genie_default_jobs GREATER genie_cores)
    set(genie_default_jobs ${genie_cores})
  elseif(genie_default_jobs LESS 1)
    set(genie_default_jobs 1)
  endif()
  set(GENIE_COMPILE_JOBS ${genie_default_jobs} CACHE STRING
      "Maximum concurrent MSVC compiler processes")
  # MSBuild otherwise compiles the files of one project one at a time.
  add_compile_options(/MP${GENIE_COMPILE_JOBS})
  # Visual Studio generators: apply that limit across all projects together.
  # Links are not covered: they are bounded by `cmake --build --parallel`.
  set(CMAKE_VS_GLOBALS "UseMultiToolTask=true"
      "EnforceProcessCountAcrossBuilds=true" "CL_MPCount=${GENIE_COMPILE_JOBS}")
endif()
# Debug links of the engine are large: don't run one per core (Ninja only).
if(CMAKE_GENERATOR MATCHES "Ninja")
  set_property(GLOBAL PROPERTY JOB_POOLS genie_link=3)
  set(CMAKE_JOB_POOL_LINK genie_link)
endif()

# sdl3_gpu_renderer (spec/07_rendering/DESIGN.md's "`sdl3_gpu_renderer`"
# section) is genie's own SDL3 backend and, per
# spec/01_core_architecture/DESIGN.md's "Render-mode parity policy" section, one
# of genie's three deferred-rendering-capable renderers -- ON by default. It
# needs a shader compiler (glslc, from the shaderc/glslc apt package) and SDL3's
# newer GPU API (Vulkan-backed on Linux -- see GENIE_ENABLE_SDL3_GL below for
# environments without a working Vulkan driver); see docs/building.md if either
# is missing. The data-model additions (light_component, atlas normal
# pages, pose depth) and the render_mode dispatch build and test
# unconditionally regardless of this option; only sdl3_gpu_renderer itself and
# its shaders are gated behind it.
option(GENIE_ENABLE_SDL3_GPU "Build the SDL_GPU deferred rendering backend" ON)

# sdl3_gl_renderer (spec/07_rendering/DESIGN.md's "`sdl3_gl_renderer`" section)
# is a desktop-OpenGL 3.3 core sibling to sdl3_gpu_renderer, for environments
# with a working OpenGL stack but no Vulkan ICD (e.g. WSL without a passthrough
# driver) -- ON by default like the other two backends. No wish-side dependency,
# like GENIE_ENABLE_SDL3_GPU above; needs only OpenGL dev headers/libs
# (find_package(OpenGL), near-universally available) -- no shader compiler
# required, its GLSL is hand-authored text compiled at runtime
# (src/render/gl_gbuffer_shaders.hpp).
option(GENIE_ENABLE_SDL3_GL "Build the desktop OpenGL deferred rendering backend" ON)
# Native opt-in to sdl3_gl_renderer's GLES 3.0 profile -- the profile the
# browser build always uses (spec/20_webassembly/DESIGN.md section 3).
option(GENIE_SDL3_GL_ES "Run sdl3_gl_renderer on an OpenGL ES 3.0 context instead of GL 3.3 core" OFF)

# Browser build only (spec/20_webassembly/DESIGN.md): link the genie app
# with LTO and Closure (the `wasm-release` preset turns it on).
# Networking (spec/39_networking/DESIGN.md section 5): the UDP (ENet) driver.
# Replication and the in-process loopback driver always build; browsers
# cannot open UDP sockets, so the option defaults OFF for the wasm build.
if(EMSCRIPTEN)
  option(GENIE_ENABLE_NET "Build the UDP (ENet) network driver" OFF)
else()
  option(GENIE_ENABLE_NET "Build the UDP (ENet) network driver" ON)
endif()

option(GENIE_WASM_RELEASE "Optimize the WebAssembly genie app for size/speed (LTO, Closure)" OFF)

# genie's own sdl3_gpu_renderer/sdl3_gl_renderer (below) don't use
# wish::sdl3_renderer itself (see spec/18_architecture_migration/PLAN.md
# step 2: wish's forward-only sdl3/web renderers are no longer offered by
# the genie app),
# but they DO build directly against extern/wish's vendored SDL3 target
# (SDL3::SDL3, e.g. src/input/input_manager.cpp's `#include <SDL3/SDL.h>`),
# which wish's own CMakeLists.txt only add_subdirectory()s when
# WISH_ENABLE_SDL3 is on -- so this stays at wish's own ON default rather
# than being turned off here.

# genie builds on wish's server/client libraries but not on wish's own
# bundled desktop apps/modules -- keep wish's own test suite out of genie's
# default build.
set(WISH_BUILD_TESTS OFF CACHE BOOL "Build the wish tests" FORCE)

# genie is a standalone application, not a library (spec/01_core_architecture/
# DESIGN.md's "Architectural decisions"): it exposes no C ABI of its own and
# has no use for wish's embeddable client DLL either.
set(WISH_BUILD_SHARED OFF CACHE BOOL "Build wish_client shared library with C ABI" FORCE)

# wish's own server-side media playback (WISH_ENABLE_MEDIA) compiles its own
# miniaudio implementation into wish_server with MA_NO_ENGINE/
# MA_NO_RESOURCE_MANAGER, and defines an INTERFACE target named `miniaudio`.
# genie's audio subsystem (src/audio/) needs miniaudio's ma_engine API and
# links the full upstream build from extern/miniaudio below -- the two
# implementations would collide (duplicate target name, duplicate symbols),
# and genie has its own audio playback anyway, so wish's is turned off.
set(WISH_ENABLE_MEDIA OFF CACHE BOOL "Server-side audio playback (miniaudio)" FORCE)

# The MCP server runs its tools on civetweb's worker threads, and they bake
# assets and compile scripts: civetweb's 100 KB stacks overflow.
set(CIVETWEB_THREAD_STACK_SIZE 4194304 CACHE STRING "civetweb thread stack size in bytes" FORCE)

# EXCLUDE_FROM_ALL: build only what genie links against, not wish's apps,
# examples and bindings.
add_subdirectory(extern/wish EXCLUDE_FROM_ALL)

# Ogg/Vorbis/Theora (spec/16_video/DESIGN.md): the video decoders and the Ogg
# Vorbis sound decoder, built on every platform including the browser. Before
# miniaudio, which builds its miniaudio_libvorbis target on the `vorbisfile`
# target when there is one (and looks for a system copy otherwise).
include(cmake/XiphVideo.cmake)

# miniaudio (spec/10_audio/DESIGN.md): genie's own submodule -- wish has no use
# for it, so it is vendored directly here rather than through extern/wish,
# unlike stb_image (reused from wish's own target). Unlike stb, miniaudio ships
# a real upstream CMakeLists.txt (same integration shape as sdl3/civetweb in
# extern/wish/CMakeLists.txt), so it's added via add_subdirectory() rather than
# a hand-rolled INTERFACE target -- this also picks up the upstream build's own
# Linux pthread/m/dl linking for the `miniaudio` target for free.
set(MINIAUDIO_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(MINIAUDIO_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(MINIAUDIO_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(MINIAUDIO_INSTALL OFF CACHE BOOL "" FORCE)
set(MINIAUDIO_NO_LIBVORBIS OFF CACHE BOOL "" FORCE)
add_subdirectory(extern/miniaudio EXCLUDE_FROM_ALL)
set_target_properties(miniaudio miniaudio_libvorbis PROPERTIES FOLDER extern)

# box2d (spec/11_physics/DESIGN.md): genie's own submodule, like miniaudio --
# wish has no use for it either. Box2D ships a real upstream CMakeLists.txt
# (same integration shape as miniaudio/sdl3/civetweb), so it's added via
# add_subdirectory() rather than a hand-rolled INTERFACE target. Unlike
# miniaudio, its own CMakeLists.txt already guards BOX2D_SAMPLES/
# BOX2D_UNIT_TESTS/BOX2D_BENCHMARKS/BOX2D_DOCS (and the subdirectories they
# gate) behind `if(PROJECT_IS_TOP_LEVEL)` -- false here, since genie pulls it in
# via add_subdirectory() -- so no CACHE FORCE overrides are needed to keep those
# out of genie's build.
add_subdirectory(extern/box2d EXCLUDE_FROM_ALL)
set_target_properties(box2d PROPERTIES FOLDER extern)

# ENet (spec/39_networking/DESIGN.md section 5): the UDP network driver's
# transport, MIT, pinned to a release. Its own CMakeLists only sets
# directory include paths, so consumers get the header path here.
if(GENIE_ENABLE_NET)
  add_subdirectory(extern/enet EXCLUDE_FROM_ALL)
  set_target_properties(enet PROPERTIES FOLDER extern POSITION_INDEPENDENT_CODE ON)
  target_include_directories(enet SYSTEM INTERFACE ${CMAKE_SOURCE_DIR}/extern/enet/include)
endif()

# PocketPy (spec/23_scripting/DESIGN.md): the sandboxed Python interpreter
# behind genie's script assets. Built as genie's own small static target
# rather than through extern/pocketpy's CMakeLists.txt, which sets
# directory-wide add_definitions()/CMAKE_C_FLAGS and defaults OS/DLL/thread
# support ON. The sandbox build flags (DESIGN section 5.1) are fixed here, and
# PK_MALLOC/PK_REALLOC/PK_FREE route through genie's per-VM heap accounting
# (src/scripting/pocketpy_hooks.h, force-included into every PocketPy source).
enable_language(C)
if(TRUE)
  file(GLOB_RECURSE genie_pocketpy_sources CONFIGURE_DEPENDS
      ${CMAKE_SOURCE_DIR}/extern/pocketpy/src/*.c)
  # Replaced by pocketpy_heap.c and pocketpy_exception.c, which include them.
  list(FILTER genie_pocketpy_sources
      EXCLUDE REGEX "(interpreter/(heap|objectpool)|public/PyException)\\.c$")
  set(genie_pocketpy_genie_sources
      ${CMAKE_SOURCE_DIR}/src/scripting/pocketpy_exception.c
      ${CMAKE_SOURCE_DIR}/src/scripting/pocketpy_heap.c
      ${CMAKE_SOURCE_DIR}/src/scripting/pocketpy_sandbox.c
      ${CMAKE_SOURCE_DIR}/src/scripting/pocketpy_alloc.cpp)
  if(GENIE_ENABLE_SCRIPT_DEBUGGER)
    # spec/58_script_debugger: frame and exception internals for the debugger.
    list(APPEND genie_pocketpy_genie_sources
        ${CMAKE_SOURCE_DIR}/src/scripting/pocketpy_debug.c)
  endif()
  add_library(genie_pocketpy STATIC
      ${genie_pocketpy_sources}
      ${genie_pocketpy_genie_sources})
  set_target_properties(genie_pocketpy PROPERTIES
      FOLDER extern C_STANDARD 11 C_STANDARD_REQUIRED ON)
  target_include_directories(genie_pocketpy PUBLIC
      ${CMAKE_SOURCE_DIR}/extern/pocketpy/include)
  target_include_directories(genie_pocketpy PRIVATE ${CMAKE_SOURCE_DIR})
  target_compile_definitions(genie_pocketpy PUBLIC
      PK_ENABLE_OS=0 PK_ENABLE_THREADS=0 PK_ENABLE_DLL=0
      PK_ENABLE_WATCHDOG=1 PK_ENABLE_DETERMINISM=1 PK_ENABLE_MIMALLOC=0
      PK_ENABLE_CUSTOM_SNAME=0)
  # NDEBUG turns PK_INLINE into __forceinline, which on MSVC emits no external
  # definition. These files define PK_INLINE functions that other files call
  # (PyObject__{userdata,dict,slots}, pk_typeinfo, c11__bit_length), so they
  # must be built without NDEBUG. Release configs add -DNDEBUG to every file,
  # so it has to be undefined explicitly.
  set(genie_pocketpy_extern_inline_regex
      "(objects/object|interpreter/typeinfo|common/chunkedvector)\\.c$")
  set(genie_pocketpy_extern_inline_sources ${genie_pocketpy_sources})
  list(FILTER genie_pocketpy_extern_inline_sources
      INCLUDE REGEX "${genie_pocketpy_extern_inline_regex}")
  set_source_files_properties(${genie_pocketpy_extern_inline_sources}
      PROPERTIES COMPILE_OPTIONS "$<IF:$<BOOL:${MSVC}>,/UNDEBUG,-UNDEBUG>")
  set(genie_pocketpy_ndebug_sources ${genie_pocketpy_sources})
  list(FILTER genie_pocketpy_ndebug_sources
      EXCLUDE REGEX "${genie_pocketpy_extern_inline_regex}")
  list(APPEND genie_pocketpy_ndebug_sources ${genie_pocketpy_genie_sources})
  set_source_files_properties(${genie_pocketpy_ndebug_sources}
      PROPERTIES COMPILE_DEFINITIONS NDEBUG)
  if(MSVC)
    target_compile_options(genie_pocketpy PRIVATE
        $<$<COMPILE_LANGUAGE:C>:/utf-8 /experimental:c11atomics /wd4267 /wd4244 /wd4146 /wd4819
        /FI${CMAKE_SOURCE_DIR}/src/scripting/pocketpy_hooks.h>)
  else()
    target_compile_options(genie_pocketpy PRIVATE
        $<$<COMPILE_LANGUAGE:C>:-w -ffp-contract=off -include ${CMAKE_SOURCE_DIR}/src/scripting/pocketpy_hooks.h>)
  endif()
endif()

# genie registers no out-of-tree wish modules of its own yet, but wish
# requires every add_subdirectory(wish) consumer to finalize app module
# registration itself (see wish/CMakeLists.txt's wish_finalize_app_modules()
# comment) -- wish-cli/wish-client/wish-standalone only
# exist once add_subdirectory(extern/wish) has run.
wish_finalize_app_modules()

add_subdirectory(src)
# The browser build (EMSCRIPTEN, spec/20_webassembly/DESIGN.md) is a cross
# build: a wasm genie_asset_processor couldn't run during the build, so the
# tool isn't built there and genie_demo_assets below runs a native one instead.
if(NOT EMSCRIPTEN AND NOT GENIE_PLAYER_ONLY)
  add_subdirectory(tools)
endif()

# A player runs content already baked or packaged, so it has no baker.
if(NOT GENIE_PLAYER_ONLY)
# Bakes the demo project's source assets (spec/13_asset_toolchains/DESIGN.md)
# on every default build. Cheap on a clean rebuild: genie_asset_processor
# skips anything whose .meta/source timestamps haven't changed since its last
# run (persisted cache under resources/.genie_asset_cache.json).
if(EMSCRIPTEN)
  # A native build's baker (spec/20_webassembly/DESIGN.md section 5): set
  # GENIE_HOST_ASSET_PROCESSOR, or have it on PATH / in ./build.
  find_program(GENIE_HOST_ASSET_PROCESSOR genie_asset_processor
      HINTS ${CMAKE_SOURCE_DIR}/build/tools/asset_processor
      NO_CMAKE_FIND_ROOT_PATH)
  if(NOT GENIE_HOST_ASSET_PROCESSOR)
    message(FATAL_ERROR
        "The WebAssembly build needs a native genie_asset_processor to bake "
        "projects/demo/assets. Build the native tree first "
        "(cmake -S . -B build && cmake --build build --target genie_asset_processor) "
        "or pass -DGENIE_HOST_ASSET_PROCESSOR=<path>.")
  endif()
  set(genie_asset_processor_cmd ${GENIE_HOST_ASSET_PROCESSOR})
  set(genie_asset_processor_dep)
else()
  set(genie_asset_processor_cmd $<TARGET_FILE:genie_asset_processor>)
  set(genie_asset_processor_dep genie_asset_processor)
endif()
# Bakes the demo project (projects/demo/assets -> projects/demo/resources,
# spec/26_genie_app_and_demos) so `genie` opens it right after a build; the
# app also rebakes a project itself in editor mode (--rebake).
add_custom_target(genie_demo_assets ALL
  COMMAND ${genie_asset_processor_cmd}
          --assets_dir=${CMAKE_SOURCE_DIR}/projects/demo/assets
          --output_dir=${CMAKE_SOURCE_DIR}/projects/demo/resources
  DEPENDS ${genie_asset_processor_dep}
  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
  COMMENT "Baking the demo project (projects/demo/assets) into projects/demo/resources"
  VERBATIM)
endif()

add_subdirectory(app)

# Install rules and the release archive (`cpack`): docs/releases.md.
if(NOT EMSCRIPTEN AND TARGET genie)
  include(cmake/Release.cmake)
endif()

if(GENIE_BUILD_TESTS)
  enable_testing()
  include(GoogleTest)
  add_subdirectory(tests)
endif()

if(GENIE_BUILD_BENCHMARKS)
  add_subdirectory(tests/bench)
endif()

