# One executable for all render tests; backend-specific files are added below.
genie_add_test(genie_render_tests
  # gl_gbuffer_shaders.hpp is header-only and context-free, so its tests
  # (the GLES 3.0 rewrite, spec/20_webassembly/DESIGN.md) build regardless of
  # which backends are on.
  test_gl_gbuffer_shaders.cpp
  # Pure shadow geometry (spec/33_2d_shadows/DESIGN.md section 3.2).
  test_shadow_projection.cpp
  # Pure light-occlusion rows (spec/50_light_occlusion/DESIGN.md section 3.3).
  test_occlusion_map.cpp
  test_post_chain.cpp
  test_text_layout.cpp
  test_target_cache.cpp
  # frame_builder's batching rules (spec/28 section 3.1).
  test_geometry_batch.cpp
  # The same frame on both backends with 1 and 16 texture slots (spec/66 REN-2).
  test_batching_backends.cpp
  # The texture filters and mipmaps on both backends (spec/73_texture_filtering).
  test_texture_filtering.cpp
)
target_compile_definitions(genie_render_tests PRIVATE
  GENIE_TEST_FONT="${CMAKE_SOURCE_DIR}/extern/wish/extern/imgui/misc/fonts/Cousine-Regular.ttf"
  GENIE_TEST_FALLBACK_FONT="${CMAKE_SOURCE_DIR}/extern/wish/extern/imgui/misc/fonts/DroidSans.ttf")
# The renderer tests' nlohmann/json.hpp use.
target_include_directories(genie_render_tests PRIVATE
    ${CMAKE_SOURCE_DIR}/extern/wish/extern/bison/extern/json/single_include)

# The UI font is built with either SDL3 backend.
if(GENIE_ENABLE_SDL3_GL OR GENIE_ENABLE_SDL3_GPU)
  target_sources(genie_render_tests PRIVATE test_ui_font.cpp test_sdl3_cursor.cpp
    # Images decoded on the asset workers (spec/66 AST-1).
    test_texture_streamer.cpp)
endif()

# Only meaningful with the desktop OpenGL deferred backend compiled in (see
# the top-level CMakeLists.txt's GENIE_ENABLE_SDL3_GL option) -- lifecycle-
# only smoke tests (see test_sdl3_gl_renderer.cpp's header comment for why
# this backend has no context-free unit-test tier). Also carries that file's automation
# tests (query_tree/screenshot/input injection), gated internally on
# WISH_ENABLE_AUTOMATION via #ifdef WISH_AUTOMATION_ENABLED -- their
# nlohmann/json.hpp use needs its own include dir (PRIVATE on wish's own
# targets, so it doesn't propagate here transitively; mirrors wish's own
# src/automation/DESIGN.md-adjacent CMakeLists.txt handling for
# automation_query.cpp).
# Not under EMSCRIPTEN: the wasm tests run under Node, which has no canvas
# for a window; the browser smoke test (tests/wasm/smoke_test.cjs) covers
# this backend there instead.
if(GENIE_ENABLE_SDL3_GL AND NOT EMSCRIPTEN)
  target_sources(genie_render_tests PRIVATE test_sdl3_gl_renderer.cpp)
endif()

# Mirrors the GENIE_ENABLE_SDL3_GL block above for the SDL_GPU backend.
if(GENIE_ENABLE_SDL3_GPU)
  # Test-only SPIR-V for the post-processing primitive tests
  # (persistent_target_tests.hpp, spec/34_post_processing step 1).
  include(${CMAKE_SOURCE_DIR}/cmake/CompileShader.cmake)
  set(genie_render_test_shader_dir ${CMAKE_CURRENT_BINARY_DIR}/test_shaders)
  file(MAKE_DIRECTORY ${genie_render_test_shader_dir})
  genie_compile_shader_to_header(${CMAKE_CURRENT_SOURCE_DIR}/shaders/test_fill.vert.glsl vertex
      test_fill_vert_spv_bytes ${genie_render_test_shader_dir}/test_fill_vert_spv.h)
  genie_compile_shader_to_header(${CMAKE_CURRENT_SOURCE_DIR}/shaders/test_color.frag.glsl fragment
      test_color_frag_spv_bytes ${genie_render_test_shader_dir}/test_color_frag_spv.h)
  genie_compile_shader_to_header(${CMAKE_CURRENT_SOURCE_DIR}/shaders/test_sample.frag.glsl fragment
      test_sample_frag_spv_bytes ${genie_render_test_shader_dir}/test_sample_frag_spv.h)
  target_sources(genie_render_tests PRIVATE test_sdl3_gpu_renderer.cpp
      ${genie_render_test_shader_dir}/test_fill_vert_spv.h
      ${genie_render_test_shader_dir}/test_color_frag_spv.h
      ${genie_render_test_shader_dir}/test_sample_frag_spv.h)
  target_include_directories(genie_render_tests PRIVATE
      ${genie_render_test_shader_dir})
endif()
