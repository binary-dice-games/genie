# https://cliutils.gitlab.io/modern-cmake/

cmake_minimum_required(VERSION 3.10...3.27)

project(
  Genie
  VERSION 0.1
  LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED True)

option(GENIE_BUILD_TESTS "Build the genie tests" ON)

# The deferred-rendering SDL_GPU backend (DESIGN.md §12): off by default
# while stabilizing -- it needs a shader compiler (glslc, from the
# shaderc/glslc apt package) and SDL3's newer GPU API, neither of which
# every build environment has yet. The data-model additions (light_component,
# material depth/normal textures, pose depth) and the render_mode dispatch
# split build and test unconditionally; only sdl3_gpu_renderer and its
# shaders are gated behind this option.
option(GENIE_ENABLE_SDL3_GPU "Build the SDL_GPU deferred rendering backend" OFF)

# The deferred-rendering web backend (DESIGN.md §12.10): off by default like
# GENIE_ENABLE_SDL3_GPU above, while stabilizing. Needs WISH_ENABLE_WEB=ON
# (wish's own web renderer plumbing -- civetweb_server, draw_protocol -- this
# backend reuses directly); WISH_ENABLE_AUTOMATION=ON additionally enables
# this backend's automation (get_tree/screenshot) support, mirroring
# wish::web_renderer's own automation gating.
option(GENIE_ENABLE_WEB_DEFERRED "Build the WebGL2 MRT deferred rendering web backend" OFF)

# genie only needs wish's SDL3-backed standalone mode for now (no transport,
# no web renderer, no bundled desktop apps/modules) -- keep wish's own test
# suite out of genie's default build.
set(WISH_BUILD_TESTS OFF CACHE BOOL "Build the wish tests" FORCE)

add_subdirectory(extern/wish)

# WISH_ENABLE_WEB is wish's own option (extern/wish/CMakeLists.txt), only
# defined once add_subdirectory(extern/wish) above has run -- this check
# must come after that call, unlike GENIE_ENABLE_SDL3_GPU (which has no such
# cross-project dependency).
if(GENIE_ENABLE_WEB_DEFERRED AND NOT WISH_ENABLE_WEB)
  message(FATAL_ERROR "GENIE_ENABLE_WEB_DEFERRED requires WISH_ENABLE_WEB=ON")
endif()

# miniaudio (DESIGN.md §13): genie's own submodule -- wish has no use for it,
# so it is vendored directly here rather than through extern/wish, unlike
# stb_image (reused from wish's own target). Unlike stb, miniaudio ships a
# real upstream CMakeLists.txt (same integration shape as sdl3/civetweb in
# extern/wish/CMakeLists.txt), so it's added via add_subdirectory() rather
# than a hand-rolled INTERFACE target -- this also picks up the upstream
# build's own Linux pthread/m/dl linking for the `miniaudio` target for free.
set(MINIAUDIO_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(MINIAUDIO_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(MINIAUDIO_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(MINIAUDIO_INSTALL OFF CACHE BOOL "" FORCE)
add_subdirectory(extern/miniaudio)
set_target_properties(miniaudio PROPERTIES FOLDER extern)

# box2d (DESIGN.md §14): genie's own submodule, like miniaudio -- wish has
# no use for it either. Box2D ships a real upstream CMakeLists.txt (same
# integration shape as miniaudio/sdl3/civetweb), so it's added via
# add_subdirectory() rather than a hand-rolled INTERFACE target. Unlike
# miniaudio, its own CMakeLists.txt already guards BOX2D_SAMPLES/
# BOX2D_UNIT_TESTS/BOX2D_BENCHMARKS/BOX2D_DOCS (and the subdirectories they
# gate) behind `if(PROJECT_IS_TOP_LEVEL)` -- false here, since genie pulls it
# in via add_subdirectory() -- so no CACHE FORCE overrides are needed to keep
# those out of genie's build.
add_subdirectory(extern/box2d)
set_target_properties(box2d PROPERTIES FOLDER extern)

# genie registers no out-of-tree wish modules of its own yet, but wish
# requires every add_subdirectory(wish) consumer to finalize app module
# registration itself (see wish/CMakeLists.txt's wish_finalize_app_modules()
# comment) -- wish-cli/wish-client/wish-standalone/wish_client_dll only
# exist once add_subdirectory(extern/wish) has run.
wish_finalize_app_modules()

add_subdirectory(src)
add_subdirectory(app)

if(GENIE_BUILD_TESTS)
  enable_testing()
  include(GoogleTest)
  add_subdirectory(tests)
endif()
