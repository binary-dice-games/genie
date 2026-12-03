genie_add_test(genie_curve_editor_tests test_curve_editor_render.cpp)
genie_add_test(genie_image_pivot_sync_tests test_image_pivot_sync.cpp)

# Every Viewport renders through the deferred pipeline
# (spec/28_unified_deferred_rendering/DESIGN.md), which only exists with a
# GPU backend compiled in: without one, render_viewport() is a reserve-space
# no-op with nothing to assert.
if(GENIE_ENABLE_SDL3_GPU OR GENIE_ENABLE_SDL3_GL)
  genie_add_test(genie_ui_renderer_tests test_genie_ui_renderer.cpp)
  # A real TTF for text tests (genie's glyph atlas rasterizes it).
  target_compile_definitions(genie_ui_renderer_tests PRIVATE
    GENIE_TEST_FONT="${CMAKE_SOURCE_DIR}/extern/wish/extern/imgui/misc/fonts/Cousine-Regular.ttf")
  genie_add_test(genie_timeline_renderer_tests test_timeline_renderer.cpp)
  genie_add_test(genie_transform_gizmo_tests test_transform_gizmo.cpp)
  genie_add_test(genie_ui_renderer_deferred_tests test_genie_ui_renderer_deferred.cpp)
  target_compile_definitions(genie_ui_renderer_deferred_tests PRIVATE
    GENIE_TEST_FONT="${CMAKE_SOURCE_DIR}/extern/wish/extern/imgui/misc/fonts/Cousine-Regular.ttf")
  # Real-backend post-processing renders (spec/34_post_processing step 5);
  # one window at a time, like the demo screenshot tests.
  if(NOT EMSCRIPTEN)
    genie_add_test(genie_post_processing_render_tests test_post_processing_render.cpp)
    target_link_libraries(genie_post_processing_render_tests PRIVATE genie_toolchains)
    add_dependencies(genie_post_processing_render_tests genie_demo_assets)
    target_include_directories(genie_post_processing_render_tests PRIVATE ${CMAKE_SOURCE_DIR}/extern/wish/extern/stb)
    target_compile_definitions(genie_post_processing_render_tests PRIVATE
      GENIE_TEST_FONT="${CMAKE_SOURCE_DIR}/extern/wish/extern/imgui/misc/fonts/Cousine-Regular.ttf"
      GENIE_DEMO_RESOURCES="${CMAKE_SOURCE_DIR}/projects/demo/resources")
  endif()
  genie_add_test(genie_tilemap_render_tests test_tilemap_render.cpp)
  genie_add_test(genie_tile_tool_tests test_tile_tool.cpp)
  genie_add_test(genie_perf_render_tests test_perf_render.cpp)
endif()

# The shadow pass rendered on a real OpenGL context (skips when none exists).
if(GENIE_ENABLE_SDL3_GL AND NOT EMSCRIPTEN)
  genie_add_test(genie_shadow_pass_gl_tests test_shadow_pass_gl.cpp)
endif()
