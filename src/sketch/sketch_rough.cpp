// MIT License © 2026 Binary Dice Games
/// @file sketch_rough.cpp
/// @brief Rough.js-style hand-drawn geometry (spec/32_sketch_layer/DESIGN.md 5.2).
#include "src/sketch/sketch_rough.hpp"

#include "src/math/random.hpp"

#include <algorithm>
#include <cmath>

namespace bdg::genie {

float rough_amplitude(int roughness) {
  if (roughness <= 0)
    return 0.0f;
  return roughness == 1 ? 1.0f : 1.9f;
}

std::vector<vec2> rough_line(vec2 a, vec2 b, int roughness, std::uint32_t seed) {
  float amp = rough_amplitude(roughness);
  if (amp == 0.0f)
    return {a, b};
  vec2 d = b - a;
  float len = d.length();
  if (len < 1e-4f)
    return {a, b};
  seeded_rng rng(seed);
  vec2 dir = d / len;
  vec2 normal{-dir.y, dir.x};
  float max_off = amp * std::clamp(len * 0.03f, 0.4f, 3.0f);
  int segments = std::max(1, static_cast<int>(len / 28.0f));
  // A gentle bow shared by the whole stroke plus per-vertex wobble.
  float bow = rng.next_float(-max_off, max_off) * 0.6f;
  std::vector<vec2> out;
  out.reserve(static_cast<std::size_t>(segments) + 1);
  for (int i = 0; i <= segments; ++i) {
    float t = static_cast<float>(i) / static_cast<float>(segments);
    float off = bow * std::sin(t * 3.14159265f) + (i == 0 || i == segments ? 0.0f : rng.next_float(-max_off, max_off) * 0.5f);
    vec2 p = a + d * t + normal * off;
    if (i == 0 || i == segments)
      p += dir * rng.next_float(-max_off, max_off) * 0.5f; // overshoot / undershoot
    out.push_back(p);
  }
  return out;
}

std::vector<std::vector<vec2>> rough_double_line(vec2 a, vec2 b, int roughness, std::uint32_t seed) {
  std::vector<std::vector<vec2>> out;
  out.push_back(rough_line(a, b, roughness, seed));
  if (roughness > 0)
    out.push_back(rough_line(a, b, roughness, seed * 2654435761u + 0x9e3779b9u));
  return out;
}

std::vector<std::vector<vec2>> rough_polyline(
    const std::vector<vec2>& pts, bool closed, int roughness, std::uint32_t seed) {
  std::vector<std::vector<vec2>> out;
  std::size_t n = pts.size();
  if (n < 2)
    return out;
  std::size_t segs = closed ? n : n - 1;
  for (std::size_t i = 0; i < segs; ++i) {
    auto passes = rough_double_line(pts[i], pts[(i + 1) % n], roughness, seed + static_cast<std::uint32_t>(i) * 977u);
    for (auto& p : passes)
      out.push_back(std::move(p));
  }
  return out;
}

std::vector<std::pair<vec2, vec2>> hachure_lines(
    const std::vector<std::vector<vec2>>& rings, float angle, float gap) {
  std::vector<std::pair<vec2, vec2>> out;
  if (gap <= 0.0f)
    return out;
  float c = std::cos(-angle);
  float s = std::sin(-angle);
  auto rot = [&](vec2 v) { return vec2{v.x * c - v.y * s, v.x * s + v.y * c}; };
  float cb = std::cos(angle);
  float sb = std::sin(angle);
  auto unrot = [&](vec2 v) { return vec2{v.x * cb - v.y * sb, v.x * sb + v.y * cb}; };

  std::vector<std::vector<vec2>> r;
  float lo = 1e30f;
  float hi = -1e30f;
  for (const auto& ring : rings) {
    std::vector<vec2> rr;
    for (const auto& p : ring) {
      vec2 q = rot(p);
      lo = std::min(lo, q.y);
      hi = std::max(hi, q.y);
      rr.push_back(q);
    }
    r.push_back(std::move(rr));
  }
  if (hi < lo)
    return out;
  // Offset by half a gap so thin shapes still get a line.
  for (float y = lo + gap * 0.5f; y < hi; y += gap) {
    std::vector<float> xs;
    for (const auto& ring : r) {
      std::size_t n = ring.size();
      for (std::size_t i = 0; i < n; ++i) {
        vec2 a = ring[i];
        vec2 b = ring[(i + 1) % n];
        if ((a.y <= y) != (b.y <= y))
          xs.push_back(a.x + (y - a.y) / (b.y - a.y) * (b.x - a.x));
      }
    }
    std::sort(xs.begin(), xs.end());
    for (std::size_t i = 0; i + 1 < xs.size(); i += 2)
      if (xs[i + 1] - xs[i] > 1e-3f)
        out.emplace_back(unrot({xs[i], y}), unrot({xs[i + 1], y}));
  }
  return out;
}

std::vector<vec2> scanline_fill(const std::vector<std::vector<vec2>>& rings, float step) {
  std::vector<vec2> tris;
  if (step <= 0.0f)
    return tris;
  float lo = 1e30f;
  float hi = -1e30f;
  for (const auto& ring : rings)
    for (const auto& p : ring) {
      lo = std::min(lo, p.y);
      hi = std::max(hi, p.y);
    }
  for (float y = lo; y < hi; y += step) {
    float yc = std::min(y + step * 0.5f, hi - 1e-4f); // sample mid-band
    float y1 = std::min(y + step, hi);
    std::vector<float> xs;
    for (const auto& ring : rings) {
      std::size_t n = ring.size();
      for (std::size_t i = 0; i < n; ++i) {
        vec2 a = ring[i];
        vec2 b = ring[(i + 1) % n];
        if ((a.y <= yc) != (b.y <= yc))
          xs.push_back(a.x + (yc - a.y) / (b.y - a.y) * (b.x - a.x));
      }
    }
    std::sort(xs.begin(), xs.end());
    for (std::size_t i = 0; i + 1 < xs.size(); i += 2) {
      vec2 p0{xs[i], y}, p1{xs[i + 1], y}, p2{xs[i + 1], y1}, p3{xs[i], y1};
      tris.insert(tris.end(), {p0, p1, p2, p0, p2, p3});
    }
  }
  return tris;
}

std::vector<vec2> chaikin(const std::vector<vec2>& pts, bool closed, int iterations) {
  std::vector<vec2> cur = pts;
  for (int it = 0; it < iterations && cur.size() >= 3; ++it) {
    std::vector<vec2> next;
    std::size_t n = cur.size();
    if (!closed)
      next.push_back(cur.front());
    std::size_t segs = closed ? n : n - 1;
    for (std::size_t i = 0; i < segs; ++i) {
      vec2 a = cur[i];
      vec2 b = cur[(i + 1) % n];
      next.push_back(a * 0.75f + b * 0.25f);
      next.push_back(a * 0.25f + b * 0.75f);
    }
    if (!closed)
      next.push_back(cur.back());
    cur = std::move(next);
  }
  return cur;
}

} // namespace bdg::genie
