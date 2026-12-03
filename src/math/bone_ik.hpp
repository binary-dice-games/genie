// MIT License © 2026 Binary Dice Games
/**
 * @file bone_ik.hpp
 * @brief Pure solvers for the editor's bone tool
 *        (spec/37_animation_system/DESIGN.md section 8).
 */
#pragma once

#include "src/math/vec2.hpp"

#include <algorithm>
#include <cmath>
#include <optional>

namespace bdg::genie {

inline constexpr float kBoneEpsilon = 1e-4f;

/**
 * @brief The rotation that makes a bone point at a target.
 *
 * All vectors are in the rotating object's parent space.
 * @param origin    The rotating object's position (the joint turned about).
 * @param scale     Its local scale.
 * @param tip_local The point aimed (a child's position) in its local space.
 * @param target    Where that point should point to.
 * @param previous  Its current rotation; the result is the equivalent angle
 *                  nearest to it, so a drag never jumps by a full turn.
 * @return nullopt for a zero-length bone or a target on the joint.
 */
inline std::optional<float> bone_aim(vec2 origin, vec2 scale, vec2 tip_local, vec2 target, float previous) {
  const vec2 bone{scale.x * tip_local.x, scale.y * tip_local.y};
  const vec2 aim = target - origin;
  if (bone.length() < kBoneEpsilon || aim.length() < kBoneEpsilon)
    return std::nullopt;
  const float wanted = std::atan2(aim.y, aim.x) - std::atan2(bone.y, bone.x);
  constexpr float kTurn = 6.28318530717958647692f;
  return previous + std::remainder(wanted - previous, kTurn);
}

/**
 * @brief Two-bone IK: where the middle joint of the chain @p root -> @p joint
 *        -> @p tip goes so the tip reaches @p target, keeping both lengths
 *        and the side the chain bends to. An unreachable target stretches (or
 *        folds) the chain toward it.
 * @return nullopt if either bone has no length or the target is on the root.
 */
inline std::optional<vec2> ik_joint(vec2 root, vec2 joint, vec2 tip, vec2 target) {
  const float upper = (joint - root).length();
  const float lower = (tip - joint).length();
  const vec2 to_target = target - root;
  const float distance = to_target.length();
  if (upper < kBoneEpsilon || lower < kBoneEpsilon || distance < kBoneEpsilon)
    return std::nullopt;
  const float reach = std::clamp(distance, std::abs(upper - lower), upper + lower);
  const float cos_angle =
      std::clamp((upper * upper + reach * reach - lower * lower) / (2.0f * upper * std::max(reach, kBoneEpsilon)),
          -1.0f, 1.0f);
  const vec2 a = joint - root;
  const vec2 b = tip - root;
  const float side = b.x * a.y - b.y * a.x < 0.0f ? -1.0f : 1.0f;
  const float angle = std::atan2(to_target.y, to_target.x) + side * std::acos(cos_angle);
  return root + vec2{std::cos(angle) * upper, std::sin(angle) * upper};
}

} // namespace bdg::genie
