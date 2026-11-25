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

#include <cstdint>

#include <memory>
#include <string>

namespace bdg::genie {

/**
 * @brief References a `video_asset` by lookup name, played back by
 * `video_manager` (spec/16_video/DESIGN.md) over an object's own
 * `MeshComponent` geometry, with its audio track spatialized at the owning
 * object's world position (mirroring `audio_source`'s own spatialization
 * contract).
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
 *  - `"channel_layout"` (`key_t`, default `"None"_key`) -- how the decoded
 *    video frame is split into a grid of cells, each cell feeding one of
 *    the material system's own texture channels (`atlas_channel::Albedo`/
 *    `Normal`/`Depth`, spec/03_assets/DESIGN.md's "Concrete asset classes"
 *    section) plus an alpha mask -- mainstream video codecs carry none of
 *    those, so this packed-grid convention is genie's supported way to author
 *    them for video (spec/16_video/DESIGN.md's "Packed-channel compositing"
 *    section); `video_manager` splits the grid and composites each channel's
 *    real texture on its decode thread. One of:
 *      - `"None"_key` (1x1 grid: the whole decoded frame is color, opaque,
 *        no mask/normal/depth -- the common case).
 *      - `"SideBySideRightIsMask"_key` (1x2 grid, split left/right: left
 *        half is color, right half is a grayscale alpha mask).
 *      - `"StackedBottomIsMask"_key` (1x2 grid, split top/bottom: top half
 *        is color, bottom half is a grayscale alpha mask).
 *      - `"Grid2x2"_key` (2x2 grid, four equal quadrants: top-left is
 *        color, top-right is a grayscale alpha mask, bottom-left is a
 *        tangent-space normal map, bottom-right is grayscale depth --
 *        matching `material_asset`'s own albedo/normal/depth channel
 *        trio plus alpha).
 *  - `"play_state"` (`key_t`, default `"stopped"_key`) -- one of
 *    `"stopped"_key`/`"playing"_key`/`"paused"_key`, identical contract to
 *    `audio_source::"play_state"`.
 *  - `"play_request_id"` (`int32_t`, default `0`) -- bumped by every
 *    `play()` call, identical contract to `audio_source::"play_request_id"`.
 *
 * **Holds zero engine state.** `video_manager` -- not this component --
 * owns the mapping from an owning object's stable `"id"` to its live decode
 * thread, decoded-frame queue, and GPU texture (spec/16_video/DESIGN.md's
 * rationale, identical to `audio_source`'s/`animated_mesh_component`'s own
 * "component holds zero live engine state" convention).
 *
 * `play_state()`/`play_request_id()`/`autoplay()`/`loop()`/`volume()`/
 * `muted()`/`attenuation_model()`/`min_distance()`/`max_distance()`/
 * `channel_layout()` are cached read accessors (`component.hpp`'s "Hot
 * field pointer cache" section) -- `video_manager::start_or_update_track()`
 * re-reads all ten from every VideoComponent on every tick.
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

  /// @brief Cached write of `"play_state"`, shared by `play()`/`pause()`/
  ///        `stop()` and by `video_manager`'s own tick (the one place a
  ///        plain field write happens outside those methods -- mirrors
  ///        `audio_source::set_play_state()`).
  void set_play_state(bison::key_t state);

  /// @brief Cached `get_as<key_t>("play_state"_key, "stopped"_key)`.
  bison::key_t play_state() const {
    return cached_field_or<bison::key_t>(*this, play_state_field_, bison::key_t{"play_state"}, bison::key_t{"stopped"});
  }
  /// @brief Cached `get_as<int32_t>("play_request_id"_key, 0)`.
  std::int32_t play_request_id() const {
    return cached_field_or<std::int32_t>(*this, play_request_id_field_, bison::key_t{"play_request_id"}, 0);
  }
  /// @brief Cached `get_as<bool>("autoplay"_key, false)`.
  bool autoplay() const { return cached_field_or<bool>(*this, autoplay_field_, bison::key_t{"autoplay"}, false); }
  /// @brief Cached `get_as<bool>("loop"_key, false)`.
  bool loop() const { return cached_field_or<bool>(*this, loop_field_, bison::key_t{"loop"}, false); }
  /// @brief Cached `get_as<float>("volume"_key, 1.0f)`.
  float volume() const { return cached_field_or<float>(*this, volume_field_, bison::key_t{"volume"}, 1.0f); }
  /// @brief Cached `get_as<bool>("muted"_key, false)`.
  bool muted() const { return cached_field_or<bool>(*this, muted_field_, bison::key_t{"muted"}, false); }
  /// @brief Cached `get_as<key_t>("attenuation_model"_key, "Inverse"_key)`.
  bison::key_t attenuation_model() const {
    return cached_field_or<bison::key_t>(
        *this, attenuation_model_field_, bison::key_t{"attenuation_model"}, bison::key_t{"Inverse"});
  }
  /// @brief Cached `get_as<float>("min_distance"_key, 1.0f)`.
  float min_distance() const {
    return cached_field_or<float>(*this, min_distance_field_, bison::key_t{"min_distance"}, 1.0f);
  }
  /// @brief Cached `get_as<float>("max_distance"_key, 1000.0f)`.
  float max_distance() const {
    return cached_field_or<float>(*this, max_distance_field_, bison::key_t{"max_distance"}, 1000.0f);
  }
  /// @brief Cached `get_as<key_t>("channel_layout"_key, "None"_key)`.
  bison::key_t channel_layout() const {
    return cached_field_or<bison::key_t>(
        *this, channel_layout_field_, bison::key_t{"channel_layout"}, bison::key_t{"None"});
  }

 private:
  std::shared_ptr<video_asset> resolved_video_;

  mutable bison::field* video_name_field_ = nullptr;
  mutable bison::field* play_state_field_ = nullptr;
  mutable bison::field* play_request_id_field_ = nullptr;
  mutable bison::field* autoplay_field_ = nullptr;
  mutable bison::field* loop_field_ = nullptr;
  mutable bison::field* volume_field_ = nullptr;
  mutable bison::field* muted_field_ = nullptr;
  mutable bison::field* attenuation_model_field_ = nullptr;
  mutable bison::field* min_distance_field_ = nullptr;
  mutable bison::field* max_distance_field_ = nullptr;
  mutable bison::field* channel_layout_field_ = nullptr;
};

/**
 * @brief Register `video_component` as `"VideoComponent"` in the `"genie"`
 *        bison namespace, with parent `"Component"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_video_component();

} // namespace bdg::genie
