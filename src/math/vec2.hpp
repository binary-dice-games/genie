// MIT License © 2026 Binary Dice Games
/**
 * @file vec2.hpp
 * @brief 2D vector type used throughout genie's math/scene layers.
 */
#pragma once

#include <cmath>
#include <cstddef>

#include "src/math/simd_config.hpp"

namespace bdg::genie {

/**
 * @brief A 2D vector (or point), stored as two `float` components.
 */
struct vec2 {
  float x = 0.0f;
  float y = 0.0f;

  friend vec2 operator+(const vec2& a, const vec2& b) {
    return {a.x + b.x, a.y + b.y};
  }

  friend vec2 operator-(const vec2& a, const vec2& b) {
    return {a.x - b.x, a.y - b.y};
  }

  friend vec2 operator-(const vec2& a) { return {-a.x, -a.y}; }

  friend vec2 operator*(const vec2& a, const vec2& b) {
    return {a.x * b.x, a.y * b.y};
  }

  friend vec2 operator*(const vec2& a, float s) { return {a.x * s, a.y * s}; }

  friend vec2 operator*(float s, const vec2& a) { return a * s; }

  friend vec2 operator/(const vec2& a, const vec2& b) {
    return {a.x / b.x, a.y / b.y};
  }

  friend vec2 operator/(const vec2& a, float s) { return {a.x / s, a.y / s}; }

  vec2& operator+=(const vec2& o) {
    x += o.x;
    y += o.y;
    return *this;
  }

  vec2& operator-=(const vec2& o) {
    x -= o.x;
    y -= o.y;
    return *this;
  }

  vec2& operator*=(float s) {
    x *= s;
    y *= s;
    return *this;
  }

  vec2& operator/=(float s) {
    x /= s;
    y /= s;
    return *this;
  }

  friend bool operator==(const vec2& a, const vec2& b) {
    return a.x == b.x && a.y == b.y;
  }

  friend bool operator!=(const vec2& a, const vec2& b) { return !(a == b); }

  /// @brief Dot product.
  float dot(const vec2& o) const { return x * o.x + y * o.y; }

  /// @brief Euclidean length (magnitude) of the vector.
  float length() const { return std::sqrt(dot(*this)); }

  /// @brief Unit-length copy of this vector. Undefined for a zero vector.
  vec2 normalized() const {
    float len = length();
    return {x / len, y / len};
  }
};

// ── Batch operations ────────────────────────────────────────────────────
//
// The common case for these is a large, contiguous list of vertices/
// particles/steering directions rather than a single vec2, so — unlike
// the member functions above, which stay scalar — these process two
// `vec2` (4 floats) per SSE2 register where available, falling back to a
// plain scalar loop everywhere else (see simd_config.hpp).

/// @brief `out[i] = a[i] + b[i]` for `i` in `[0, count)`.
inline void add_batch(const vec2* a, const vec2* b, vec2* out,
                       std::size_t count) {
#if defined(GENIE_MATH_SSE2)
  std::size_t i = 0;
  for (; i + 2 <= count; i += 2) {
    __m128 va = _mm_loadu_ps(reinterpret_cast<const float*>(a + i));
    __m128 vb = _mm_loadu_ps(reinterpret_cast<const float*>(b + i));
    _mm_storeu_ps(reinterpret_cast<float*>(out + i), _mm_add_ps(va, vb));
  }
  for (; i < count; ++i) out[i] = a[i] + b[i];
#else
  for (std::size_t i = 0; i < count; ++i) out[i] = a[i] + b[i];
#endif
}

/// @brief `out[i] = a[i] - b[i]` for `i` in `[0, count)`.
inline void sub_batch(const vec2* a, const vec2* b, vec2* out,
                       std::size_t count) {
#if defined(GENIE_MATH_SSE2)
  std::size_t i = 0;
  for (; i + 2 <= count; i += 2) {
    __m128 va = _mm_loadu_ps(reinterpret_cast<const float*>(a + i));
    __m128 vb = _mm_loadu_ps(reinterpret_cast<const float*>(b + i));
    _mm_storeu_ps(reinterpret_cast<float*>(out + i), _mm_sub_ps(va, vb));
  }
  for (; i < count; ++i) out[i] = a[i] - b[i];
#else
  for (std::size_t i = 0; i < count; ++i) out[i] = a[i] - b[i];
#endif
}

/// @brief `out[i] = in[i] * scalar` for `i` in `[0, count)`.
inline void scale_batch(const vec2* in, float scalar, vec2* out,
                         std::size_t count) {
#if defined(GENIE_MATH_SSE2)
  __m128 s = _mm_set1_ps(scalar);
  std::size_t i = 0;
  for (; i + 2 <= count; i += 2) {
    __m128 p = _mm_loadu_ps(reinterpret_cast<const float*>(in + i));
    _mm_storeu_ps(reinterpret_cast<float*>(out + i), _mm_mul_ps(p, s));
  }
  for (; i < count; ++i) out[i] = in[i] * scalar;
#else
  for (std::size_t i = 0; i < count; ++i) out[i] = in[i] * scalar;
#endif
}

/// @brief `out[i] = a[i].dot(b[i])` for `i` in `[0, count)`.
inline void dot_batch(const vec2* a, const vec2* b, float* out,
                       std::size_t count) {
#if defined(GENIE_MATH_SSE2)
  std::size_t i = 0;
  for (; i + 2 <= count; i += 2) {
    __m128 va = _mm_loadu_ps(reinterpret_cast<const float*>(a + i));
    __m128 vb = _mm_loadu_ps(reinterpret_cast<const float*>(b + i));
    __m128 m = _mm_mul_ps(va, vb); // (ax0*bx0, ay0*by0, ax1*bx1, ay1*by1)
    // Swap each point's two products next to each other, then add, so
    // both lanes of each point end up holding that point's full dot
    // product (a horizontal add SSE2 has no direct instruction for).
    __m128 swapped = _mm_shuffle_ps(m, m, _MM_SHUFFLE(2, 3, 0, 1));
    __m128 sums = _mm_add_ps(m, swapped); // (d0, d0, d1, d1)
    out[i] = _mm_cvtss_f32(sums);
    out[i + 1] =
        _mm_cvtss_f32(_mm_shuffle_ps(sums, sums, _MM_SHUFFLE(2, 2, 2, 2)));
  }
  for (; i < count; ++i) out[i] = a[i].dot(b[i]);
#else
  for (std::size_t i = 0; i < count; ++i) out[i] = a[i].dot(b[i]);
#endif
}

/// @brief `out[i] = in[i].length()` for `i` in `[0, count)`.
inline void length_batch(const vec2* in, float* out, std::size_t count) {
#if defined(GENIE_MATH_SSE2)
  std::size_t i = 0;
  for (; i + 2 <= count; i += 2) {
    __m128 p = _mm_loadu_ps(reinterpret_cast<const float*>(in + i));
    __m128 m = _mm_mul_ps(p, p);
    __m128 swapped = _mm_shuffle_ps(m, m, _MM_SHUFFLE(2, 3, 0, 1));
    __m128 len_sq = _mm_add_ps(m, swapped);  // (l0^2, l0^2, l1^2, l1^2)
    __m128 lens = _mm_sqrt_ps(len_sq);       // (l0, l0, l1, l1)
    out[i] = _mm_cvtss_f32(lens);
    out[i + 1] =
        _mm_cvtss_f32(_mm_shuffle_ps(lens, lens, _MM_SHUFFLE(2, 2, 2, 2)));
  }
  for (; i < count; ++i) out[i] = in[i].length();
#else
  for (std::size_t i = 0; i < count; ++i) out[i] = in[i].length();
#endif
}

/// @brief `out[i] = in[i].normalized()` for `i` in `[0, count)`.
inline void normalize_batch(const vec2* in, vec2* out, std::size_t count) {
#if defined(GENIE_MATH_SSE2)
  std::size_t i = 0;
  for (; i + 2 <= count; i += 2) {
    __m128 p = _mm_loadu_ps(reinterpret_cast<const float*>(in + i));
    __m128 m = _mm_mul_ps(p, p);
    __m128 swapped = _mm_shuffle_ps(m, m, _MM_SHUFFLE(2, 3, 0, 1));
    __m128 len_sq = _mm_add_ps(m, swapped);
    __m128 lens = _mm_sqrt_ps(len_sq); // (l0, l0, l1, l1) — matches p's layout
    _mm_storeu_ps(reinterpret_cast<float*>(out + i), _mm_div_ps(p, lens));
  }
  for (; i < count; ++i) out[i] = in[i].normalized();
#else
  for (std::size_t i = 0; i < count; ++i) out[i] = in[i].normalized();
#endif
}

} // namespace bdg::genie
