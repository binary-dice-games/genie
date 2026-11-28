genie_add_test(genie_ui_renderer_tests test_genie_ui_renderer.cpp)
genie_add_test(genie_transform_gizmo_tests test_transform_gizmo.cpp)
genie_add_test(genie_curve_editor_tests test_curve_editor_render.cpp)
genie_add_test(genie_image_pivot_sync_tests test_image_pivot_sync.cpp)

# Only meaningful with the SDL_GPU backend compiled in (see the top-level
# CMakeLists.txt's GENIE_ENABLE_SDL3_GPU option): without it,
# render_viewport_deferred() is a reserve-space no-op with nothing
# deferred-specific to assert.
if(GENIE_ENABLE_SDL3_GPU)
  genie_add_test(genie_ui_renderer_deferred_tests test_genie_ui_renderer_deferred.cpp)
endif()
