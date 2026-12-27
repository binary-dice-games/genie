// MIT License © 2026 Binary Dice Games
/**
 * @file transform2d.hpp
 * @brief 2D affine transform (translation, rotation, non-uniform scale,
 *        shear), stored as a 3x2 matrix.
 */
#pragma once

#include <cmath>
#include <cstddef>

#include "src/math/rect.hpp"
#include "src/math/vec2.hpp"

namespace bdg::genie {

/**
 * @brief A 2D affine transform, stored as a 3x2 matrix:
 *
 * ```
 * | m00 m01 tx |
 * | m10 m11 ty |
 * ```
 *
 * Points are transformed as `x' = m00*x + m01*y + tx`,
 * `y' = m10*x + m11*y + ty`.
 */
struct transform2d {
  float m00 = 1.0f;
  float m01 = 0.0f;
  float m10 = 0.0f;
  float m11 = 1.0f;
  float tx = 0.0f;
  float ty = 0.0f;

  /// @brief Builds a transform from translation, rotation (radians), and
  /// a (possibly non-uniform) scale.
  static transform2d from_trs(vec2 translation, float rotation_radians,
                               vec2 scale) {
    float c = std::cos(rotation_radians);
    float s = std::sin(rotation_radians);
    transform2d t;
    t.m00 = c * scale.x;
    t.m01 = -s * scale.y;
    t.m10 = s * scale.x;
    t.m11 = c * scale.y;
    t.tx = translation.x;
    t.ty = translation.y;
    return t;
  }

  /// @brief Builds a child's world transform from its parent's world
  /// transform and its own local transform (`parent * local`).
  static transform2d compose(const transform2d& parent,
                              const transform2d& local) {
    transform2d result;
    result.m00 = parent.m00 * local.m00 + parent.m01 * local.m10;
    result.m01 = parent.m00 * local.m01 + parent.m01 * local.m11;
    result.m10 = parent.m10 * local.m00 + parent.m11 * local.m10;
    result.m11 = parent.m10 * local.m01 + parent.m11 * local.m11;
    result.tx = parent.m00 * local.tx + parent.m01 * local.ty + parent.tx;
    result.ty = parent.m10 * local.tx + parent.m11 * local.ty + parent.ty;
    return result;
  }

  /// @brief Transforms a point (translation included).
  vec2 apply(vec2 point) const {
    return {m00 * point.x + m01 * point.y + tx,
            m10 * point.x + m11 * point.y + ty};
  }

  /// @brief Transforms a direction (translation ignored).
  vec2 apply_vector(vec2 dir) const {
    return {m00 * dir.x + m01 * dir.y, m10 * dir.x + m11 * dir.y};
  }

  /// @brief The world-space AABB of `r` transformed by this transform
  /// (rotation-aware: transforms `r`'s center and half-extent rather than
  /// naively re-wrapping the transformed min/max corners, which would be
  /// wrong under rotation).
  rect transform_rect(const rect& r) const {
    vec2 center = (r.min + r.max) * 0.5f;
    vec2 half = (r.max - r.min) * 0.5f;
    vec2 new_center = apply(center);
    vec2 new_half = {std::abs(m00) * half.x + std::abs(m01) * half.y,
                      std::abs(m10) * half.x + std::abs(m11) * half.y};
    return {new_center - new_half, new_center + new_half};
  }

  /// @brief The inverse transform. The identity if the linear part is
  /// singular (zero determinant).
  transform2d inverse() const {
    float det = m00 * m11 - m01 * m10;
    transform2d result;
    if (det < 1e-12f && det > -1e-12f)
      return result;
    float inv_det = 1.0f / det;

    result.m00 = m11 * inv_det;
    result.m01 = -m01 * inv_det;
    result.m10 = -m10 * inv_det;
    result.m11 = m00 * inv_det;
    result.tx = -(result.m00 * tx + result.m01 * ty);
    result.ty = -(result.m10 * tx + result.m11 * ty);
    return result;
  }

};

} // namespace bdg::genie
