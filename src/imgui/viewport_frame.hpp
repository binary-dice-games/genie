// MIT License © 2026 Binary Dice Games
/**
 * @file viewport_frame.hpp
 * @brief One render of a Viewport: what render_viewport_deferred() sets up,
 *        and the stages it runs over it (spec/07_rendering/DESIGN.md's "One
 *        frame" section): build_scene_geometry(), then run_viewport_passes().
 */
#pragma once

#include "src/imgui/frame_lights.hpp"
#include "src/imgui/post_processing.hpp"
#include "src/imgui/render_settings.hpp"
#include "src/imgui/shadow_pass.hpp"
#include "src/imgui/viewport_common.hpp"
#include "src/input/cursor_manager.hpp"
#include "src/perf/perf_monitor.hpp"
#include "src/render/geometry_batch.hpp"
#include "src/render/post_chain.hpp"

#include <imgui.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

#if defined(GENIE_SDL3_GPU_ENABLED) || defined(GENIE_SDL3_GL_ENABLED)

namespace bdg::genie::viewport {

struct viewport_frame {
  wish::imgui_renderer& r;
  const wish::context& s;
  const context& gs;
  deferred_capable_renderer& gpu;
  scene& sc;
  offscreen_capture* offscreen; ///< Set while `render_scene_offscreen()` draws.
  const render_settings& settings;

  bool game_view = false;
  int32_t scene_view = 0;       ///< Which of the editor's Scene views.
  int width = 0, height = 0;    ///< The Viewport on screen.
  int rw = 0, rh = 0;           ///< Render size: the same, or the camera's internal resolution.
  bool limited = false; ///< `"render.max_resolution"` made the render size smaller.
  view_2d view;                 ///< The base view (reference plane) at render size.
  game_camera camera;           ///< The game's, or the one whose effects are previewed.
  viewport_debug_view debug_view = viewport_debug_view::normal;

  std::shared_ptr<const post::post_plan> plan; ///< Never null.
  uint64_t state_key = 0;       ///< Of the state kept for this (Viewport, camera) pair.
  uint64_t post_generation = 0;
  int target_slot = 0;          ///< `gpu_pass_desc::slot` of the window's targets.

  /// Into the performance monitor. Off for offscreen renders, which are not
  /// part of the scene's numbers.
  bool measured = false;
  draw_stats stats{};

  frame_lights lights;
  frame_builder& geometry;
  /// One entry per visible layer (spec/33_2d_shadows/DESIGN.md section 3.3);
  /// empty while no light casts shadows.
  std::vector<shadow_layer> shadow_layers;
  /// Set while the chain wants motion, depth or masks (spec/34 DESIGN 3.5).
  post_motion_history* motion = nullptr;
  std::unordered_map<uint64_t, transform2d> transforms; ///< This frame's, by object id.

  /// The game's mouse cursor, set while the pointer is over this view and the
  /// window has to differ from its usual one.
  std::optional<cursor_image> cursor;

  std::optional<perf::scope> stage{}; ///< Set by enter().

  /// @brief The time shaders see: an offscreen render may fix it.
  float time() const {
    return offscreen && offscreen->view->fixed_inputs ? static_cast<float>(offscreen->view->fixed_inputs->time)
                                                      : current_time_seconds();
  }

  /// @brief Time from here on counts as @p id.
  void enter(perf::system_id id) {
    stage.reset();
    if (!offscreen)
      stage.emplace(id);
  }
  void count(perf::counter_id id, double value) const {
    if (measured)
      perf::monitor::instance().add(id, value);
  }
  void count_pass(double draws) const {
    count(perf::counter_id::render_passes, 1);
    count(perf::counter_id::draw_calls, draws);
  }
};

/// @brief Walks the layers back to front and gathers the frame's quads into
///        `f.geometry`, and what casts and receives shadows into
///        `f.shadow_layers`.
void build_scene_geometry(viewport_frame& f);

/// @brief Fills in `f.cursor`. Call where the view's image will go, before it.
void find_game_cursor(viewport_frame& f);

/// @brief Adds `f.cursor` to the frame's geometry, over every layer, when the
///        engine draws it (`cursor_mode::sprite`). After build_scene_geometry().
void draw_game_cursor(viewport_frame& f);

/// @brief What the passes leave for the window.
struct viewport_images {
  gpu_target_group final_group = nullptr; ///< Holds the finished image at target 0.
  ImTextureID image{};  ///< The finished image.
  ImTextureID albedo{}; ///< The G-buffer's colours, for the debug view.
};

/// @brief Draws the gathered geometry through every GPU pass: G-buffer, aux,
///        shadow mask, lighting, overlay layers and the post-processing
///        chain.
viewport_images run_viewport_passes(viewport_frame& f);

} // namespace bdg::genie::viewport

#endif
