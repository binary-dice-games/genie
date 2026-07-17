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
#include "src/math/simd_config.hpp"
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

  /// @brief Applies this transform to `count` points — the common case
  /// when transforming every vertex of a mesh by one world matrix. Two
  /// points (4 floats: x0,y0,x1,y1) fit in one SSE2 register, so on x86-64
  /// this processes points in pairs instead of one at a time; falls back
  /// to a scalar loop where SSE2 isn't available. `in` and `out` may be
  /// the same pointer (in-place); partial overlap is not supported.
  void apply_batch(const vec2* in, vec2* out, std::size_t count) const {
    apply_batch_impl(in, out, count, /*apply_translation=*/true);
  }

  /// @brief Same as `apply_batch`, but ignores translation (for
  /// direction/normal vectors rather than points).
  void apply_vector_batch(const vec2* in, vec2* out,
                           std::size_t count) const {
    apply_batch_impl(in, out, count, /*apply_translation=*/false);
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

  /// @brief `transform_rect` applied to `count` rects — used when
  /// rebuilding a layer's quad-tree, where every mesh cell's world AABB is
  /// recomputed from the same world matrix. Each rect's center and
  /// half-extent (4 floats total) fill one SSE2 register, so the matrix
  /// multiply-add is vectorized per rect the same way `apply_batch`
  /// vectorizes it per point pair; falls back to a scalar loop otherwise.
  void transform_rect_batch(const rect* in, rect* out,
                             std::size_t count) const {
#if defined(GENIE_MATH_SSE2)
    // Lanes 0,1 carry the center (needs translation); lanes 2,3 carry the
    // half-extent (needs the matrix's absolute value, no translation) —
    // both by construction below.
    __m128 row0 = _mm_setr_ps(m00, m10, std::abs(m00), std::abs(m10));
    __m128 row1 = _mm_setr_ps(m01, m11, std::abs(m01), std::abs(m11));
    __m128 trans = _mm_setr_ps(tx, ty, 0.0f, 0.0f);

    for (std::size_t i = 0; i < count; ++i) {
      vec2 center = (in[i].min + in[i].max) * 0.5f;
      vec2 half = (in[i].max - in[i].min) * 0.5f;
      __m128 p = _mm_setr_ps(center.x, center.y, half.x, half.y);
      __m128 xx = _mm_shuffle_ps(p, p, _MM_SHUFFLE(2, 2, 0, 0));
      __m128 yy = _mm_shuffle_ps(p, p, _MM_SHUFFLE(3, 3, 1, 1));
      __m128 result = _mm_add_ps(
          _mm_add_ps(_mm_mul_ps(xx, row0), _mm_mul_ps(yy, row1)), trans);
      alignas(16) float r_out[4];
      _mm_store_ps(r_out, result);
      out[i] = {{r_out[0] - r_out[2], r_out[1] - r_out[3]},
                {r_out[0] + r_out[2], r_out[1] + r_out[3]}};
    }
#else
    for (std::size_t i = 0; i < count; ++i) out[i] = transform_rect(in[i]);
#endif
  }

  /// @brief The inverse transform. Undefined if the linear part is
  /// singular (zero determinant).
  transform2d inverse() const {
    float det = m00 * m11 - m01 * m10;
    float inv_det = 1.0f / det;

    transform2d result;
    result.m00 = m11 * inv_det;
    result.m01 = -m01 * inv_det;
    result.m10 = -m10 * inv_det;
    result.m11 = m00 * inv_det;
    result.tx = -(result.m00 * tx + result.m01 * ty);
    result.ty = -(result.m10 * tx + result.m11 * ty);
    return result;
  }

 private:
  void apply_batch_impl(const vec2* in, vec2* out, std::size_t count,
                         bool apply_translation) const {
#if defined(GENIE_MATH_SSE2)
    // p holds two interleaved points (x0,y0,x1,y1) per load, matching
    // vec2's in-memory layout. xx/yy deinterleave each point's x and y
    // into their own lanes so the whole pair can be transformed with one
    // multiply-add per matrix row instead of two.
    __m128 row0 = _mm_setr_ps(m00, m10, m00, m10);
    __m128 row1 = _mm_setr_ps(m01, m11, m01, m11);
    __m128 trans = apply_translation ? _mm_setr_ps(tx, ty, tx, ty)
                                      : _mm_setzero_ps();

    std::size_t i = 0;
    for (; i + 2 <= count; i += 2) {
      __m128 p = _mm_loadu_ps(reinterpret_cast<const float*>(in + i));
      __m128 xx = _mm_shuffle_ps(p, p, _MM_SHUFFLE(2, 2, 0, 0));
      __m128 yy = _mm_shuffle_ps(p, p, _MM_SHUFFLE(3, 3, 1, 1));
      __m128 result = _mm_add_ps(
          _mm_add_ps(_mm_mul_ps(xx, row0), _mm_mul_ps(yy, row1)), trans);
      _mm_storeu_ps(reinterpret_cast<float*>(out + i), result);
    }
    for (; i < count; ++i) {
      out[i] = apply_translation ? apply(in[i]) : apply_vector(in[i]);
    }
#else
    for (std::size_t i = 0; i < count; ++i) {
      out[i] = apply_translation ? apply(in[i]) : apply_vector(in[i]);
    }
#endif
  }
};

} // namespace bdg::genie
