// MIT License © 2026 Binary Dice Games
/**
 * @file perf_ids.hpp
 * @brief The systems, chart groups, counters and background kinds the
 *        performance monitor measures (spec/38_performance_panel/DESIGN.md
 *        sections 2.2 and 3).
 */
#pragma once

#include <cstddef>
#include <cstdint>

namespace bdg::genie::perf {

/// @brief Frame-thread systems: one table row each.
enum class system_id : uint8_t {
  scripts,
  script_gc, ///< collecting the garbage of scripts
  coroutines,
  physics,
  property_animation,
  sprite_animation,
  particles,
  input,
  audio,
  navigation,
  video,
  loading,
  network,
  cull_sort,
  geometry_build,
  geometry_pass,
  shadows,
  lighting,
  post,
  ui_widgets,
  ui_submit,
  thumbnails,
  overlays,
  perf_panel,
  other, ///< work time no scope claimed; computed, never scoped
  count
};

/// @brief Stacked-chart groups.
enum class group_id : uint8_t {
  logic,
  physics,
  animation,
  particles,
  render,
  other_simulation,
  ui_editor,
  other,
  count
};

/// @brief Per-frame counters. Values are `double`.
enum class counter_id : uint8_t {
  objects_total,
  objects_drawable,
  objects_visible,
  sprites_synced, ///< sprites synchronized with their image this frame
  cells_drawn,
  tiles_drawn,
  text_glyphs,
  draw_calls,
  ui_draw_calls,
  gpu_submits, ///< command buffers submitted (sdl3_gpu)
  render_passes,
  triangles,
  vertices,
  breaks_texture,
  breaks_shader,
  breaks_params,
  overdraw,
  textures_bound,
  textures_resident,
  texture_bytes,
  target_bytes,
  assets_loading,
  process_memory_bytes,
  emitters,
  particles_live,
  particles_drawn,
  physics_bodies,
  physics_triggers,
  physics_contacts,
  physics_substeps,
  nav_tasks_pending, ///< path requests and bakes queued or running on the nav worker
  lights_total,
  lights_in_view,
  lights_dropped, ///< in view but over the per-view light limit
  shadow_lights,
  shadow_casters,
  shadow_lights_dropped,
  post_passes,
  script_instances,
  coroutines,
  sounds_playing,
  videos_playing,
  net_corrections_per_s,
  net_input_buffer,
  ao_quads, ///< tilemap ambient occlusion bands (spec/60)
  gpu_ms, ///< negative when the backend cannot measure it
  count
};

/// @brief Work on threads other than the frame thread.
enum class background_id : uint8_t {
  asset_decode,
  video_decode,
  editor_panels, ///< Editor panels handling events, with the session locked.
  count
};

/// @brief What an attributed cost belongs to. `engine` is what the engine
///        itself spends around the scripts: looking for them, calling them.
enum class attribution_kind : uint8_t { script, post_effect, engine };
inline constexpr size_t kAttributionKindCount = 3;
/// @brief "script", "post_effect" or "engine".
constexpr const char* attribution_kind_name(attribution_kind kind) {
  constexpr const char* kNames[kAttributionKindCount] = {"script", "post_effect", "engine"};
  return kNames[static_cast<size_t>(kind)];
}

inline constexpr size_t kSystemCount = static_cast<size_t>(system_id::count);
inline constexpr size_t kGroupCount = static_cast<size_t>(group_id::count);
inline constexpr size_t kCounterCount = static_cast<size_t>(counter_id::count);
inline constexpr size_t kBackgroundCount = static_cast<size_t>(background_id::count);

/// @brief Stable identifier (also the Perfetto slice name), e.g. "physics".
const char* system_name(system_id id);
/// @brief Human-readable row label.
const char* system_label(system_id id);
group_id system_group(system_id id);
const char* group_name(group_id id);
const char* group_label(group_id id);
const char* counter_name(counter_id id);
const char* background_name(background_id id);

} // namespace bdg::genie::perf
