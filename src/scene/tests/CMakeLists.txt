genie_add_test(genie_scene_tests
  test_scene_classes.cpp
  test_animated_sprite_component.cpp
  test_scene_serialization.cpp
  test_quad_tree.cpp
  test_component_index.cpp
  test_prefab_codec.cpp
  test_default_values.cpp
  test_layer_parallax.cpp
  test_sort_order.cpp
  test_tilemap_component.cpp
  test_tile_autotile.cpp
  test_tilemap_draw.cpp
  test_tilemap_collision.cpp
  test_sketch_layer.cpp
  test_sketch_draw.cpp
  test_agent_info.cpp
  test_removed_material.cpp
  test_mesh_slicing.cpp
  test_occluder.cpp
  test_tilemap_occluder.cpp
  test_tilemap_ao.cpp
  test_scene_grid.cpp
  test_component_cache.cpp
  test_cull_volumes.cpp
)
target_compile_definitions(genie_scene_tests PRIVATE SKETCH_LIBRARY_DIR="${CMAKE_SOURCE_DIR}/resources/sketch/library" SKETCH_TEST_FONT="${CMAKE_SOURCE_DIR}/resources/sketch/fonts/Caveat-Regular.ttf")
target_compile_definitions(genie_scene_tests PRIVATE GENIE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
