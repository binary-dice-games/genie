// MIT License © 2026 Binary Dice Games
/**
 * @file audio_source.hpp
 * @brief genie::audio_source -- plays a sound_asset spatialized at the
 *        owning object's position, registered as "AudioSourceComponent" in
 *        the "genie" bison namespace.
 */
#pragma once

#include "src/assets/asset_manager.hpp"
#include "src/assets/sound_asset.hpp"
#include "src/scene/component.hpp"

#include <cstdint>
#include <memory>
#include <string>

namespace bdg::genie {

/**
 * @brief References a `sound_asset` by lookup name and plays it spatialized
 * at the owning `object`'s world position (DESIGN.md §13.3).
 *
 * Fields (registered by `register_audio_source()`):
 *  - `"sound_name"` (`std::string`, default `""`) -- the same lookup name
 *    passed to `asset_manager::load()`/`find()` for the `"SoundAsset"_key`
 *    class. Never a `dynamic_ptr` -- see `material_component`'s identical
 *    convention and DESIGN.md §5's rationale.
 *  - `"volume"` (`float`, default `1.0`) -- per-source volume multiplier.
 *  - `"loop"` (`bool`, default `false`).
 *  - `"autoplay"` (`bool`, default `false`) -- if set, `audio_manager`
 *    starts this source the first tick it's discovered with no prior
 *    `play()`/`pause()`/`stop()` call (DESIGN.md §13.5).
 *  - `"attenuation_model"` (`key_t`, default `"Inverse"_key`) -- one of
 *    `"None"_key`/`"Inverse"_key`/`"Linear"_key`/`"Exponential"_key`, mapped
 *    to miniaudio's `ma_attenuation_model` by `audio_manager`.
 *  - `"min_distance"`/`"max_distance"` (`float`, default `1.0`/`1000.0`) --
 *    the distance range attenuation is computed over.
 *  - `"play_state"` (`key_t`, default `"stopped"_key`) -- one of
 *    `"stopped"_key`/`"playing"_key`/`"paused"_key`. Written by this
 *    component's own `play()`/`pause()`/`stop()` RMI methods, or by
 *    `audio_manager`'s tick itself when a non-looping sound naturally
 *    finishes (the one place a plain field write happens outside those
 *    methods).
 *  - `"play_request_id"` (`int32_t`, default `0`) -- bumped by every
 *    `play()` call, regardless of the current `play_state`. This is what
 *    lets `audio_manager` distinguish "restart this already-playing sound"
 *    from "leave the currently-playing instance alone" -- a single
 *    `play_state` field alone cannot express that distinction.
 *
 * No position/orientation fields: world position comes from the owning
 * `object`'s `world_transform()`, same as every other component (see
 * `light_component`).
 *
 * **Holds zero engine state.** `audio_manager` -- not this component --
 * owns the mapping from an owning object's stable `"id"` to its live
 * miniaudio sound (DESIGN.md §13.3's rationale: a live sound is mutable,
 * per-session runtime state, not a re-derivable cache like
 * `resolved_material_`, so it cannot safely ride along as a component
 * member the way that pattern works for read-only asset lookups).
 */
class audio_source : public component {
 public:
  explicit audio_source(bison::dynamic&& base) : component(std::move(base)) {}

  /// @brief Manual `clone_ptr()` override so an `audio_source` clone stays
  ///        an `audio_source` (see `component`'s doc comment).
  ///        `resolved_sound_` is intentionally not copied: it's a lazy
  ///        cache, not part of the component's data.
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<audio_source>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief Set the sound lookup name and invalidate the cached pointer.
  void set_sound_name(const std::string& name);

  /// @brief The referenced `sound_asset`, resolving and caching it via
  ///        @p manager on first access (or after `set_sound_name()` changes
  ///        the name) -- line-for-line
  ///        `material_component::resolved_material()`'s pattern.
  /// @return The resolved asset, or `nullptr` if `"sound_name"` is empty or
  ///         @p manager has no matching entry.
  sound_asset* resolved_sound(asset_manager& manager);

  /// @brief Start (or restart, if already playing) playback: sets
  ///        `"play_state"` to `"playing"_key` and bumps `"play_request_id"`.
  void play();

  /// @brief Pause playback in place: sets `"play_state"` to `"paused"_key`.
  ///        A no-op (from `audio_manager`'s tick's point of view) if
  ///        nothing is currently playing.
  void pause();

  /// @brief Stop playback: sets `"play_state"` to `"stopped"_key`.
  void stop();

 private:
  std::shared_ptr<sound_asset> resolved_sound_;
};

/**
 * @brief Register `audio_source` as `"AudioSourceComponent"` in the
 *        `"genie"` bison namespace, with parent `"Component"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_audio_source();

} // namespace bdg::genie
