# Only meaningful with the WebGL2 MRT deferred web backend compiled in (see
# the top-level CMakeLists.txt's GENIE_ENABLE_WEB_DEFERRED option): without
# it, neither web_gbuffer_protocol nor web_deferred_renderer are compiled.
if(GENIE_ENABLE_WEB_DEFERRED)
  genie_add_test(genie_web_gbuffer_protocol_tests test_web_gbuffer_protocol.cpp)
  genie_add_test(genie_web_deferred_renderer_tests test_web_deferred_renderer.cpp)
endif()

# Only meaningful with the desktop OpenGL deferred backend compiled in (see
# the top-level CMakeLists.txt's GENIE_ENABLE_SDL3_GL option) -- lifecycle-
# only smoke tests (see test_sdl3_gl_renderer.cpp's header comment for why
# this backend has no context-free unit-test tier the way
# web_deferred_renderer's tests do). Also carries that file's automation
# tests (query_tree/screenshot/input injection), gated internally on
# WISH_ENABLE_AUTOMATION via #ifdef WISH_AUTOMATION_ENABLED -- their
# nlohmann/json.hpp use needs its own include dir (PRIVATE on wish's own
# targets, so it doesn't propagate here transitively; mirrors wish's own
# src/automation/DESIGN.md-adjacent CMakeLists.txt handling for
# automation_query.cpp).
# gl_gbuffer_shaders.hpp is header-only and context-free, so its tests
# (the GLES 3.0 rewrite, spec/20_webassembly/DESIGN.md) build regardless of
# which backends are on.
genie_add_test(genie_gl_gbuffer_shaders_tests test_gl_gbuffer_shaders.cpp)

# Not under EMSCRIPTEN: the wasm tests run under Node, which has no canvas
# for a window; the browser smoke test (tests/wasm/smoke_test.cjs) covers
# this backend there instead.
if(GENIE_ENABLE_SDL3_GL AND NOT EMSCRIPTEN)
  genie_add_test(genie_sdl3_gl_renderer_tests test_sdl3_gl_renderer.cpp)
  target_include_directories(genie_sdl3_gl_renderer_tests PRIVATE
      ${CMAKE_SOURCE_DIR}/extern/wish/extern/bison/extern/json/single_include)
endif()

# Mirrors the GENIE_ENABLE_SDL3_GL block above for the SDL_GPU backend.
if(GENIE_ENABLE_SDL3_GPU)
  genie_add_test(genie_sdl3_gpu_renderer_tests test_sdl3_gpu_renderer.cpp)
  target_include_directories(genie_sdl3_gpu_renderer_tests PRIVATE
      ${CMAKE_SOURCE_DIR}/extern/wish/extern/bison/extern/json/single_include)
endif()
