// MIT License © 2026 Binary Dice Games
/**
 * @file occlusion_map.hpp
 * @brief Pure light-occlusion geometry for spec/50_light_occlusion/DESIGN.md
 *        section 3.1 and 3.3: occluder edges in the ground plane and the
 *        per-light visibility rows built from them. No GPU or scene
 *        dependency.
 *
 * Conventions: world +y is down the screen. A closed polygon is normalized
 * clockwise on screen (positive shoelace sum in these coordinates), so the
 * outward normal of an edge `a -> b` with `e = b - a` is `(e.y, -e.x)`.
 */
#pragma once

#include "src/math/vec2.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <unordered_map>
#include <vector>

namespace bdg::genie::occlusion {

/// @brief Which side of an open outline casts (`"cull_mode"`; closed
///        polygons ignore it, DESIGN 3.1).
enum class cull_mode : uint8_t {
  disabled = 0,
  clockwise = 1,         ///< Drops edges the light sees from their inner side.
  counter_clockwise = 2, ///< Drops edges the light sees from their outer side.
};

/// @brief One occluder segment in world (ground-plane) space.
struct edge {
  vec2 a{};
  vec2 b{};
  int polygon = 0;       ///< Shape id; the edges of one shape share it.
  bool closed = true;    ///< False: part of a zero-thickness polyline.
  cull_mode cull = cull_mode::disabled;
  uint32_t mask = 1;     ///< `"light_mask"`: bits shared with a light's mask.
};

/// @brief A distance "no hit" marker (infinity).
inline constexpr float kNoHit = std::numeric_limits<float>::infinity();

/// @brief One sample of a visibility row: the first enter and the first exit
///        beyond it, in world units from the ray start (`kNoHit` = none).
struct texel {
  float enter = kNoHit;
  float exit = kNoHit;
};

/// @brief The rows' angular/lateral sample count default (`render.occlusion_resolution`).
inline constexpr int kDefaultSamples = 1024;

inline constexpr float kPi = 3.14159265358979f;

/// @brief Twice the signed area of a loop (`> 0`: clockwise on screen).
inline float shoelace(const std::vector<vec2>& pts) {
  float s = 0.0f;
  for (size_t i = 0, n = pts.size(); i < n; ++i) {
    const vec2& p = pts[i];
    const vec2& q = pts[(i + 1) % n];
    s += p.x * q.y - q.x * p.y;
  }
  return s;
}

/**
 * @brief Appends the edges of a closed loop, reversing it first if needed so
 *        it is clockwise on screen.
 * @param pts  At least 3 points; fewer appends nothing.
 */
inline void append_closed(std::vector<edge>& out, std::vector<vec2> pts, int polygon, uint32_t mask,
    cull_mode cull = cull_mode::disabled) {
  if (pts.size() < 3) {
    return;
  }
  if (shoelace(pts) < 0.0f) {
    std::reverse(pts.begin(), pts.end());
  }
  for (size_t i = 0, n = pts.size(); i < n; ++i) {
    out.push_back({pts[i], pts[(i + 1) % n], polygon, true, cull, mask});
  }
}

/// @brief Appends the segments of an open polyline (fewer than 2 points: nothing).
inline void append_open(std::vector<edge>& out, const std::vector<vec2>& pts, int polygon, uint32_t mask,
    cull_mode cull = cull_mode::disabled) {
  for (size_t i = 0; i + 1 < pts.size(); ++i) {
    out.push_back({pts[i], pts[i + 1], polygon, false, cull, mask});
  }
}

/// @brief Keeps the @p max_edges edges nearest to @p origin (stable, by
///        distance of the segment's midpoint); returns whether any were dropped.
inline bool cap_edges_nearest(std::vector<edge>& edges, vec2 origin, size_t max_edges) {
  if (edges.size() <= max_edges) {
    return false;
  }
  auto key = [&](const edge& e) {
    const vec2 m = (e.a + e.b) * 0.5f - origin;
    return m.x * m.x + m.y * m.y;
  };
  std::stable_sort(edges.begin(), edges.end(), [&](const edge& l, const edge& r) { return key(l) < key(r); });
  edges.resize(max_edges);
  return true;
}

// -- Encoding ---------------------------------------------------------------

/// @brief 16-bit fixed point "none" value.
inline constexpr uint16_t kEncodedNone = 0xFFFF;

/// @brief Distance -> 16 bits normalised by @p reach; beyond it or infinite: none.
inline uint16_t encode_distance(float d, float reach) {
  if (!(d < reach) || reach <= 0.0f) {
    return kEncodedNone;
  }
  const float v = std::max(d, 0.0f) / reach * 65534.0f;
  return static_cast<uint16_t>(std::min(65534.0f, std::floor(v + 0.5f)));
}

/// @brief Inverse of `encode_distance()`.
inline float decode_distance(uint16_t v, float reach) {
  return v == kEncodedNone ? kNoHit : static_cast<float>(v) / 65534.0f * reach;
}

/// @brief Writes a texel as RGBA8: `rg` = enter, `ba` = exit (high byte first).
inline void encode_texel(const texel& t, float reach, uint8_t* rgba) {
  const uint16_t e = encode_distance(t.enter, reach);
  const uint16_t x = encode_distance(t.exit, reach);
  rgba[0] = static_cast<uint8_t>(e >> 8);
  rgba[1] = static_cast<uint8_t>(e & 0xFF);
  rgba[2] = static_cast<uint8_t>(x >> 8);
  rgba[3] = static_cast<uint8_t>(x & 0xFF);
}

/// @brief Inverse of `encode_texel()`.
inline texel decode_texel(const uint8_t* rgba, float reach) {
  const uint16_t e = static_cast<uint16_t>((rgba[0] << 8) | rgba[1]);
  const uint16_t x = static_cast<uint16_t>((rgba[2] << 8) | rgba[3]);
  return {decode_distance(e, reach), decode_distance(x, reach)};
}

// -- Light inside an occluder -----------------------------------------------

namespace detail {

struct polygon_probe {
  int crossings = 0;
  float min_dist2 = std::numeric_limits<float>::max();
};

inline float point_segment_dist2(vec2 p, vec2 a, vec2 b) {
  const vec2 e = b - a;
  const float len2 = e.x * e.x + e.y * e.y;
  float t = len2 > 0.0f ? ((p.x - a.x) * e.x + (p.y - a.y) * e.y) / len2 : 0.0f;
  t = std::clamp(t, 0.0f, 1.0f);
  const vec2 d = a + e * t - p;
  return d.x * d.x + d.y * d.y;
}

} // namespace detail

/**
 * @brief Ids of closed polygons whose area, grown by @p bias, contains
 *        @p p (DESIGN 3.1 "A light inside an occluder ignores it"). Even-odd
 *        over all loops of one id, so a ring's hole is outside. Open
 *        polylines have no inside and never appear.
 */
inline std::vector<int> polygons_containing(const std::vector<edge>& edges, vec2 p, float bias) {
  std::unordered_map<int, detail::polygon_probe> probes;
  for (const edge& e : edges) {
    if (!e.closed) {
      continue;
    }
    detail::polygon_probe& pr = probes[e.polygon];
    // Crossing of the +x ray from p with the edge (half-open rule).
    if ((e.a.y > p.y) != (e.b.y > p.y)) {
      const float x = e.a.x + (p.y - e.a.y) / (e.b.y - e.a.y) * (e.b.x - e.a.x);
      if (x > p.x) {
        ++pr.crossings;
      }
    }
    pr.min_dist2 = std::min(pr.min_dist2, detail::point_segment_dist2(p, e.a, e.b));
  }
  std::vector<int> ids;
  for (const auto& [id, pr] : probes) {
    if ((pr.crossings & 1) != 0 || pr.min_dist2 <= bias * bias) {
      ids.push_back(id);
    }
  }
  std::sort(ids.begin(), ids.end());
  return ids;
}

// -- Rows --------------------------------------------------------------------

namespace detail {

/// @brief Crossing kinds; the order is the tie-break at equal distance
///        (enters first, so touching shapes merge).
enum class hit_kind : uint8_t { enter = 0, both = 1, leave = 2 };

/// @brief One edge crossing the ray of a row sample.
struct hit {
  int sample;
  float t;
  hit_kind kind;
};

/// Gap below which a leave followed by an enter is one continuous solid.
inline constexpr float kSeamEpsilon = 0.01f;

/// @brief Whether @p e is culled for a light at @p origin (DESIGN 3.1).
///        Only open outlines cull: dropping one face of a closed solid
///        would unpair its enters and exits.
inline bool culled(const edge& e, vec2 origin) {
  if (e.cull == cull_mode::disabled || e.closed) {
    return false;
  }
  const vec2 d = e.b - e.a;
  const vec2 n{d.y, -d.x};
  const float side = n.x * (origin.x - e.a.x) + n.y * (origin.y - e.a.y);
  return e.cull == cull_mode::clockwise ? side < 0.0f : side > 0.0f;
}

inline int wrap_index(long k, int n) {
  long m = k % n;
  return static_cast<int>(m < 0 ? m + n : m);
}

/**
 * @brief Resolves the first solid interval of every sample from its hits
 *        (sorted here): a depth counter over enters and leaves, so
 *        overlapping and touching shapes union. A leave at depth 0 (its
 *        enter was culled, ignored or clipped) is ignored; an open
 *        crossing at depth 0 is a zero-thickness interval.
 */
inline void resolve(std::vector<hit>& hits, std::vector<texel>& row) {
  std::sort(hits.begin(), hits.end(), [](const hit& l, const hit& r) {
    if (l.sample != r.sample) {
      return l.sample < r.sample;
    }
    if (l.t != r.t) {
      return l.t < r.t;
    }
    return static_cast<int>(l.kind) < static_cast<int>(r.kind);
  });
  size_t i = 0;
  while (i < hits.size()) {
    const int sample = hits[i].sample;
    texel& out = row[static_cast<size_t>(sample)];
    int depth = 0;
    bool done = false;
    for (; i < hits.size() && hits[i].sample == sample; ++i) {
      if (done) {
        continue;
      }
      const hit& h = hits[i];
      switch (h.kind) {
      case hit_kind::enter:
        if (depth == 0) {
          out.enter = h.t;
        }
        ++depth;
        break;
      case hit_kind::both:
        if (depth == 0) {
          out.enter = out.exit = h.t;
          done = true;
        }
        break;
      case hit_kind::leave:
        if (depth > 0 && --depth == 0) {
          // A shape starting right where this one ends continues the solid.
          size_t j = i + 1;
          bool continues = false;
          for (; j < hits.size() && hits[j].sample == sample && hits[j].t <= h.t + kSeamEpsilon; ++j) {
            if (hits[j].kind == hit_kind::enter) {
              continues = true;
              break;
            }
          }
          if (!continues) {
            out.exit = h.t;
            done = true;
          }
        }
        break;
      }
    }
  }
}

} // namespace detail

/**
 * @brief Builds the visibility row of a Point light (DESIGN 3.3).
 *
 * Sample `k` is the ray from @p origin at angle `2 pi (k + 0.5) / samples`
 * (+y down, so angles increase clockwise on screen). Edges whose mask shares
 * no bit with @p mask, culled edges and edges of polygons containing the
 * light (grown by @p bias) are ignored.
 * @param edges    World-space edges, already limited to the light's reach.
 * @param samples  Row length.
 * @return `samples` texels; a ray with no hit has `kNoHit` in both fields.
 */
inline std::vector<texel> build_point_row(
    const std::vector<edge>& edges, vec2 origin, uint32_t mask, float bias, int samples = kDefaultSamples) {
  std::vector<texel> row(static_cast<size_t>(std::max(samples, 1)));
  const int n = static_cast<int>(row.size());
  const std::vector<int> inside = polygons_containing(edges, origin, bias);
  const float step = 2.0f * kPi / static_cast<float>(n);

  std::vector<detail::hit> hits;
  {
    for (const edge& e : edges) {
      if ((e.mask & mask) == 0 || detail::culled(e, origin)) {
        continue;
      }
      if (e.closed && std::binary_search(inside.begin(), inside.end(), e.polygon)) {
        continue;
      }
      const vec2 pa = e.a - origin;
      const vec2 pb = e.b - origin;
      const vec2 d = e.b - e.a;
      const float cross_ab = pa.x * pb.y - pa.y * pb.x; // twice the signed triangle area
      if (std::fabs(cross_ab) < 1e-6f) {
        continue; // edge collinear with the light: seen edge-on
      }
      // Orient so the arc a -> b is counter-clockwise (positive angle).
      vec2 s = pa;
      vec2 f = pb;
      if (cross_ab < 0.0f) {
        std::swap(s, f);
      }
      const float theta_s = std::atan2(s.y, s.x);
      const float theta_e = theta_s + std::atan2(s.x * f.y - s.y * f.x, s.x * f.x + s.y * f.y);
      const long k0 = static_cast<long>(std::ceil(theta_s / step - 0.5f));
      const long k1 = static_cast<long>(std::floor(theta_e / step - 0.5f));
      const vec2 en{d.y, -d.x}; // outward normal (unnormalized)
      for (long k = k0; k <= k1; ++k) {
        const float ang = (static_cast<float>(k) + 0.5f) * step;
        const vec2 r{std::cos(ang), std::sin(ang)};
        const float denom = r.x * d.y - r.y * d.x;
        if (std::fabs(denom) < 1e-9f) {
          continue;
        }
        const float t = (pa.x * d.y - pa.y * d.x) / denom;
        if (t <= 0.0f) {
          continue;
        }
        detail::hit_kind kind = detail::hit_kind::both;
        if (e.closed) {
          const float facing = r.x * en.x + r.y * en.y;
          if (facing == 0.0f) {
            continue;
          }
          kind = facing < 0.0f ? detail::hit_kind::enter : detail::hit_kind::leave;
        }
        hits.push_back({detail::wrap_index(k, n), t, kind});
      }
    }
  }
  detail::resolve(hits, row);
  return row;
}

/// @brief The frame of a Directional light's row (DESIGN 3.3): parallel rays
///        along `travel`, sampled across `perp = (-travel.y, travel.x)`.
struct directional_frame {
  vec2 origin{};            ///< Point on the start line (distance 0, offset 0).
  vec2 travel{0.0f, 1.0f};  ///< Unit direction the light travels.
  float s_min = 0.0f;       ///< Lateral extent covered, along `perp`.
  float s_max = 1.0f;

  vec2 perp() const { return {-travel.y, travel.x}; }
  /// @brief Lateral offset of world point @p p.
  float lateral(vec2 p) const {
    const vec2 q = p - origin;
    const vec2 pp = perp();
    return q.x * pp.x + q.y * pp.y;
  }
  /// @brief Distance of @p p along the travel direction from the start line.
  float along(vec2 p) const {
    const vec2 q = p - origin;
    return q.x * travel.x + q.y * travel.y;
  }
};

/**
 * @brief Builds the visibility row of a Directional light. Sample `k` is the
 *        ray at lateral offset `s_min + (k + 0.5) / samples * (s_max - s_min)`;
 *        distances are measured along `travel` from the frame's start line
 *        (edges behind it are ignored). Masks and culling as in
 *        `build_point_row()`; culling (open outlines only) tests the light
 *        as infinitely far upstream.
 */
inline std::vector<texel> build_directional_row(
    const std::vector<edge>& edges, const directional_frame& fr, uint32_t mask, int samples = kDefaultSamples) {
  std::vector<texel> row(static_cast<size_t>(std::max(samples, 1)));
  const int n = static_cast<int>(row.size());
  const float width = fr.s_max - fr.s_min;
  if (!(width > 0.0f)) {
    return row;
  }
  std::vector<detail::hit> hits;
  {
    for (const edge& e : edges) {
      if ((e.mask & mask) == 0) {
        continue;
      }
      const vec2 d = e.b - e.a;
      const vec2 en{d.y, -d.x};
      if (e.cull != cull_mode::disabled && !e.closed) {
        const float side = -(en.x * fr.travel.x + en.y * fr.travel.y); // light upstream: origin - travel * inf
        if (e.cull == cull_mode::clockwise ? side < 0.0f : side > 0.0f) {
          continue;
        }
      }
      float s0 = fr.lateral(e.a);
      float s1 = fr.lateral(e.b);
      float u0 = fr.along(e.a);
      float u1 = fr.along(e.b);
      if (std::fabs(s1 - s0) < 1e-6f) {
        continue; // parallel to the rays
      }
      if (s0 > s1) {
        std::swap(s0, s1);
        std::swap(u0, u1);
      }
      const long k0 = static_cast<long>(std::ceil((s0 - fr.s_min) / width * n - 0.5f));
      const long k1 = static_cast<long>(std::floor((s1 - fr.s_min) / width * n - 0.5f));
      const float facing = fr.travel.x * en.x + fr.travel.y * en.y;
      for (long k = std::max(k0, 0L); k <= std::min(k1, static_cast<long>(n) - 1); ++k) {
        const float s = fr.s_min + (static_cast<float>(k) + 0.5f) / static_cast<float>(n) * width;
        const float t = u0 + (s - s0) / (s1 - s0) * (u1 - u0);
        if (t <= 0.0f) {
          continue;
        }
        detail::hit_kind kind = detail::hit_kind::both;
        if (e.closed) {
          if (facing == 0.0f) {
            continue;
          }
          kind = facing < 0.0f ? detail::hit_kind::enter : detail::hit_kind::leave;
        }
        hits.push_back({static_cast<int>(k), t, kind});
      }
    }
  }
  detail::resolve(hits, row);
  return row;
}

/**
 * @brief Visibility of ground point @p p from a Point light, mirroring the
 *        lighting shader's hard lookup (DESIGN 3.4): the comparison
 *        `dist <= exit + bias` is evaluated at the two nearest angular samples
 *        and interpolated.
 * @return 1 = lit, 0 = occluded, in between across a shadow edge.
 */
inline float point_visibility(const std::vector<texel>& row, vec2 origin, vec2 p, float bias) {
  const int n = static_cast<int>(row.size());
  const vec2 d = p - origin;
  const float dist = std::sqrt(d.x * d.x + d.y * d.y);
  if (n == 0 || dist <= 0.0f) {
    return 1.0f;
  }
  const float f = std::atan2(d.y, d.x) / (2.0f * kPi) * static_cast<float>(n) - 0.5f;
  const float fl = std::floor(f);
  const float w = f - fl;
  auto vis = [&](long k) {
    return dist <= row[static_cast<size_t>(detail::wrap_index(k, n))].exit + bias ? 1.0f : 0.0f;
  };
  const long k0 = static_cast<long>(fl);
  return vis(k0) * (1.0f - w) + vis(k0 + 1) * w;
}

/// @brief Visibility of @p p from a Directional light; see `point_visibility()`.
inline float directional_visibility(
    const std::vector<texel>& row, const directional_frame& fr, vec2 p, float bias) {
  const int n = static_cast<int>(row.size());
  const float width = fr.s_max - fr.s_min;
  if (n == 0 || !(width > 0.0f)) {
    return 1.0f;
  }
  const float f = (fr.lateral(p) - fr.s_min) / width * static_cast<float>(n) - 0.5f;
  if (f < -0.5f || f > static_cast<float>(n) - 0.5f) {
    return 1.0f;
  }
  const float dist = fr.along(p);
  const float fl = std::floor(f);
  const float w = f - fl;
  auto vis = [&](long k) {
    k = std::clamp(k, 0L, static_cast<long>(n) - 1);
    return dist <= row[static_cast<size_t>(k)].exit + bias ? 1.0f : 0.0f;
  };
  const long k0 = static_cast<long>(fl);
  return vis(k0) * (1.0f - w) + vis(k0 + 1) * w;
}

} // namespace bdg::genie::occlusion
