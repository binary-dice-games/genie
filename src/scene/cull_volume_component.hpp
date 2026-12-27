// MIT License © 2026 Binary Dice Games
/**
 * @file cull_volume_component.hpp
 * @brief genie::cull_volume_component and genie::cull_target_component
 *        (spec/67_cull_volumes/DESIGN.md sections 3.1 and 3.4), registered as
 *        "CullVolumeComponent" and "CullTargetComponent".
 */
#pragma once

#include "src/math/slice_cut.hpp"
#include "src/math/vec3.hpp"
#include "src/scene/component.hpp"

#include <algorithm>

namespace bdg::genie {

/// @brief A box aligned with the world axes. Its lower bounds are inside and
///        its upper ones outside, with `slice_cut::kSlack` to spare; a box
///        with no extent along an axis contains nothing.
struct cull_box {
  vec3 min;
  vec3 max;

  static bool within(float lo, float hi, float value) {
    return value >= lo - slice_cut::kSlack && value < hi - slice_cut::kSlack;
  }
  bool contains(const vec3& p) const {
    return within(min.x, max.x, p.x) && within(min.y, max.y, p.y) && within(min.z, max.z, p.z);
  }
};

/// @brief How far a volume's effect has faded in. Runtime only: written by
///        `cull_volume_fader`, never saved, replicated or cloned.
struct cull_fade {
  bool seen = false;             ///< False until the first tick: the volume then takes its final weight.
  float weight = 0.0f;           ///< 0 (no effect) to 1.
  float once_time = -1.0f;       ///< `set_enabled()`'s fade time for one change; negative: none.
  bool once_enabled = false;     ///< The change `once_time` is for.
};

/// @brief A box that hides what is inside it, or outside it, while enabled.
///        Affects drawing and picking in game views only.
class cull_volume_component : public component {
 public:
  explicit cull_volume_component(bison::dynamic&& base) : component(std::move(base)) {}
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<cull_volume_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  bool enabled() const { return cached_field_or<bool>(*this, enabled_field_, bison::key_t{"enabled"}, true); }
  /// @brief Whether `"mode"` is `"Include"`: hides what is outside.
  bool includes() const {
    return cached_field_or<bison::key_t>(*this, mode_field_, bison::key_t{"mode"}, bison::key_t{"Exclude"}).id ==
        bison::key_t{"Include"}.id;
  }
  /// @brief Whether `"scope"` is `"Layer"`: affects only its own layer.
  bool layer_only() const {
    return cached_field_or<bison::key_t>(*this, scope_field_, bison::key_t{"scope"}, bison::key_t{"Scene"}).id ==
        bison::key_t{"Layer"}.id;
  }
  float fade_time() const {
    return std::max(cached_field_or<float>(*this, fade_field_, bison::key_t{"fade_time"}, 0.25f), 0.0f);
  }
  vec3 size() const;
  vec3 offset() const;

  /// @brief The box in world units: centred on the object in x and y, standing
  ///        on it in z. Rotation and scale have no effect. Around the origin
  ///        when the component is on no object.
  cull_box box() const;

  /// @brief Whether the volume is meant to have an effect: enabled, on an
  ///        object that is visible in its tree.
  bool in_effect() const;

  /// @brief The weight to draw with: the faded one, or the final one while
  ///        the fader has not seen the volume yet.
  float weight() const { return fade_.seen ? fade_.weight : in_effect() ? 1.0f : 0.0f; }

  /// @brief Writes `"enabled"`. @p fade_time of 0 or more replaces
  ///        `"fade_time"` for this change only.
  void set_enabled(bool enabled, float fade_time = -1.0f);

  cull_fade& fade() { return fade_; }
  const cull_fade& fade() const { return fade_; }

 private:
  cull_fade fade_;
  mutable bison::field* enabled_field_ = nullptr;
  mutable bison::field* mode_field_ = nullptr;
  mutable bison::field* scope_field_ = nullptr;
  mutable bison::field* fade_field_ = nullptr;
  mutable bison::field* size_field_ = nullptr;
  mutable bison::field* offset_field_ = nullptr;
};

/// @brief Changes how volumes treat its object and all its descendants: as
///        one thing at the object's position, or not at all.
class cull_target_component : public component {
 public:
  explicit cull_target_component(bison::dynamic&& base) : component(std::move(base)) {}
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<cull_target_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief Whether `"response"` is `"Ignore"`: volumes never hide it.
  bool ignores() const {
    return cached_field_or<bison::key_t>(
               *this, response_field_, bison::key_t{"response"}, bison::key_t{"Together"})
               .id == bison::key_t{"Ignore"}.id;
  }

 private:
  mutable bison::field* response_field_ = nullptr;
};

/// @brief Registers `"CullVolumeComponent"` and `"CullTargetComponent"`; safe
///        to call more than once.
void register_cull_volume_components();

} // namespace bdg::genie
