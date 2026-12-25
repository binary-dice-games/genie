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

#include "src/math/transform2d.hpp"
#include "src/math/view_2d.hpp"
#include "src/render/deferred_renderer.hpp"
#include "src/render/post_chain.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace bdg::genie {

/// @brief What the chain samples and needs from the frame.
struct post_frame_inputs {
  ImTextureID lit{};          ///< The lighting pass's output (scene format).
  ImTextureID albedo{};       ///< G-buffer target 0.
  ImTextureID normal{};       ///< G-buffer target 1.
  ImTextureID light{};        ///< Illumination-only target, or null.
  ImTextureID sight{};        ///< Sight buffer (spec/52_visibility), or null.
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
  /// The frame number and seed effects see, instead of `frame_index`: a
  /// repeatable render sets it, while expiry keeps counting real frames.
  std::optional<uint64_t> shader_frame;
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
  int effects_run = 0;              ///< Slots whose effect ran.
  int effects_failed = 0;           ///< Slots passed through: a pipeline failed to build.
  std::string error;                ///< The compiler's message of the last failed slot.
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

/**
 * @brief A persistent target id owned by the chain state @p state_key, for
 *        passes `render_viewport_deferred()` runs before the chain (the lit
 *        target with its `light` output, the aux pass, overlay layers):
 *        released with the state. @p slot distinguishes the targets.
 */
uint64_t reserve_post_target(deferred_capable_renderer& gpu, uint64_t state_key, uint32_t slot);

/// @brief Forgets what chain state @p state_key remembers of earlier frames
///        (history, feedback, motion, clock), keeping its targets.
void reset_post_state(deferred_capable_renderer& gpu, uint64_t state_key);

/// @brief Drops chain state @p state_key and its targets. No-op if there is
///        none. Not while one of its textures is still to be drawn this frame.
void release_post_state(deferred_capable_renderer& gpu, uint64_t state_key);

/// @brief Copies @p source into the persistent target @p target_id
///        (`gpu_pass_desc::target_id`) of @p width x @p height, which the
///        caller releases. Shared targets are reused by the next pass of the
///        same shape, so an image kept beyond its render needs this.
gpu_target_group copy_to_target(
    deferred_capable_renderer& gpu, ImTextureID source, uint64_t target_id, int width, int height);

/// @brief Last frame's camera view and object transforms, for the aux
///        pass's velocity (DESIGN 3.5); kept with the chain state.
struct post_motion_history {
  uint64_t generation = 0;
  bool has_prev = false;
  view_2d base_prev;
  std::unordered_map<uint64_t, transform2d> transforms; ///< By object id.
};

/// @brief The motion history of chain state @p state_key (created empty).
post_motion_history& post_motion_history_of(deferred_capable_renderer& gpu, uint64_t state_key);

/// @brief Slots for `reserve_post_target()`.
inline constexpr uint32_t kPostTargetLit = 1;
inline constexpr uint32_t kPostTargetAux = 2;
inline constexpr uint32_t kPostTargetOverlayGbuffer = 3;
inline constexpr uint32_t kPostTargetOverlayLit = 4;

/// @brief Releases the persistent targets of every chain state not used
///        during the last @p max_idle_frames frames before @p frame_index.
void release_idle_post_states(deferred_capable_renderer& gpu, uint64_t frame_index, uint64_t max_idle_frames = 120);

/// @brief Called with a renderer that is being destroyed (from
///        `forget_post_states()`), so other per-renderer caches -- the glyph
///        atlas of text rendering -- drop their handles too.
using renderer_forget_hook = void (*)(const deferred_capable_renderer*);
void add_renderer_forget_hook(renderer_forget_hook hook);

/// @brief Number of live chain states (tests).
size_t post_state_count();

} // namespace bdg::genie
