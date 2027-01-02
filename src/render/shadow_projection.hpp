// MIT License © 2026 Binary Dice Games
/**
 * @file shadow_projection.hpp
 * @brief Pure shadow geometry for spec/33_2d_shadows/DESIGN.md section 3:
 *        projecting an upright sprite card from a light onto the floor plane
 *        or onto another sprite's card plane. No GPU or scene dependency.
 *
 * Conventions: world +y is down the screen; height `z` is drawn as screen-up,
 * so a point at ground `(x, y)` and height `z` appears at `(x, y - z)`.
 */
#pragma once

#include "src/math/rect.hpp"
#include "src/math/vec2.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace bdg::genie::shadow {

/// @brief The light as the shadow math sees it.
struct light_desc {
  bool directional = false;
  vec2 position{};         ///< Point: world position of the light.
  float height = 40.0f;    ///< Point: height above the floor (pose depth).
  vec2 travel{0.0f, 1.0f}; ///< Directional: unit horizontal direction the light travels.
  float elevation = 0.0f;  ///< Directional: radians above the floor (0 horizontal).
  float max_length = 128.0f; ///< Cap on shadow travel, world units.
  float range = 0.0f;      ///< Point: casters/shadow fade-out radius, 0 = unlimited.
};

/// @brief One texel of a caster card, as lateral offset `u` and height `z`.
struct card_point {
  vec2 pos{};      ///< Screen/world position the shadow point is drawn at.
  float alpha = 1; ///< Fade factor in [0, 1] (length cap and range).
  bool valid = false;
};

/// @brief Smallest elevation used, so `cot` stays finite (1 degree).
inline constexpr float kMinElevation = 0.017453292f;

inline float smoothstep(float a, float b, float x) {
  float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}

/// @brief Limits a shadow travel to @p max_len without collapsing the rows of
///        a tall card onto one line: identity up to half of @p max_len, then a
///        smooth, strictly increasing approach to @p max_len.
inline float soft_cap(float travel, float max_len) {
  const float knee = 0.5f * max_len;
  if (travel <= knee)
    return travel;
  return knee + knee * (1.0f - std::exp(-(travel - knee) / knee));
}

/// @brief The horizontal unit direction `a` along which the caster's shadow
///        travels: from the light to @p base (Point; `{0, 1}` when the light is
///        directly above), or the light's travel direction (Directional).
inline vec2 light_facing_axis(const light_desc& light, vec2 base) {
  if (light.directional)
    return light.travel;
  vec2 d = base - light.position;
  float len = d.length();
  if (len < 1e-4f)
    return {0.0f, 1.0f};
  return d / len;
}

/// @brief Opacity of a shadow thrown along @p a. The card stays on its base
///        line (@p axis, a unit ground direction: the sprite's base edge, or a
///        wall's), so a light shining along it would flatten the shadow to a
///        line; it fades out instead.
inline float parallel_fade(vec2 a, vec2 axis = {1.0f, 0.0f}) {
  return smoothstep(0.05f, 0.4f, std::fabs(a.y * axis.x - a.x * axis.y));
}

/// @brief The line a building's picture stands on for one light
///        (spec/75_buildings DESIGN 4.7): across the whole width of a footprint
///        as the light sees it, halfway between its near and its far edge. It is
///        bent where a corner of the footprint is, hardly leaves the footprint and
///        never jumps as the light turns.
class footprint_line {
 public:
  /// @param corners  Of a rectangle on the ground, in any order.
  /// @param a        Unit direction the shadow travels.
  footprint_line(std::array<vec2, 4> corners, vec2 a) : a_(a), side_(a.y < 0.0f ? vec2{-a.y, a.x} : vec2{a.y, -a.x}) {
    std::sort(corners.begin(), corners.end(), [&](vec2 l, vec2 r) { return l.dot(side_) < r.dot(side_); });
    std::array<float, 4> along{};
    for (size_t i = 0; i < 4; ++i) {
      across_[i] = corners[i].dot(side_);
      along[i] = corners[i].dot(a);
    }
    // Halfway between corner @p i and the edge from @p end to @p other.
    const auto middle = [&](size_t i, size_t end, size_t other) {
      const float length = across_[other] - across_[end];
      const float share = std::fabs(length) > 1e-6f ? (across_[i] - across_[end]) / length : 0.0f;
      return 0.5f * (along[i] + along[end] + (along[other] - along[end]) * share);
    };
    along_[1] = middle(1, 0, 2);
    along_[2] = middle(2, 3, 1);
    // A light along an edge sees two corners at the end: then it is halfway
    // too. It bends toward a lone corner slowly, for that is a spike in the
    // shadow of a wide roof.
    const float band = std::max(0.5f * (across_[3] - across_[0]), 1e-6f);
    along_[0] = along_[1] + (along[0] - along_[1]) * std::min((across_[1] - across_[0]) / band, 1.0f);
    along_[3] = along_[2] + (along[3] - along_[2]) * std::min((across_[3] - across_[2]) / band, 1.0f);
  }

  /// @brief The line's point at @p share of its width, from the one on the left
  ///        of the view. Beyond its ends it goes on square to the light.
  vec2 at(float share) const {
    const float u = across_[0] + (across_[3] - across_[0]) * share;
    size_t i = 0;
    while (i < 2 && u > across_[i + 1])
      ++i;
    const float length = across_[i + 1] - across_[i];
    const float t = length > 1e-6f ? std::clamp((u - across_[i]) / length, 0.0f, 1.0f) : 0.0f;
    return side_ * u + a_ * (along_[i] + (along_[i + 1] - along_[i]) * t);
  }

  /// @brief The shares where it bends, 0 <= first <= second <= 1.
  std::array<float, 2> bends() const {
    const float width = std::max(across_[3] - across_[0], 1e-6f);
    return {(across_[1] - across_[0]) / width, (across_[2] - across_[0]) / width};
  }

 private:
  vec2 a_, side_;
  std::array<float, 4> across_{}, along_{};
};

/// @brief Effective light height for a Point light (at least 1).
inline float point_height(const light_desc& light) { return std::max(light.height, 1.0f); }

/// @brief Number of strips a caster card of height @p card_height is cut into
///        so the projective warp is visually exact (DESIGN 3.2). A Directional
///        ground projection is affine: one strip.
inline int strip_count(const light_desc& light, float card_height, bool to_ground) {
  if (light.directional && to_ground)
    return 1;
  float ratio = light.directional ? 0.5f : std::clamp(card_height / point_height(light), 0.0f, 1.0f);
  return std::clamp(static_cast<int>(std::ceil(4.0f + 12.0f * ratio)), 4, 16);
}

/// @brief Projects the card texel `(u, z)` of a caster standing at @p base onto
///        the floor (z = 0). `valid` is false when the texel is above the
///        point light's cut-off height. @p u is measured along @p axis.
/// @param card  False for the face of a solid, which a light along @p axis does
///        not flatten: the other faces fill its shadow.
inline card_point project_to_ground(
    const light_desc& light, vec2 base, float u, float z, vec2 axis = {1.0f, 0.0f}, bool card = true) {
  card_point out;
  vec2 a = light_facing_axis(light, base);
  // The card is not turned toward the light: its base is the sprite's base.
  vec2 foot = base + axis * u;
  z = std::max(z, 0.0f);
  float max_len = std::max(light.max_length, 1e-3f);
  if (light.directional) {
    float e = std::clamp(light.elevation, kMinElevation, 1.5707964f);
    float cot = std::cos(e) / std::sin(e);
    float travel = z * cot;
    float shown = soft_cap(travel, max_len);
    out.pos = foot + a * shown;
    out.alpha = (card ? parallel_fade(a, axis) : 1.0f) * (1.0f - smoothstep(0.75f, 1.0f, shown / max_len));
    out.valid = true;
    return out;
  }
  // Point light: the card is sheared along `a` by `z * dist / Lz`, the shadow
  // a distant light of that elevation would throw. The exact perspective
  // (`Lz / (Lz - z)`) blows up for tall sprites near a low light and smears
  // the silhouette; the shear keeps it recognisable and finite.
  float lz = point_height(light);
  float dist = (base - light.position).length();
  float travel = z * dist / lz;
  float shown = soft_cap(travel, max_len);
  out.pos = foot + a * shown;
  out.alpha = (card ? parallel_fade(a, axis) : 1.0f) * (1.0f - smoothstep(0.75f, 1.0f, shown / max_len));
  if (light.range > 0.0f)
    out.alpha *= 1.0f - smoothstep(0.8f, 1.0f, (out.pos - light.position).length() / light.range);
  out.valid = true;
  return out;
}

/// @brief Projects the card texel `(u, z)` of a caster standing at @p base onto
///        the vertical, screen-aligned plane `y = plane_y` of a receiver, along
///        the same sheared rays as `project_to_ground()` so both shadows join.
///        The result's `pos` is `(x', z')` (a lateral position and a height on
///        that plane); the receiver draws it at screen `(x', plane_y - z')`.
///        `valid` is false when the plane is not ahead of the caster along the
///        shadow direction, or the light travels parallel to it.
inline card_point project_to_card_plane(
    const light_desc& light, vec2 base, float u, float z, float plane_y, vec2 axis = {1.0f, 0.0f}, bool card = true) {
  card_point out;
  vec2 a = light_facing_axis(light, base);
  if (std::fabs(a.y) < 1e-3f)
    return out;
  // `cot`: horizontal travel per unit of height.
  float cot;
  if (light.directional) {
    float e = std::clamp(light.elevation, kMinElevation, 1.5707964f);
    cot = std::cos(e) / std::sin(e);
  } else {
    cot = (base - light.position).length() / point_height(light);
  }
  const vec2 foot = base + axis * u;
  float travel = (plane_y - foot.y) / a.y;
  if (travel <= 0.0f || cot < 1e-4f)
    return out;
  float t = travel / std::max(light.max_length, 1e-3f);
  out.pos = {foot.x + a.x * travel, z - travel / cot};
  out.alpha = (card ? parallel_fade(a, axis) : 1.0f) * (1.0f - smoothstep(0.75f, 1.0f, t));
  out.valid = true;
  return out;
}

/// @brief World-space rect that can contain everything a caster of half width
///        @p half_width and height @p card_height at @p base shadows: its card
///        plus `max_length` of travel in every direction (a conservative cull
///        bound, DESIGN 7).
inline rect shadow_bounds(const light_desc& light, vec2 base, float half_width, float card_height) {
  float reach = half_width + std::max(light.max_length, 0.0f);
  return rect{{base.x - reach, base.y - card_height - reach}, {base.x + reach, base.y + reach}};
}

/// @brief Whether a Point light can shadow a caster at @p base (inside
///        `range`, widened by the caster's size); always true for Directional
///        lights and for `range == 0`.
inline bool in_reach(const light_desc& light, vec2 base, float caster_radius) {
  if (light.directional || light.range <= 0.0f)
    return true;
  return (base - light.position).length() <= light.range + caster_radius;
}

} // namespace bdg::genie::shadow
