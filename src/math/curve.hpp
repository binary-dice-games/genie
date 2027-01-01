// MIT License © 2026 Binary Dice Games
/**
 * @file curve.hpp
 * @brief Keyframed value-over-time curves for gameplay parameters that
 *        change over an object's lifetime (e.g. a particle's tint or
 *        sprite frame over its life) -- genie's first curve/keyframe
 *        primitive; none existed anywhere in genie/bison before this.
 */
#pragma once

#include "src/math/color.hpp"
#include "src/math/vec2.hpp"

#include <algorithm>
#include <span>

namespace bdg::genie {

/// @brief How a curve interpolates between keyframes. Fixed per curve
///        instance (per bison field), not per keyframe -- no particle
///        system use case needs mixed segments within one curve, and this
///        keeps keyframe storage a plain flat `(time, value)` list, simplest
///        to author and drag in a future curve-editor widget.
enum class curve_interpolation { linear, step };

/**
 * @brief Non-owning, read-only view over a time-sorted keyframe list
 * (`(time, value)` pairs, packed as `vec2` -- `x` = seconds since spawn,
 * `y` = value), evaluating a value at an arbitrary time.
 *
 * Keyframes are expected sorted ascending by time (`x`); `evaluate()` does
 * not sort or validate this. Extrapolation is clamped: a time before the
 * first keyframe returns the first keyframe's value, a time after the last
 * returns the last keyframe's value. An empty span evaluates to `0`.
 */
class float_curve {
 public:
  float_curve(std::span<const vec2> keys, curve_interpolation interp) : keys_(keys), interp_(interp) {}

  bool empty() const { return keys_.empty(); }

  /// @brief `evaluate()`, or 1 without keyframes: for a curve that multiplies.
  float evaluate_or_identity(float t) const { return keys_.empty() ? 1.0f : evaluate(t); }

  float evaluate(float t) const {
    if (keys_.empty())
      return 0.0f;
    if (t <= keys_.front().x)
      return keys_.front().y;
    if (t >= keys_.back().x)
      return keys_.back().y;

    // First keyframe whose time is > t -- keys_[i-1] and keys_[i] bracket t
    // (guaranteed to exist: the two early-outs above already handled t
    // outside [front, back]).
    auto it =
        std::upper_bound(keys_.begin(), keys_.end(), t, [](float value, const vec2& k) { return value < k.x; });
    const vec2& hi = *it;
    const vec2& lo = *(it - 1);

    if (interp_ == curve_interpolation::step)
      return lo.y;

    float span = hi.x - lo.x;
    float f = span > 0.0f ? (t - lo.x) / span : 0.0f;
    return lo.y + (hi.y - lo.y) * f;
  }

 private:
  std::span<const vec2> keys_;
  curve_interpolation interp_;
};

/// @brief One `(time, r, g, b, a)` color keyframe -- satisfies
///        `field_array_view.hpp`'s `float_packed_type` concept (5 floats,
///        standard layout), so `field_array_view<color_curve_key>`/
///        `as_array<color_curve_key>()` work with zero template changes
///        (see `field_array_view.hpp`'s `color_curve_array_view` alias).
struct color_curve_key {
  float time = 0.0f;
  float r = 0.0f;
  float g = 0.0f;
  float b = 0.0f;
  float a = 0.0f;
};

/**
 * @brief `float_curve`'s color counterpart: a non-owning view over a
 * time-sorted `color_curve_key` list, evaluating a `color4` at an
 * arbitrary time.
 *
 * Unlike `float_curve`, an empty span evaluates to **identity**
 * (`{1,1,1,1}`, a no-op multiplier), not `{0,0,0,0}` -- callers multiply a
 * particle's base tint by this curve's value, so an unauthored curve must
 * not blacken every particle (see
 * `particle_emitter_component::"tint_curve"`'s field doc comment).
 */
class color4_curve {
 public:
  color4_curve(std::span<const color_curve_key> keys, curve_interpolation interp) : keys_(keys), interp_(interp) {}

  color4 evaluate_or_identity(float t) const {
    if (keys_.empty())
      return {1.0f, 1.0f, 1.0f, 1.0f};
    if (t <= keys_.front().time)
      return to_color(keys_.front());
    if (t >= keys_.back().time)
      return to_color(keys_.back());

    auto it = std::upper_bound(keys_.begin(), keys_.end(), t,
        [](float value, const color_curve_key& k) { return value < k.time; });
    const color_curve_key& hi = *it;
    const color_curve_key& lo = *(it - 1);

    if (interp_ == curve_interpolation::step)
      return to_color(lo);

    float span = hi.time - lo.time;
    float f = span > 0.0f ? (t - lo.time) / span : 0.0f;
    color4 a = to_color(lo);
    color4 b = to_color(hi);
    return a + (b - a) * f;
  }

 private:
  static color4 to_color(const color_curve_key& k) { return {k.r, k.g, k.b, k.a}; }

  std::span<const color_curve_key> keys_;
  curve_interpolation interp_;
};

} // namespace bdg::genie
