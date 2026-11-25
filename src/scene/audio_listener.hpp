// MIT License © 2026 Binary Dice Games
/**
 * @file audio_listener.hpp
 * @brief genie::audio_listener -- the session's "ears", registered as
 *        "AudioListenerComponent" in the "genie" bison namespace.
 */
#pragma once

#include "src/math/transform2d.hpp"
#include "src/scene/component.hpp"

namespace bdg::genie {

/**
 * @brief Identifies the owning `object` as the scene's spatial-audio
 * listener (spec/10_audio/DESIGN.md's "`audio_listener`" section).
 *
 * Field (registered by `register_audio_listener()`):
 *  - `"master_volume"` (`float`, default `1.0`) -- scales every
 *    `audio_source`-driven sound at once (the "spatial" mix bus,
 *    spec/10_audio/DESIGN.md's "`audio_manager`" section), independent of the
 *    separate music/crossfade bus.
 *
 * No position/orientation fields, same rule every component follows:
 * world position comes from the owning `object`'s `world_transform()`.
 * "Forward" (needed for stereo panning) is likewise derived, not stored --
 * `forward()` applies the object's world transform to the canonical local
 * vector `{0, -1}`, the same derivation `light_component`'s directional
 * light direction uses.
 *
 * **Discovery.** `audio_manager`'s tick walks the ticked scene's layers
 * looking for the first `AudioListenerComponent` it finds
 * (spec/10_audio/DESIGN.md's "`audio_listener`" section) -- this component does
 * not need to register itself anywhere or hold a back-reference of its own.
 */
class audio_listener : public component {
 public:
  explicit audio_listener(bison::dynamic&& base) : component(std::move(base)) {}

  /// @brief Manual `clone_ptr()` override so an `audio_listener` clone
  ///        stays an `audio_listener` (see `component`'s doc comment).
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<audio_listener>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief The listener's world-space forward direction: @p world_transform
  ///        applied to the canonical local vector `{0, -1}` -- the same
  ///        derivation `light_component`'s directional light uses.
  static vec2 forward(const transform2d& world_transform) {
    return world_transform.apply_vector({0.0f, -1.0f});
  }

  /// @brief Cached `get_as<float>("master_volume"_key, 1.0f)`. Read every
  ///        `audio_manager` tick (`component.hpp`'s "Hot field pointer
  ///        cache" section).
  float master_volume() const {
    return cached_field_or<float>(*this, master_volume_field_, bison::key_t{"master_volume"}, 1.0f);
  }

 private:
  mutable bison::field* master_volume_field_ = nullptr;
};

/**
 * @brief Register `audio_listener` as `"AudioListenerComponent"` in the
 *        `"genie"` bison namespace, with parent `"Component"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_audio_listener();

} // namespace bdg::genie
