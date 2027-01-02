// MIT License © 2026 Binary Dice Games
/**
 * @file sight.hpp
 * @brief Pure sight and illumination geometry for
 *        spec/52_visibility/DESIGN.md sections 3.1 and 3.3: does an eye see a
 *        ground point, how lit is it, is a segment clear. Built on the
 *        occlusion rows of spec 50; no GPU or scene dependency.
 */
#pragma once

#include "src/render/occlusion_map.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace bdg::genie::sight {

/// @brief Why a point is or is not seen. Ordered: a larger value came closer
///        to being visible.
enum class verdict : uint8_t { out_of_range = 0, out_of_view = 1, blocked = 2, dark = 3, visible = 4 };

/// @brief `why()`'s name of @p v.
inline const char* verdict_name(verdict v) {
  switch (v) {
  case verdict::out_of_range:
    return "out_of_range";
  case verdict::out_of_view:
    return "out_of_view";
  case verdict::blocked:
    return "blocked";
  case verdict::dark:
    return "dark";
  default:
    return "visible";
  }
}

/// @brief One viewer, ready to be asked about points.
struct eye {
  vec2 position{};            ///< Floor point.
  vec2 facing{0.0f, -1.0f};   ///< Unit view direction.
  float range = 400.0f;
  float cos_half_fov = -1.0f; ///< -1: all around.
  float near_radius = 0.0f;
  float bias = 1.0f;          ///< `render.occlusion_bias`.
  float softness = 0.0f;      ///< Soft edge of the drawn mask only.
  uint32_t mask = 1;          ///< `"occlusion_mask"`.
  uint32_t channel = 1;
  bool requires_light = false;
  float light_threshold = 0.1f;
  /// The eye's occlusion row; empty when nothing occludes it (DESIGN 3.9).
  std::vector<occlusion::texel> row;
};

/// @brief `cos_half_fov` of a field of view in degrees.
inline float cos_half_fov(float degrees) {
  return degrees >= 360.0f ? -1.0f : std::cos(std::max(degrees, 0.0f) * 0.5f * occlusion::kPi / 180.0f);
}

/// @brief Range, field of view and occlusion of @p p for @p e; light is not
///        considered.
inline verdict classify(const eye& e, vec2 p) {
  const vec2 d = p - e.position;
  const float dist2 = d.x * d.x + d.y * d.y;
  if (dist2 > e.range * e.range) {
    return verdict::out_of_range;
  }
  const float dist = std::sqrt(dist2);
  if (e.cos_half_fov > -1.0f && dist > std::max(e.near_radius, 1e-4f) &&
      (d.x * e.facing.x + d.y * e.facing.y) / dist < e.cos_half_fov - 1e-5f) {
    return verdict::out_of_view;
  }
  if (!e.row.empty() && occlusion::point_visibility(e.row, e.position, p, e.bias) < 0.5f) {
    return verdict::blocked;
  }
  return verdict::visible;
}

// ── Light (DESIGN 3.3) ──────────────────────────────────────────────────────

/// @brief One light of the reduced light test: no normals, no height shadows.
struct light {
  enum class kind : uint8_t { point, directional, ambient };
  kind type = kind::point;
  float weight = 0.0f;    ///< `luma(color) * intensity`.
  vec2 position{};        ///< Point: floor point.
  float height = 0.0f;    ///< Point: height above the ground.
  float range = 0.0f;     ///< Point: outer radius.
  float inner = 0.0f;     ///< Point: full-brightness radius.
  bool spot = false;
  vec2 direction{0.0f, -1.0f}; ///< Spot: forward. Directional: travel.
  float cone_outer = -1.0f;    ///< Spot: cos(half outer angle).
  float cone_inner = 1.0f;     ///< Spot: cos(half inner angle).
  float strength = 1.0f;       ///< `"occlusion_strength"`.
  float bias = 1.0f;
  float max_distance = 1024.0f; ///< Directional occlusion reach.
  uint32_t mask = 1;
  std::vector<occlusion::texel> row;    ///< Point occlusion row; empty: unoccluded.
  std::vector<occlusion::edge> edges;   ///< Directional occluders; empty: unoccluded.
};

/// @brief Luminance of a light colour.
inline float luma(float r, float g, float b) {
  return 0.2126f * r + 0.7152f * g + 0.0722f * b;
}

/// @brief What @p l adds to the illumination level of ground point @p p.
inline float contribution(const light& l, vec2 p) {
  if (l.type == light::kind::ambient) {
    return l.weight;
  }
  if (l.type == light::kind::directional) {
    float lit = 1.0f;
    if (!l.edges.empty()) {
      // A one-sample row whose single ray passes through p.
      occlusion::directional_frame fr;
      fr.travel = l.direction;
      fr.origin = p - l.direction * l.max_distance;
      fr.s_min = -0.001f;
      fr.s_max = 0.001f;
      const auto row = occlusion::build_directional_row(l.edges, fr, l.mask, 1);
      lit = l.max_distance <= row[0].exit + l.bias ? 1.0f : 1.0f - l.strength;
    }
    return l.weight * lit;
  }
  const vec2 d = p - l.position;
  const float dist = std::sqrt(d.x * d.x + d.y * d.y + l.height * l.height);
  const float range = std::max(l.range, 0.0001f);
  const float inner = std::clamp(l.inner, 0.0f, range);
  float a = 1.0f - std::clamp((dist - inner) / std::max(range - inner, 0.0001f), 0.0f, 1.0f);
  if (a <= 0.0f) {
    return 0.0f;
  }
  if (l.spot) {
    const float len = std::sqrt(d.x * d.x + d.y * d.y);
    const float c = len > 0.0001f ? (d.x * l.direction.x + d.y * l.direction.y) / len : 1.0f;
    a *= std::clamp((c - l.cone_outer) / std::max(l.cone_inner - l.cone_outer, 0.0001f), 0.0f, 1.0f);
  }
  if (!l.row.empty()) {
    const float v = occlusion::point_visibility(l.row, l.position, p, l.bias);
    a *= 1.0f - l.strength * (1.0f - v);
  }
  return l.weight * a;
}

/// @brief Illumination level of ground point @p p under @p lights.
inline float light_level(const std::vector<light>& lights, vec2 p) {
  float level = 0.0f;
  for (const light& l : lights) {
    level += contribution(l, p);
  }
  return level;
}

/// @brief `classify()` plus the light test of a `requires_light` eye, where
///        @p level_at is called as `float()` for the light level at @p p when needed.
template <typename LevelFn>
verdict judge_with(const eye& e, vec2 p, LevelFn&& level_at) {
  const verdict v = classify(e, p);
  if (v == verdict::visible && e.requires_light && level_at() < e.light_threshold) {
    return verdict::dark;
  }
  return v;
}

/// @brief `judge_with()` for the light level of @p lights.
inline verdict judge(const eye& e, vec2 p, const std::vector<light>& lights) {
  return judge_with(e, p, [&] { return light_level(lights, p); });
}

// ── Line of sight ───────────────────────────────────────────────────────────

/// @brief Whether the segment `a`-`b` crosses no edge sharing a bit with
///        @p mask. Closed shapes containing either end are ignored.
inline bool segment_clear(const std::vector<occlusion::edge>& edges, vec2 a, vec2 b, uint32_t mask, float bias) {
  const std::vector<int> at_a = occlusion::polygons_containing(edges, a, bias);
  const std::vector<int> at_b = occlusion::polygons_containing(edges, b, bias);
  const vec2 r = b - a;
  for (const occlusion::edge& e : edges) {
    if ((e.mask & mask) == 0) {
      continue;
    }
    if (e.closed && (std::binary_search(at_a.begin(), at_a.end(), e.polygon) ||
                        std::binary_search(at_b.begin(), at_b.end(), e.polygon))) {
      continue;
    }
    const vec2 s = e.b - e.a;
    const float denom = r.x * s.y - r.y * s.x;
    if (std::fabs(denom) < 1e-9f) {
      continue;
    }
    const vec2 q = e.a - a;
    const float t = (q.x * s.y - q.y * s.x) / denom;
    const float u = (q.x * r.y - q.y * r.x) / denom;
    if (t >= 0.0f && t <= 1.0f && u >= 0.0f && u <= 1.0f) {
      return false;
    }
  }
  return true;
}

} // namespace bdg::genie::sight
