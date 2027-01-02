genie_add_test(genie_editor_tests
  test_scene_path.cpp
  test_editor_ui_util.cpp
  test_editor_manager.cpp
  test_hierarchy_window.cpp
  test_layers_window.cpp
  test_inspector_window.cpp
  test_file_preview.cpp
  test_sprite_meta.cpp
  test_tileset_meta.cpp
  test_alpha_trace.cpp
  test_pending_bakes.cpp
  test_asset_window.cpp
  test_nav_mesh_editor_window.cpp
  test_editor_icons.cpp
  test_editor_shell.cpp
  test_play_mode.cpp
  test_log_window.cpp
  test_object_templates.cpp
  test_asset_drop.cpp
  test_prefab_commands.cpp
  test_prefab_ui.cpp
  test_block_tools.cpp
  test_building_tools.cpp
  test_tile_palette_window.cpp
  test_command_text.cpp
  test_undo_history.cpp
  test_history_window.cpp
  test_sketch_commands.cpp
  test_sketch_tool.cpp
  test_sketch_panel.cpp
  test_package_commands.cpp
  test_package_play_mode.cpp
  test_build_window.cpp
  test_animation_commands.cpp
  test_animation_window.cpp
  test_world_commands.cpp
  test_scene_preview.cpp
  test_asset_preview_settings.cpp
  test_performance_window.cpp
  test_game_shell.cpp
  # Last on purpose: listed first, the linker takes stb from wish before
  # the toolchains and then finds it defined twice.
  test_asset_files.cpp
)
target_compile_definitions(genie_editor_tests PRIVATE SKETCH_RESOURCE_DIR="${CMAKE_SOURCE_DIR}/resources/sketch"
  GENIE_BLOCK_GUIDES_DIR="${CMAKE_SOURCE_DIR}/spec/71_block_shapes/reference_tiles")
target_include_directories(genie_editor_tests PRIVATE ${CMAKE_SOURCE_DIR}/extern/wish/extern/stb)
