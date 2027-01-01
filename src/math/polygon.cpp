// MIT License © 2026 Binary Dice Games
/// @file polygon.cpp
/// @brief Triangulation and convex decomposition of simple polygons.
#include "src/math/polygon.hpp"

#include <cmath>

namespace bdg::genie {

namespace {

float cross2(vec2 a, vec2 b, vec2 c) {
  return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

bool in_triangle(vec2 p, vec2 a, vec2 b, vec2 c) {
  const float d1 = cross2(a, b, p);
  const float d2 = cross2(b, c, p);
  const float d3 = cross2(c, a, p);
  const bool neg = d1 < 0 || d2 < 0 || d3 < 0;
  const bool pos = d1 > 0 || d2 > 0 || d3 > 0;
  return !(neg && pos);
}

/// @brief Whether segments @p a @p b and @p c @p d have a point in common.
bool segments_touch(vec2 a, vec2 b, vec2 c, vec2 d) {
  const float d1 = cross2(c, d, a);
  const float d2 = cross2(c, d, b);
  const float d3 = cross2(a, b, c);
  const float d4 = cross2(a, b, d);
  if (((d1 > 0) != (d2 > 0)) && ((d3 > 0) != (d4 > 0)) && d1 != 0 && d2 != 0 && d3 != 0 && d4 != 0)
    return true;
  const auto within = [](vec2 p, vec2 q, vec2 r) {
    return std::min(p.x, q.x) <= r.x && r.x <= std::max(p.x, q.x) && std::min(p.y, q.y) <= r.y &&
        r.y <= std::max(p.y, q.y);
  };
  return (d1 == 0 && within(c, d, a)) || (d2 == 0 && within(c, d, b)) || (d3 == 0 && within(a, b, c)) ||
      (d4 == 0 && within(a, b, d));
}

/// @brief Whether @p ring turns the same way (positive area) at every corner.
bool is_convex(const std::vector<vec2>& ring) {
  const std::size_t n = ring.size();
  for (std::size_t i = 0; i < n; ++i)
    if (cross2(ring[i], ring[(i + 1) % n], ring[(i + 2) % n]) < 0.0f)
      return false;
  return true;
}

/// @brief @p a and @p b joined at a side they share, when that is convex and
///        has at most @p max_corners corners; empty otherwise.
std::vector<vec2> merged(const std::vector<vec2>& a, const std::vector<vec2>& b, std::size_t max_corners) {
  const std::size_t n = a.size(), m = b.size();
  if (n + m - 2 > max_corners)
    return {};
  for (std::size_t i = 0; i < n; ++i) {
    for (std::size_t j = 0; j < m; ++j) {
      // Both turn the same way, so the shared side runs opposite in them.
      if (a[i] != b[(j + 1) % m] || a[(i + 1) % n] != b[j])
        continue;
      std::vector<vec2> out;
      for (std::size_t k = 0; k < n; ++k)
        out.push_back(a[(i + 1 + k) % n]);
      for (std::size_t k = 2; k < m; ++k)
        out.push_back(b[(j + k) % m]);
      return is_convex(out) ? out : std::vector<vec2>{};
    }
  }
  return {};
}

} // namespace

float signed_area(std::span<const vec2> ring) {
  float sum = 0.0f;
  for (std::size_t i = 0; i < ring.size(); ++i) {
    const vec2 a = ring[i];
    const vec2 b = ring[(i + 1) % ring.size()];
    sum += a.x * b.y - b.x * a.y;
  }
  return 0.5f * sum;
}

bool ring_crosses_itself(std::span<const vec2> ring) {
  const std::size_t n = ring.size();
  for (std::size_t i = 0; i < n; ++i)
    for (std::size_t j = i + 2; j < n; ++j) {
      if (i == 0 && j == n - 1)
        continue; // neighbours
      if (segments_touch(ring[i], ring[i + 1], ring[j], ring[(j + 1) % n]))
        return true;
    }
  return false;
}

std::vector<vec2> triangulate(const std::vector<vec2>& polygon) {
  std::vector<vec2> tris;
  std::size_t n = polygon.size();
  if (n < 3)
    return tris;
  std::vector<std::size_t> idx(n);
  for (std::size_t i = 0; i < n; ++i)
    idx[i] = i;
  const float area = signed_area(polygon);
  if (std::fabs(area) < 5e-10f)
    return tris;
  if (area < 0)
    std::reverse(idx.begin(), idx.end()); // make counter-clockwise
  std::size_t guard = n * n + 8;
  while (idx.size() > 3 && guard--) {
    bool clipped = false;
    std::size_t m = idx.size();
    for (std::size_t i = 0; i < m; ++i) {
      vec2 a = polygon[idx[(i + m - 1) % m]];
      vec2 b = polygon[idx[i]];
      vec2 c = polygon[idx[(i + 1) % m]];
      if (cross2(a, b, c) <= 1e-9f)
        continue; // reflex or degenerate
      bool ear = true;
      for (std::size_t j = 0; j < m && ear; ++j) {
        if (j == i || j == (i + m - 1) % m || j == (i + 1) % m)
          continue;
        vec2 p = polygon[idx[j]];
        if (in_triangle(p, a, b, c) && !(p.x == a.x && p.y == a.y) && !(p.x == b.x && p.y == b.y) &&
            !(p.x == c.x && p.y == c.y))
          ear = false;
      }
      if (!ear)
        continue;
      tris.push_back(a);
      tris.push_back(b);
      tris.push_back(c);
      idx.erase(idx.begin() + static_cast<std::ptrdiff_t>(i));
      clipped = true;
      break;
    }
    if (!clipped)
      break; // degenerate input: return what we have
  }
  if (idx.size() == 3) {
    tris.push_back(polygon[idx[0]]);
    tris.push_back(polygon[idx[1]]);
    tris.push_back(polygon[idx[2]]);
  }
  return tris;
}

std::vector<std::vector<vec2>> convex_pieces(const std::vector<vec2>& polygon, std::size_t max_corners) {
  const std::vector<vec2> tris = triangulate(polygon);
  std::vector<std::vector<vec2>> pieces;
  for (std::size_t i = 0; i + 2 < tris.size(); i += 3)
    pieces.push_back({tris[i], tris[i + 1], tris[i + 2]});
  // Grow each piece by every later one it can take.
  for (std::size_t i = 0; i < pieces.size(); ++i) {
    for (std::size_t j = i + 1; j < pieces.size();) {
      std::vector<vec2> joined = merged(pieces[i], pieces[j], max_corners);
      if (joined.empty()) {
        ++j;
        continue;
      }
      pieces[i] = std::move(joined);
      pieces.erase(pieces.begin() + static_cast<std::ptrdiff_t>(j));
      j = i + 1;
    }
  }
  return pieces;
}

} // namespace bdg::genie
