// MIT License © 2026 Binary Dice Games
/// @file genie_registry.cpp
/// @brief Implementation of register_engine_classes().
#include "src/extensions/extension_registry.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/imgui/asset_preview.hpp"
#include "src/imgui/media_preview.hpp"
#include "src/imgui/sprite_pivot_editor.hpp"
#include "src/imgui/string_table_editor.hpp"
#include "src/imgui/atlas_coverage_map.hpp"
#include "src/imgui/tileset_editor.hpp"
#include "src/imgui/world_view.hpp"
#include "src/imgui/timeline_renderer.hpp"
#include "src/imgui/memory_bar.hpp"
#endif // GENIE_PLAYER_ONLY
#include "src/server/genie_registry.hpp"
#include "src/net/net_attributes.hpp"
#include "src/net/network_manager.hpp"
#include "src/scene/network_component.hpp"

#include "src/animation/animation_manager.hpp"
#include "src/scene/animation_component.hpp"
#include "src/assets/asset.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/assets/font_asset.hpp"
#include "src/assets/post_effect_asset.hpp"
#include "src/assets/shader_asset.hpp"
#include "src/assets/sound_asset.hpp"
#include "src/assets/texture_asset.hpp"
#include "src/assets/video_asset.hpp"
#include "src/audio/audio_manager.hpp"
#ifdef GENIE_PLAYER_ONLY
#include "src/player/player_shell.hpp"
#else
#include "src/editor/asset_window.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/editor_shell.hpp"
#include "src/editor/game_shell.hpp"
#include "src/editor/hierarchy_window.hpp"
#include "src/editor/inspector_window.hpp"
#include "src/editor/layers_window.hpp"
#include "src/editor/animation_window.hpp"
#include "src/editor/history_window.hpp"
#include "src/editor/world_window.hpp"
#include "src/editor/log_window.hpp"
#include "src/editor/debug_window.hpp"
#include "src/editor/performance_window.hpp"
#include "src/editor/build_window.hpp"
#include "src/editor/sketch_panel.hpp"
#include "src/editor/tile_palette_window.hpp"
#include "src/editor/nav_mesh_editor_window.hpp"
#endif // GENIE_PLAYER_ONLY
#include "src/events/event_manager.hpp"
#include "src/game_ui/ui_components.hpp"
#include "src/game_ui/ui_manager.hpp"
#include "src/game_ui/ui_widgets.hpp"
#include "src/i18n/localization_manager.hpp"
#include "src/input/cursor_manager.hpp"
#include "src/input/input_action_map.hpp"
#include "src/input/input_manager.hpp"
#include "src/navigation/nav_manager.hpp"
#include "src/scene/vision_component.hpp"
#include "src/scene/vision_map_component.hpp"
#include "src/vision/vision_manager.hpp"
#include "src/particle/particle_attractor_component.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/particle/curve_editor_element.hpp"
#endif // GENIE_PLAYER_ONLY
#include "src/particle/particle_emitter_component.hpp"
#include "src/particle/particle_force_field_component.hpp"
#include "src/particle/particle_manager.hpp"
#include "src/physics/physics_manager.hpp"
#include "src/scene/animated_sprite_component.hpp"
#include "src/scene/audio_listener.hpp"
#include "src/scene/audio_source.hpp"
#include "src/scene/component.hpp"
#include "src/scene/cull_volume_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/camera_component.hpp"
#include "src/scene/light_component.hpp"
#include "src/scene/occluder_component.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/assets/prefab_asset.hpp"
#include "src/server/package_manager.hpp"
#include "src/server/performance_manager.hpp"
#include "src/server/prefab_manager.hpp"
#include "src/scene/prefab_instance_component.hpp"
#include "src/scene/agent_info_component.hpp"
#include "src/scene/nav_blocking_component.hpp"
#include "src/scene/sketch_element.hpp"
#include "src/scene/sketch_layer.hpp"
#include "src/scene/nav_terrain_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/path_follower_component.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/rigidbody_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/text_component.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/tile_sprite_component.hpp"
#include "src/scene/trigger_component.hpp"
#include "src/scene/floor_agent_component.hpp"
#include "src/scene/video_component.hpp"
#include "src/scripting/coroutine_manager.hpp"
#include "src/scripting/script_manager.hpp"
#include "src/assets/script_asset.hpp"
#include "src/assets/animation_asset.hpp"
#include "src/assets/cursor_asset.hpp"
#include "src/assets/world_asset.hpp"
#include "src/scene/script_component.hpp"
#include "src/loading/scene_loader.hpp"
#include "src/persistence/save_manager.hpp"
#include "src/persistence/settings_store.hpp"
#include "src/server/scene_manager.hpp"
#include "src/ui/viewport.hpp"

#include "src/video/video_manager.hpp"

#include <server/registry.hpp>

namespace bdg::genie {

void register_engine_classes() {
  // Dependency order: asset before its subclasses.
  register_asset();
  register_texture_asset();
  register_shader_asset();
  register_post_effect_asset();
  register_atlas_asset();
  register_tileset_asset();
  register_font_asset();
  register_sound_asset();
  register_video_asset();
  register_script_asset();
  register_animation_asset();
  register_cursor_asset();
  register_world_asset();
  register_prefab_asset();
  register_asset_manager();

  // component before its subclasses, then object, layer, scene.
  register_component();
  register_pose_component();
  register_sprite_component();
  // MaterialComponent was removed (spec/42_sprite_surface): its name stays
  // known so loading an old scene can warn about it by name (DESIGN D4).
  bison::register_key_name(bison::hash("MaterialComponent"), "MaterialComponent");
  register_animated_sprite_component();
  register_animation_component();
  register_particle_emitter_component();
  register_particle_attractor_component();
  register_particle_force_field_component();
  register_light_component();
  register_occluder_component();
  register_vision_components();
  register_vision_map_component();
  register_cull_volume_components();
  register_camera_component();
  register_text_component();
  register_ui_components();
  register_ui_widgets();
  register_tilemap_component();
  register_tile_sprite_component();
  register_audio_source();
  register_audio_listener();
  register_video_component();
  register_rigidbody_component();
  register_trigger_component();
  register_path_follower_component();
  register_floor_agent_component();
  register_script_component();
  register_nav_blocking_component();
  register_agent_info_component();
  register_nav_terrain_component();
  register_prefab_instance_component();
  register_network_component();
  register_object();
  register_layer();
  register_sketch_element();
  register_sketch_layer();
  register_scene();
  register_scene_manager();
  register_scene_loader();
  register_save_manager();
  register_settings_store();
  register_prefab_manager();
  register_package_manager();
  register_performance_manager();
  register_network_manager();

  register_event_manager();
  register_input_binding();
  register_input_action();
  register_input_action_map();
  register_input_manager();
  register_cursor_manager();
  register_audio_manager();
  register_physics_manager();
  register_nav_manager();
  register_vision_manager();
  register_animation_manager();
  register_particle_manager();
  register_video_manager();
  register_coroutine_manager();
  register_localization_manager();
  register_ui_manager();
  register_script_manager();
#ifdef GENIE_PLAYER_ONLY
  register_player_shell();
#else
  register_editor_manager();
  register_layers_window();
  register_hierarchy_window();
  register_inspector_window();
  register_asset_window();
  register_nav_mesh_editor_window();
  register_log_window();
  register_performance_window();
  register_debug_window();
  register_build_window();
  register_tile_palette_window();
  register_sketch_panel();
  register_history_window();
  register_world_window();
  register_animation_window();
  register_editor_shell();
  register_game_shell();
#endif // GENIE_PLAYER_ONLY

  // Viewport is a "wish"-namespace class with parent "Element"_key, so
  // Element must already be registered -- call register_all() ourselves
  // rather than relying on wish::server::start()'s own call, since that runs
  // *after* genie::server::start() calls register_engine_classes().
  wish::register_all();
  register_viewport();
#ifndef GENIE_PLAYER_ONLY
  register_curve_editor_element();
  register_timeline_element();
  register_memory_bar_element();
  register_sprite_pivot_editor_element();
  register_asset_preview_element();
  register_media_preview_elements();
  register_atlas_coverage_map_element();
  register_tileset_editor_element();
  register_world_editor_element();
  register_world_preview_element();
  register_string_table_editor_element();
#endif // GENIE_PLAYER_ONLY
  // Installed extensions' classes (spec/41), before the net check covers them.
  extension_registry::register_classes();
  // Interpolated only on float fields (spec/39_networking section 8.1).
  check_net_attributes(bison::key_t{"genie"});
}

} // namespace bdg::genie
