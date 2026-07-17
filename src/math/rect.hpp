// MIT License © 2026 Binary Dice Games
/**
 * @file rect.hpp
 * @brief Axis-aligned rectangle, used for AABBs and the quad-tree.
 */
#pragma once

#include <cmath>
#include <cstddef>

#include "src/math/simd_config.hpp"
#include "src/math/vec2.hpp"

namespace bdg::genie {

/**
 * @brief Result of a rect/segment intersection test (`rect::intersect_ray`).
 * `in_point`/`out_point` are only meaningful when `hit` is true.
 */
struct ray_hit {
  bool hit = false;
  vec2 in_point;
  vec2 out_point;
};

/**
 * @brief An axis-aligned rectangle, defined by its min and max corners.
 */
struct rect {
  vec2 min;
  vec2 max;

  /// @brief True if this rect and `o` overlap or touch (edges included).
  bool intersects(const rect& o) const {
    return min.x <= o.max.x && max.x >= o.min.x && min.y <= o.max.y &&
           max.y >= o.min.y;
  }

  /// @brief True if `point` lies within this rect, boundary included.
  bool contains(vec2 point) const {
    return point.x >= min.x && point.x <= max.x && point.y >= min.y &&
           point.y <= max.y;
  }

  /// @brief Tests the segment from `origin` to `origin + dir` against this
  /// rect (the "slab method"), for line-of-sight checks against scene
  /// obstacles. `dir`'s length is the segment's reach — `dir` itself, not
  /// a normalized direction — so a hit past `origin + dir` is not
  /// reported. `dir` must be non-zero (undefined otherwise, same
  /// precondition as `vec2::normalized`).
  ray_hit intersect_ray(vec2 origin, vec2 dir) const {
    vec2 inv_dir{1.0f / dir.x, 1.0f / dir.y};
    float t1x = (min.x - origin.x) * inv_dir.x;
    float t2x = (max.x - origin.x) * inv_dir.x;
    float t1y = (min.y - origin.y) * inv_dir.y;
    float t2y = (max.y - origin.y) * inv_dir.y;

    float tmin = std::fmax(std::fmin(t1x, t2x), std::fmin(t1y, t2y));
    float tmax = std::fmin(std::fmax(t1x, t2x), std::fmax(t1y, t2y));

    if (tmax < std::fmax(tmin, 0.0f) || tmin > 1.0f) return {};

    float t_entry = std::fmax(tmin, 0.0f);
    float t_exit = std::fmin(tmax, 1.0f);
    return {true, origin + dir * t_entry, origin + dir * t_exit};
  }
};

// ── Batch operations ────────────────────────────────────────────────────
//
// The recurring case in the renderer/scene layers is testing one query
// rect (viewport, quad-tree node) against many candidate rects, or many
// points against one rect (hit-testing) — not testing two arbitrary lists
// pairwise — so these batch a fixed rect against a list rather than
// zipping two lists together.

/// @brief `out[i] = query.intersects(rects[i])` for `i` in `[0, count)`.
inline void intersects_batch(const rect& query, const rect* rects, bool* out,
                              std::size_t count) {
#if defined(GENIE_MATH_SSE2)
  // Each rect is exactly 4 floats (min.x,min.y,max.x,max.y), matching
  // query's own layout, so overlap reduces to the standard
  // max(mins) <= min(maxes) formulation done in one shot per rect instead
  // of the four scalar comparisons `rect::intersects` uses.
  __m128 q = _mm_setr_ps(query.min.x, query.min.y, query.max.x, query.max.y);
  for (std::size_t i = 0; i < count; ++i) {
    __m128 r = _mm_loadu_ps(reinterpret_cast<const float*>(&rects[i]));
    __m128 overlap_min = _mm_max_ps(q, r); // lanes 0,1 valid
    __m128 overlap_max = _mm_min_ps(q, r); // lanes 2,3 valid
    __m128 combined =
        _mm_shuffle_ps(overlap_min, overlap_max, _MM_SHUFFLE(3, 2, 1, 0));
    __m128 swapped =
        _mm_shuffle_ps(combined, combined, _MM_SHUFFLE(1, 0, 3, 2));
    __m128 cmp = _mm_cmple_ps(combined, swapped);
    out[i] = (_mm_movemask_ps(cmp) & 0b0011) == 0b0011;
  }
#else
  for (std::size_t i = 0; i < count; ++i) out[i] = query.intersects(rects[i]);
#endif
}

/// @brief `out[i] = r.contains(points[i])` for `i` in `[0, count)`.
inline void contains_batch(const rect& r, const vec2* points, bool* out,
                            std::size_t count) {
#if defined(GENIE_MATH_SSE2)
  __m128 rmin = _mm_setr_ps(r.min.x, r.min.y, r.min.x, r.min.y);
  __m128 rmax = _mm_setr_ps(r.max.x, r.max.y, r.max.x, r.max.y);

  std::size_t i = 0;
  for (; i + 2 <= count; i += 2) {
    __m128 p = _mm_loadu_ps(reinterpret_cast<const float*>(points + i));
    __m128 ge = _mm_cmpge_ps(p, rmin);
    __m128 le = _mm_cmple_ps(p, rmax);
    int mask = _mm_movemask_ps(_mm_and_ps(ge, le));
    out[i] = (mask & 0b0011) == 0b0011;
    out[i + 1] = (mask & 0b1100) == 0b1100;
  }
  for (; i < count; ++i) out[i] = r.contains(points[i]);
#else
  for (std::size_t i = 0; i < count; ++i) out[i] = r.contains(points[i]);
#endif
}

/// @brief `out[i] = rects[i].contains(point)` for `i` in `[0, count)` — the
/// reverse of the `contains_batch` above: one fixed point (e.g. a mouse
/// click) tested against many candidate rects, for "which object is under
/// the cursor" hit-testing. A point is exactly a zero-size rect, and a
/// zero-size rect intersecting `rects[i]` is equivalent to `rects[i]`
/// containing that point, so this is `intersects_batch` in disguise —
/// no separate SIMD kernel needed.
inline void contains_batch(const rect* rects, const vec2& point, bool* out,
                            std::size_t count) {
  intersects_batch({point, point}, rects, out, count);
}

/// @brief `rect::intersect_ray` applied to `count` rects — e.g. testing
/// one line-of-sight segment against every obstacle in a scene layer.
inline void intersect_ray_batch(vec2 origin, vec2 dir, const rect* rects,
                                 ray_hit* out, std::size_t count) {
#if defined(GENIE_MATH_SSE2)
  __m128 origin_bcast = _mm_setr_ps(origin.x, origin.y, origin.x, origin.y);
  vec2 inv_dir{1.0f / dir.x, 1.0f / dir.y};
  __m128 invdir_bcast =
      _mm_setr_ps(inv_dir.x, inv_dir.y, inv_dir.x, inv_dir.y);

  for (std::size_t i = 0; i < count; ++i) {
    __m128 r = _mm_loadu_ps(reinterpret_cast<const float*>(&rects[i]));
    // t_all = (t1x, t1y, t2x, t2y): the ray parameter at which each axis
    // crosses this rect's min/max plane. "other" swaps the min/max-corner
    // halves so min-ing/max-ing the two together sorts each axis's pair
    // without needing to know up front which corner is the near one.
    __m128 t_all = _mm_mul_ps(_mm_sub_ps(r, origin_bcast), invdir_bcast);
    __m128 other = _mm_shuffle_ps(t_all, t_all, _MM_SHUFFLE(1, 0, 3, 2));
    __m128 tmin_all = _mm_min_ps(t_all, other); // (tminx, tminy, *, *)
    __m128 tmax_all = _mm_max_ps(t_all, other); // (tmaxx, tmaxy, *, *)

    alignas(16) float tmin_arr[4];
    alignas(16) float tmax_arr[4];
    _mm_store_ps(tmin_arr, tmin_all);
    _mm_store_ps(tmax_arr, tmax_all);
    float tmin = std::fmax(tmin_arr[0], tmin_arr[1]);
    float tmax = std::fmin(tmax_arr[0], tmax_arr[1]);

    if (tmax < std::fmax(tmin, 0.0f) || tmin > 1.0f) {
      out[i] = ray_hit{};
      continue;
    }
    float t_entry = std::fmax(tmin, 0.0f);
    float t_exit = std::fmin(tmax, 1.0f);
    out[i] = ray_hit{true, origin + dir * t_entry, origin + dir * t_exit};
  }
#else
  for (std::size_t i = 0; i < count; ++i) {
    out[i] = rects[i].intersect_ray(origin, dir);
  }
#endif
}

} // namespace bdg::genie
