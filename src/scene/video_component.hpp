// MIT License © 2026 Binary Dice Games
/**
 * @file video_component.hpp
 * @brief genie::video_component -- decodes a video_asset frame-by-frame onto
 *        an object's mesh, with its audio track played spatialized,
 *        registered as "VideoComponent" in the "genie" bison namespace.
 */
#pragma once

#include "src/assets/asset_manager.hpp"
#include "src/assets/video_asset.hpp"
#include "src/scene/component.hpp"

#include <memory>
#include <string>

namespace bdg::genie {

/**
 * @brief References a `video_asset` by lookup name, played back by
 * `video_manager` (DESIGN.md §21) over an object's own `MeshComponent`
 * geometry, with its audio track spatialized at the owning object's world
 * position (mirroring `audio_source`'s own spatialization contract).
 *
 * Attaches alongside a plain `mesh_component` (which still supplies the
 * quad/grid geometry -- `"grid_cols"`/`"grid_rows"`/`"width"`/`"height"`),
 * the same way `animated_mesh_component` does -- it is otherwise
 * self-contained and does *not* need a `material_component`: its texture is
 * generated at runtime from decoded video frames, never resolved through a
 * baked `material_asset`/atlas.
 *
 * Fields (registered by `register_video_component()`):
 *  - `"video_name"` (`std::string`, default `""`) -- the same lookup name
 *    convention as `audio_source::"sound_name"`, resolved via
 *    `asset_manager` against the `"VideoAsset"_key` class.
 *  - `"loop"` (`bool`, default `false`) -- `true` seeks back to the start
 *    and continues playing when the video reaches its end; `false` holds
 *    the last decoded frame and stops (see `video_manager`'s end-of-stream
 *    handling).
 *  - `"autoplay"` (`bool`, default `false`) -- if set, `video_manager`
 *    starts this video the first tick it's discovered with no prior
 *    `play()`/`pause()`/`stop()` call, mirroring `audio_source::"autoplay"`.
 *  - `"volume"` (`float`, default `1.0`) -- audio track volume multiplier.
 *  - `"muted"` (`bool`, default `false`) -- suppresses the audio track
 *    entirely while the video still decodes and renders normally.
 *  - `"attenuation_model"` (`key_t`, default `"Inverse"_key`) -- one of
 *    `"None"_key`/`"Inverse"_key`/`"Linear"_key`/`"Exponential"_key`, the
 *    same enum `audio_source` uses, applied to the video's audio track.
 *  - `"min_distance"`/`"max_distance"` (`float`, default `1.0`/`1000.0`) --
 *    the distance range attenuation is computed over.
 *  - `"alpha_mode"` (`key_t`, default `"None"_key`) -- one of
 *    `"None"_key` (opaque RGB, most common), `"SideBySideRightIsMask"_key`
 *    (left half of the decoded frame is color, right half is a grayscale
 *    alpha mask), or `"StackedBottomIsMask"_key` (top half is color, bottom
 *    half is a grayscale alpha mask). Mainstream video codecs carry no
 *    alpha channel, so this packed convention is genie's supported
 *    transparency mechanism for video (DESIGN.md §21.4) -- `video_manager`
 *    composites the real RGBA texture on its decode thread.
 *  - `"play_state"` (`key_t`, default `"stopped"_key`) -- one of
 *    `"stopped"_key`/`"playing"_key`/`"paused"_key`, identical contract to
 *    `audio_source::"play_state"`.
 *  - `"play_request_id"` (`int32_t`, default `0`) -- bumped by every
 *    `play()` call, identical contract to `audio_source::"play_request_id"`.
 *
 * **Holds zero engine state.** `video_manager` -- not this component --
 * owns the mapping from an owning object's stable `"id"` to its live decode
 * thread, decoded-frame queue, and GPU texture (DESIGN.md §21's rationale,
 * identical to `audio_source`'s/`animated_mesh_component`'s own "component
 * holds zero live engine state" convention).
 */
class video_component : public component {
 public:
  explicit video_component(bison::dynamic&& base) : component(std::move(base)) {}

  /// @brief Manual `clone_ptr()` override so a `video_component` clone stays
  ///        a `video_component` (see `component`'s doc comment).
  ///        `resolved_video_` is intentionally not copied: it's a lazy
  ///        cache, not part of the component's data.
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<video_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief Set the video lookup name and invalidate the cached pointer.
  void set_video_name(const std::string& name);

  /// @brief The referenced `video_asset`, resolving and caching it via
  ///        @p manager on first access (or after `set_video_name()` changes
  ///        the name) -- line-for-line `audio_source::resolved_sound()`'s
  ///        pattern.
  /// @return The resolved asset, or `nullptr` if `"video_name"` is empty or
  ///         @p manager has no matching entry.
  video_asset* resolved_video(asset_manager& manager);

  /// @brief Start (or restart, if already playing) playback: sets
  ///        `"play_state"` to `"playing"_key` and bumps `"play_request_id"`.
  void play();

  /// @brief Pause playback in place: sets `"play_state"` to `"paused"_key`.
  ///        A no-op (from `video_manager`'s tick's point of view) if
  ///        nothing is currently playing.
  void pause();

  /// @brief Stop playback: sets `"play_state"` to `"stopped"_key`.
  void stop();

 private:
  std::shared_ptr<video_asset> resolved_video_;
};

/**
 * @brief Register `video_component` as `"VideoComponent"` in the `"genie"`
 *        bison namespace, with parent `"Component"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_video_component();

} // namespace bdg::genie
