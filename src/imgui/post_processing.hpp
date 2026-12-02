// MIT License © 2026 Binary Dice Games
/**
 * @file post_processing.hpp
 * @brief Runs a planned post-processing chain on a deferred-capable
 *        renderer (spec/34_post_processing/DESIGN.md section 4, steps 5-8):
 *        compose, effect passes, resolve, history, feedback and the present
 *        pass, with the persistent per-(Viewport, camera) state they need.
 *
 * Called by `render_viewport_deferred()` after the lighting pass; everything
 * scene-related arrives in `post_frame_inputs`, so this file knows nothing
 * about the scene graph. Render thread only.
 */
#pragma once

#include "src/render/deferred_renderer.hpp"
#include "src/render/post_chain.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace bdg::genie {

/// @brief What the chain samples and needs from the frame.
struct post_frame_inputs {
  ImTextureID lit{};          ///< The lighting pass's output (scene format).
  ImTextureID albedo{};       ///< G-buffer target 0.
  ImTextureID normal{};       ///< G-buffer target 1.
  ImTextureID light{};        ///< Illumination-only target, or null.
  ImTextureID aux_motion{};   ///< Aux target 0 (velocity, depth), or null.
  ImTextureID aux_mask{};     ///< Aux target 1 (mask), or null.
  ImTextureID overlay_lit{};  ///< Layers drawn after post-processing (section 3.9), or null.
  bool clears = true;         ///< Camera "SolidColor": compose paints the background.
  std::array<float, 4> background{0, 0, 0, 0};
  float exposure = 1.0f;
  std::array<float, 3> tint{1, 1, 1}; ///< Colour filter x gamma (today's composite tint).
  post::tonemapper tone = post::tonemapper::None;
  int viewport_width = 0;     ///< The Viewport's on-screen size.
  int viewport_height = 0;
  bool upscale_nearest = true;
  std::array<float, 4> camera{0, 0, 1, 360}; ///< x, y, zoom, orthographic size.
  std::array<float, 4> pointer{0, 0, 0, 0};  ///< uv x, uv y, buttons, inside.
  std::array<float, 2> distance_range{0.5f, 4.0f};
  /// Up to `post::kMaxPostLights`: uv x, uv y, radius (uv of height), type,
  /// r, g, b (times intensity), 0.
  std::vector<std::array<float, 8>> lights;
  double time_seconds = 0.0;  ///< Seconds since start (game and real time).
  uint64_t frame_index = 0;   ///< Monotonic frame counter (state expiry, seed).
};

/// @brief Resolves an effect texture's asset path to a GPU texture, or null.
using post_texture_resolver = std::function<ImTextureID(const std::string& path)>;

/// @brief The chain's result.
struct post_frame_result {
  gpu_target_group group = nullptr; ///< Final target (for offscreen readback).
  ImTextureID texture{};            ///< Final image, at `width` x `height`.
  int width = 0;
  int height = 0;
  int passes_run = 0;               ///< GPU passes this call issued (tests).
};

/**
 * @brief Runs @p plan (which must have `runs` set).
 *
 * @param state_key  Identifies the (Viewport, camera) pair whose persistent
 *                   targets, history and feedback this call uses.
 * @param generation The camera's `history_generation()`: a change resets
 *                   history and feedback (a cut), as does any change of the
 *                   plan's shape or sizes.
 * @return The final image. Slots whose pipelines fail to build are passed
 *         through (logged once per effect).
 */
post_frame_result run_post_chain(deferred_capable_renderer& gpu, uint64_t state_key, uint64_t generation,
    const post::post_plan& plan, const post_frame_inputs& in, const post_texture_resolver& resolve_texture);

/// @brief Releases the persistent targets of every chain state not used
///        during the last @p max_idle_frames frames before @p frame_index.
void release_idle_post_states(deferred_capable_renderer& gpu, uint64_t frame_index, uint64_t max_idle_frames = 120);

/// @brief Number of live chain states (tests).
size_t post_state_count();

} // namespace bdg::genie
