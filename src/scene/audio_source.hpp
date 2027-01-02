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
 * at the owning `object`'s world position (spec/10_audio/DESIGN.md's
 * "`audio_source`" section).
 *
 * Fields (registered by `register_audio_source()`):
 *  - `"sound_name"` (`std::string`, default `""`) -- the same lookup name
 *    passed to `asset_manager::load()`/`find()` for the `"SoundAsset"_key`
 *    class. Never a `dynamic_ptr` -- see `text_component`'s identical
 *    convention and the rationale in spec/04_scene_graph/DESIGN.md's
 *    "Referencing assets from the scene tree" section.
 *  - `"volume"` (`float`, default `1.0`) -- per-source volume multiplier.
 *  - `"loop"` (`bool`, default `false`).
 *  - `"autoplay"` (`bool`, default `false`) -- if set, `audio_manager`
 *    starts this source the first tick it's discovered with no prior
 *    `play()`/`pause()`/`stop()` call (spec/10_audio/DESIGN.md's
 *    "`audio_manager`" section).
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
 * `play_state()`/`play_request_id()`/`autoplay()`/`loop()`/`volume()`/
 * `attenuation_model()`/`min_distance()`/`max_distance()` are cached read
 * accessors (`component.hpp`'s "Hot field pointer cache" section) --
 * `audio_manager::start_or_update_source()` re-reads all eight from every
 * AudioSourceComponent on every tick.
 *
 * No position/orientation fields: world position comes from the owning
 * `object`'s `world_transform()`, same as every other component (see
 * `light_component`).
 *
 * **Holds zero engine state.** `audio_manager` -- not this component --
 * owns the mapping from an owning object's stable `"id"` to its live
 * miniaudio sound (the rationale in spec/10_audio/DESIGN.md's "`audio_source`"
 * section: a live sound is mutable, per-session runtime state, not a
 * re-derivable cache like `sprite_component::resolved_atlas_`, so it cannot safely ride along
 * as a component member the way that pattern works for read-only asset
 * lookups).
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

  /// @brief The sound's lookup name (the `"sound_name"` field).
  const std::string& sound_name() const;

  /// @brief The referenced `sound_asset`, resolving and caching it via
  ///        @p manager on first access (or after the `"sound_name"` field
  ///        changed, however it was written) -- line-for-line
  ///        `text_component::resolved_font()`'s pattern.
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

  /// @brief Cached write of `"play_state"`, shared by `play()`/`pause()`/
  ///        `stop()` and by `audio_manager`'s own tick (the one place a
  ///        plain field write happens outside those methods -- see the
  ///        `"play_state"` field doc comment above).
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
  /// @brief Cached `get_as<key_t>("attenuation_model"_key, "Inverse"_key)`.
  bison::key_t attenuation_model() const {
    return cached_field_or<bison::key_t>(
        *this, attenuation_model_field_, bison::key_t{"attenuation_model"}, bison::key_t{"Inverse"});
  }
  /// @brief Cached `get_as<key_t>("bus"_key, "Sfx"_key)` (spec/44_game_ui
  ///        section 9.5).
  bison::key_t bus() const {
    return cached_field_or<bison::key_t>(*this, bus_field_, bison::key_t{"bus"}, bison::key_t{"Sfx"});
  }
  /// @brief Cached `get_as<float>("min_distance"_key, 1.0f)`.
  float min_distance() const {
    return cached_field_or<float>(*this, min_distance_field_, bison::key_t{"min_distance"}, 1.0f);
  }
  /// @brief Cached `get_as<float>("max_distance"_key, 1000.0f)`.
  float max_distance() const {
    return cached_field_or<float>(*this, max_distance_field_, bison::key_t{"max_distance"}, 1000.0f);
  }

 private:
  std::shared_ptr<sound_asset> resolved_sound_;
  std::string resolved_name_; ///< The name `resolved_sound_` was loaded by.

  mutable bison::field_cache sound_name_field_;
  mutable bison::field_cache play_state_field_;
  mutable bison::field_cache play_request_id_field_;
  mutable bison::field_cache autoplay_field_;
  mutable bison::field_cache loop_field_;
  mutable bison::field_cache volume_field_;
  mutable bison::field_cache attenuation_model_field_;
  mutable bison::field_cache min_distance_field_;
  mutable bison::field_cache bus_field_;
  mutable bison::field_cache max_distance_field_;
};

/**
 * @brief Register `audio_source` as `"AudioSourceComponent"` in the
 *        `"genie"` bison namespace, with parent `"Component"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_audio_source();

} // namespace bdg::genie
