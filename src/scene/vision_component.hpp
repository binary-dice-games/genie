// MIT License © 2026 Binary Dice Games
/**
 * @file vision_component.hpp
 * @brief genie::vision_component and genie::sight_target_component
 *        (spec/52_visibility/DESIGN.md sections 3.1 and 3.4), registered as
 *        "VisionComponent" and "SightTargetComponent".
 */
#pragma once

#include "src/math/vec2.hpp"
#include "src/scene/component.hpp"

#include <algorithm>
#include <cstdint>

namespace bdg::genie {

/// @brief An eye: sees along the ground from its object's floor point,
///        looking along the object's local up, until an occluder, its range
///        or its field of view stops it.
class vision_component : public component {
 public:
  explicit vision_component(bison::dynamic&& base) : component(std::move(base)) {}
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<vision_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  bool enabled() const { return cached_field_or<bool>(*this, enabled_field_, bison::key_t{"enabled"}, true); }
  float range() const { return std::max(cached_field_or<float>(*this, range_field_, bison::key_t{"range"}, 400.0f), 0.0f); }
  float fov() const { return std::clamp(cached_field_or<float>(*this, fov_field_, bison::key_t{"fov"}, 360.0f), 0.0f, 360.0f); }
  float near_radius() const {
    return std::max(cached_field_or<float>(*this, near_field_, bison::key_t{"near_radius"}, 0.0f), 0.0f);
  }
  float softness() const {
    return std::max(cached_field_or<float>(*this, softness_field_, bison::key_t{"softness"}, 0.0f), 0.0f);
  }
  uint32_t occlusion_mask() const {
    return static_cast<uint32_t>(cached_field_or<int32_t>(*this, mask_field_, bison::key_t{"occlusion_mask"}, 1));
  }
  uint32_t channel() const {
    return static_cast<uint32_t>(cached_field_or<int32_t>(*this, channel_field_, bison::key_t{"channel"}, 1));
  }
  bool requires_light() const {
    return cached_field_or<bool>(*this, requires_light_field_, bison::key_t{"requires_light"}, false);
  }
  float light_threshold() const {
    return cached_field_or<float>(*this, threshold_field_, bison::key_t{"light_threshold"}, 0.1f);
  }

 private:
  mutable bison::field_cache enabled_field_;
  mutable bison::field_cache range_field_;
  mutable bison::field_cache fov_field_;
  mutable bison::field_cache near_field_;
  mutable bison::field_cache softness_field_;
  mutable bison::field_cache mask_field_;
  mutable bison::field_cache channel_field_;
  mutable bison::field_cache requires_light_field_;
  mutable bison::field_cache threshold_field_;
};

/// @brief What `vision_manager` knows about a tracked object. Runtime only.
struct sight_state {
  bool evaluated = false; ///< False until the first tick: the object is drawn.
  bool visible = false;   ///< Seen, or lost less than `grace_time` ago.
  float visibility = 0.0f;
  float alpha = 1.0f;     ///< Draw fade of `"hide_when_unseen"`.
  float since_seen = 0.0f;
  bool ever_seen = false;
  double last_seen_time = -1.0;
  vec2 last_seen_position{};
};

/// @brief Tracks whether its object is seen, sends the became-visible and
///        became-hidden callbacks and can hide the object while unseen.
class sight_target_component : public component {
 public:
  explicit sight_target_component(bison::dynamic&& base) : component(std::move(base)) {}
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<sight_target_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  uint32_t channel() const {
    return static_cast<uint32_t>(cached_field_or<int32_t>(*this, channel_field_, bison::key_t{"channel"}, 1));
  }
  bool hide_when_unseen() const {
    return cached_field_or<bool>(*this, hide_field_, bison::key_t{"hide_when_unseen"}, false);
  }
  float fade_time() const {
    return std::max(cached_field_or<float>(*this, fade_field_, bison::key_t{"fade_time"}, 0.15f), 0.0f);
  }
  float grace_time() const {
    return std::max(cached_field_or<float>(*this, grace_field_, bison::key_t{"grace_time"}, 0.1f), 0.0f);
  }
  /// @brief The fraction of the samples that must be seen; 0: any one of them.
  float visible_threshold() const {
    return std::clamp(cached_field_or<float>(*this, seen_field_, bison::key_t{"visible_threshold"}, 0.0f), 0.0f, 1.0f);
  }

  sight_state& state() { return state_; }
  const sight_state& state() const { return state_; }

 private:
  sight_state state_;
  mutable bison::field_cache channel_field_;
  mutable bison::field_cache hide_field_;
  mutable bison::field_cache fade_field_;
  mutable bison::field_cache grace_field_;
  mutable bison::field_cache seen_field_;
};

class object;

/// @brief How opaque sight tracking leaves @p obj: the lowest `alpha` of the
///        `"hide_when_unseen"` targets on it and its ancestors, 1 when none
///        (0: not drawn, not clickable).
float sight_alpha(const object& obj);

/// @brief Registers `"VisionComponent"` and `"SightTargetComponent"`; safe to
///        call more than once.
void register_vision_components();

} // namespace bdg::genie
