// MIT License © 2026 Binary Dice Games
/// @file sketch_geometry.cpp
/// @brief Spatial queries over authored sketch shapes
///        (spec/32_sketch_layer/DESIGN.md sections 2, 8).
///
/// Convention: a shape's local frame has its origin at `origin`; rotation by
/// `angle` is about the origin. Box kinds (Rectangle/Ellipse/Text/Symbol)
/// span local `[0, size]`; point kinds use `points`.
#include "src/sketch/sketch_geometry.hpp"

#include "src/math/random.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace bdg::genie {

namespace {

constexpr int kEllipseSegments = 32;

vec2 rotate(vec2 v, float angle) {
  float c = std::cos(angle);
  float s = std::sin(angle);
  return {v.x * c - v.y * s, v.x * s + v.y * c};
}

vec2 to_world(const sketch_shape& s, vec2 local) {
  return s.origin + rotate(local, s.angle);
}

vec2 to_local(const sketch_shape& s, vec2 world) {
  return rotate(world - s.origin, -s.angle);
}

bool is_box_kind(sketch_kind k) {
  return k == sketch_kind::Rectangle || k == sketch_kind::Ellipse || k == sketch_kind::Text ||
         k == sketch_kind::Symbol;
}

float seg_distance(vec2 p, vec2 a, vec2 b) {
  vec2 ab = b - a;
  float len2 = ab.dot(ab);
  float t = len2 > 0.0f ? std::clamp((p - a).dot(ab) / len2, 0.0f, 1.0f) : 0.0f;
  return (p - (a + ab * t)).length();
}

bool ring_contains(const std::vector<vec2>& ring, vec2 p) {
  bool inside = false;
  std::size_t n = ring.size();
  for (std::size_t i = 0, j = n - 1; i < n; j = i++) {
    const vec2& a = ring[i];
    const vec2& b = ring[j];
    if (((a.y > p.y) != (b.y > p.y)) && (p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x))
      inside = !inside;
  }
  return inside;
}

float outline_distance(const sketch_shape& s, vec2 p) {
  float best = std::numeric_limits<float>::max();
  for (const auto& ring : shape_world_rings(s)) {
    std::size_t n = ring.size();
    if (n == 1)
      best = std::min(best, (p - ring[0]).length());
    bool close_ring = is_area(s);
    for (std::size_t i = 0; i + 1 < n; ++i)
      best = std::min(best, seg_distance(p, ring[i], ring[i + 1]));
    if (close_ring && n > 2)
      best = std::min(best, seg_distance(p, ring[n - 1], ring[0]));
  }
  return best;
}

} // namespace

bool is_area(const sketch_shape& s) {
  switch (s.kind) {
  case sketch_kind::Rectangle:
  case sketch_kind::Ellipse:
  case sketch_kind::Symbol:
  case sketch_kind::Text:
    return s.size.x > 0.0f && s.size.y > 0.0f;
  case sketch_kind::Polygon:
    return s.points.size() >= 3;
  case sketch_kind::Freehand:
    return s.closed && s.points.size() >= 3;
  case sketch_kind::CellShape:
    return !s.cells.empty();
  default:
    return false;
  }
}

std::vector<std::vector<vec2>> shape_world_rings(const sketch_shape& s) {
  std::vector<std::vector<vec2>> rings;
  switch (s.kind) {
  case sketch_kind::Rectangle:
  case sketch_kind::Text:
  case sketch_kind::Symbol:
    rings.push_back({to_world(s, {0, 0}), to_world(s, {s.size.x, 0}), to_world(s, s.size), to_world(s, {0, s.size.y})});
    break;
  case sketch_kind::Ellipse: {
    std::vector<vec2> ring;
    for (int i = 0; i < kEllipseSegments; ++i) {
      float t = 6.28318530718f * static_cast<float>(i) / kEllipseSegments;
      ring.push_back(to_world(s, {s.size.x * 0.5f * (1.0f + std::cos(t)), s.size.y * 0.5f * (1.0f + std::sin(t))}));
    }
    rings.push_back(std::move(ring));
    break;
  }
  case sketch_kind::CellShape: {
    for (const auto& c : s.cells.contours()) {
      std::vector<vec2> ring;
      for (const auto& v : c.vertices)
        ring.push_back(s.origin + vec2{static_cast<float>(v.x), static_cast<float>(v.y)} * s.cell_size);
      rings.push_back(std::move(ring));
    }
    break;
  }
  default: {
    std::vector<vec2> ring;
    for (const auto& p : s.points)
      ring.push_back(to_world(s, p));
    if (!ring.empty())
      rings.push_back(std::move(ring));
    break;
  }
  }
  return rings;
}

rect shape_bounds(const sketch_shape& s) {
  if (s.kind == sketch_kind::CellShape) {
    auto b = s.cells.bounds();
    if (!b)
      return {s.origin, s.origin};
    return {s.origin + vec2{static_cast<float>(b->x0), static_cast<float>(b->y0)} * s.cell_size,
        s.origin + vec2{static_cast<float>(b->x1 + 1), static_cast<float>(b->y1 + 1)} * s.cell_size};
  }
  float inf = std::numeric_limits<float>::max();
  vec2 lo{inf, inf};
  vec2 hi{-inf, -inf};
  bool any = false;
  for (const auto& ring : shape_world_rings(s)) {
    for (const auto& p : ring) {
      lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
      hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
      any = true;
    }
  }
  if (!any)
    return {s.origin, s.origin};
  return {lo, hi};
}

vec2 shape_center(const sketch_shape& s) {
  rect b = shape_bounds(s);
  return (b.min + b.max) * 0.5f;
}

float shape_area(const sketch_shape& s) {
  if (!is_area(s))
    return 0.0f;
  switch (s.kind) {
  case sketch_kind::Rectangle:
  case sketch_kind::Text:
  case sketch_kind::Symbol:
    return s.size.x * s.size.y;
  case sketch_kind::Ellipse:
    return 3.14159265359f * 0.25f * s.size.x * s.size.y;
  case sketch_kind::CellShape:
    return static_cast<float>(s.cells.count()) * s.cell_size * s.cell_size;
  default: {
    float sum = 0.0f;
    const auto& p = s.points;
    for (std::size_t i = 0; i < p.size(); ++i) {
      const vec2& a = p[i];
      const vec2& b = p[(i + 1) % p.size()];
      sum += a.x * b.y - b.x * a.y;
    }
    return std::fabs(sum) * 0.5f;
  }
  }
}

bool shape_contains(const sketch_shape& s, vec2 point) {
  if (!is_area(s))
    return false;
  switch (s.kind) {
  case sketch_kind::CellShape: {
    vec2 local = (point - s.origin) / s.cell_size;
    return s.cells.get(static_cast<int>(std::floor(local.x)), static_cast<int>(std::floor(local.y)));
  }
  case sketch_kind::Rectangle:
  case sketch_kind::Text:
  case sketch_kind::Symbol: {
    vec2 l = to_local(s, point);
    return l.x >= 0.0f && l.y >= 0.0f && l.x <= s.size.x && l.y <= s.size.y;
  }
  case sketch_kind::Ellipse: {
    vec2 l = to_local(s, point);
    float rx = s.size.x * 0.5f;
    float ry = s.size.y * 0.5f;
    float dx = (l.x - rx) / rx;
    float dy = (l.y - ry) / ry;
    return dx * dx + dy * dy <= 1.0f;
  }
  default: {
    auto rings = shape_world_rings(s);
    return !rings.empty() && ring_contains(rings[0], point);
  }
  }
}

float shape_distance(const sketch_shape& s, vec2 point) {
  if (shape_contains(s, point))
    return 0.0f;
  return outline_distance(s, point);
}

float shape_outline_distance(const sketch_shape& s, vec2 point) {
  return outline_distance(s, point);
}

bool shape_intersects(const sketch_shape& s, const rect& r) {
  return shape_bounds(s).intersects(r);
}

std::vector<vec2> simplify_polyline(const std::vector<vec2>& pts, std::size_t max_points) {
  if (pts.size() <= max_points || pts.size() < 3 || max_points < 2)
    return pts;
  auto run = [&pts](float tol) {
    std::vector<char> keep(pts.size(), 0);
    keep.front() = keep.back() = 1;
    std::vector<std::pair<std::size_t, std::size_t>> stack{{0, pts.size() - 1}};
    while (!stack.empty()) {
      auto [lo, hi] = stack.back();
      stack.pop_back();
      float worst = 0.0f;
      std::size_t idx = 0;
      for (std::size_t i = lo + 1; i < hi; ++i) {
        float d = seg_distance(pts[i], pts[lo], pts[hi]);
        if (d > worst) {
          worst = d;
          idx = i;
        }
      }
      if (worst > tol && idx) {
        keep[idx] = 1;
        stack.push_back({lo, idx});
        stack.push_back({idx, hi});
      }
    }
    std::vector<vec2> out;
    for (std::size_t i = 0; i < pts.size(); ++i)
      if (keep[i])
        out.push_back(pts[i]);
    return out;
  };
  float tol = 0.01f;
  std::vector<vec2> out = run(tol);
  while (out.size() > max_points) {
    tol *= 1.6f;
    out = run(tol);
  }
  return out;
}

std::vector<vec2> simplify_polyline_tolerance(const std::vector<vec2>& pts, float tolerance) {
  if (pts.size() < 3)
    return pts;
  std::vector<char> keep(pts.size(), 0);
  keep.front() = keep.back() = 1;
  std::vector<std::pair<std::size_t, std::size_t>> stack{{0, pts.size() - 1}};
  while (!stack.empty()) {
    auto [lo, hi] = stack.back();
    stack.pop_back();
    float worst = 0.0f;
    std::size_t idx = 0;
    for (std::size_t i = lo + 1; i < hi; ++i) {
      float d = seg_distance(pts[i], pts[lo], pts[hi]);
      if (d > worst) {
        worst = d;
        idx = i;
      }
    }
    if (worst > tolerance && idx) {
      keep[idx] = 1;
      stack.push_back({lo, idx});
      stack.push_back({idx, hi});
    }
  }
  std::vector<vec2> out;
  for (std::size_t i = 0; i < pts.size(); ++i)
    if (keep[i])
      out.push_back(pts[i]);
  return out;
}

std::vector<vec2> sample_points(const sketch_shape& s, int count, float min_spacing, float margin, std::uint32_t seed) {
  std::vector<vec2> out;
  if (count <= 0 || !is_area(s))
    return out;
  rect b = shape_bounds(s);
  seeded_rng rng(seed);
  const int attempts = std::max(400, count * 60);
  for (int i = 0; i < attempts && static_cast<int>(out.size()) < count; ++i) {
    vec2 p{rng.next_float(b.min.x, b.max.x), rng.next_float(b.min.y, b.max.y)};
    if (!shape_contains(s, p))
      continue;
    if (margin > 0.0f && outline_distance(s, p) < margin)
      continue;
    bool ok = true;
    for (const auto& q : out) {
      if ((p - q).length() < min_spacing) {
        ok = false;
        break;
      }
    }
    if (ok)
      out.push_back(p);
  }
  return out;
}

} // namespace bdg::genie
