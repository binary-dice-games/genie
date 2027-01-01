genie_add_test(genie_imgui_tests
  test_curve_editor_render.cpp
  test_image_pivot_sync.cpp
  test_cull_volume_gizmo.cpp
  test_light_gizmo.cpp
  test_shape_gizmo.cpp
  test_light_selection.cpp
  test_sprite_pivot_editor.cpp
)
set(genie_test_font
    "${CMAKE_SOURCE_DIR}/extern/wish/extern/imgui/misc/fonts/Cousine-Regular.ttf")

if(GENIE_ENABLE_SDL3_GPU OR GENIE_ENABLE_SDL3_GL)
  target_sources(genie_imgui_tests PRIVATE
    test_genie_ui_renderer.cpp
    test_timeline_renderer.cpp
    test_memory_bar.cpp
    test_atlas_coverage_map.cpp
    test_tileset_editor.cpp
    test_scene_preview_cache.cpp
    test_world_view.cpp
    test_media_preview.cpp
    test_string_table_editor.cpp
    test_transform_gizmo.cpp
    test_genie_ui_renderer_deferred.cpp
    test_tilemap_render.cpp
    test_directional_sprites.cpp
    test_sprite_items.cpp
    test_cull_volumes_render.cpp
    test_tile_tool.cpp
    test_perf_render.cpp
    test_occlusion_pass.cpp
    test_shadow_pass.cpp
  )
  target_compile_definitions(genie_imgui_tests PRIVATE
    GENIE_TEST_FONT="${genie_test_font}")
  # test_media_preview.cpp encodes its clip with ogv_test_clip.hpp, see
  # src/video/tests/CMakeLists.txt.
  target_link_libraries(genie_imgui_tests PRIVATE genie_theora Vorbis::vorbisenc Vorbis::vorbis Ogg::ogg)
  if(NOT EMSCRIPTEN)
    target_sources(genie_imgui_tests PRIVATE test_post_processing_render.cpp test_sprite_shader_render.cpp
      test_asset_preview.cpp)
    target_link_libraries(genie_imgui_tests PRIVATE genie_toolchains)
    add_dependencies(genie_imgui_tests genie_demo_assets)
    target_include_directories(genie_imgui_tests PRIVATE ${CMAKE_SOURCE_DIR}/extern/wish/extern/stb)
    target_compile_definitions(genie_imgui_tests PRIVATE
      GENIE_DEMO_RESOURCES="${CMAKE_SOURCE_DIR}/projects/demo/resources"
      GENIE_DEMO_ASSETS="${CMAKE_SOURCE_DIR}/projects/demo/assets")
  endif()
endif()

if(GENIE_ENABLE_SDL3_GL AND NOT EMSCRIPTEN)
  target_sources(genie_imgui_tests PRIVATE test_shadow_pass_gl.cpp test_geometry_normal_gl.cpp
    test_tilemap_ao_gl.cpp)
endif()
