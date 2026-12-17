// MIT License © 2026 Binary Dice Games
/// @file alpha_trace.cpp
#include "src/editor/alpha_trace.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <utility>

namespace bdg::genie {

namespace {

using lattice_point = std::pair<int, int>;

float shoelace(const std::vector<vec2>& pts) {
  float s = 0.0f;
  for (size_t i = 0; i < pts.size(); ++i) {
    const vec2& p = pts[i];
    const vec2& q = pts[(i + 1) % pts.size()];
    s += p.x * q.y - q.x * p.y;
  }
  return s;
}

float distance_to_segment(vec2 p, vec2 a, vec2 b) {
  const vec2 e = b - a;
  const float len2 = e.x * e.x + e.y * e.y;
  float t = len2 > 0.0f ? ((p.x - a.x) * e.x + (p.y - a.y) * e.y) / len2 : 0.0f;
  t = std::clamp(t, 0.0f, 1.0f);
  const vec2 d = a + e * t - p;
  return std::sqrt(d.x * d.x + d.y * d.y);
}

/// Douglas-Peucker on the open run @p pts[first..last]; marks kept points.
void simplify_run(const std::vector<vec2>& pts, size_t first, size_t last, float tolerance, std::vector<bool>& keep) {
  if (last <= first + 1)
    return;
  float worst = 0.0f;
  size_t at = first;
  for (size_t i = first + 1; i < last; ++i) {
    const float d = distance_to_segment(pts[i], pts[first], pts[last]);
    if (d > worst) {
      worst = d;
      at = i;
    }
  }
  if (worst > tolerance) {
    keep[at] = true;
    simplify_run(pts, first, at, tolerance, keep);
    simplify_run(pts, at, last, tolerance, keep);
  }
}

std::vector<vec2> simplify_closed(const std::vector<vec2>& loop, float tolerance) {
  if (loop.size() < 4)
    return loop;
  // Split at the vertex farthest from the first so both halves are open runs.
  size_t far = 0;
  float best = -1.0f;
  for (size_t i = 1; i < loop.size(); ++i) {
    const vec2 d = loop[i] - loop[0];
    const float d2 = d.x * d.x + d.y * d.y;
    if (d2 > best) {
      best = d2;
      far = i;
    }
  }
  std::vector<vec2> doubled(loop.begin(), loop.end());
  doubled.push_back(loop[0]);
  std::vector<bool> keep(doubled.size(), false);
  keep[0] = keep[far] = keep.back() = true;
  simplify_run(doubled, 0, far, tolerance, keep);
  simplify_run(doubled, far, doubled.size() - 1, tolerance, keep);
  std::vector<vec2> out;
  for (size_t i = 0; i + 1 < doubled.size(); ++i)
    if (keep[i])
      out.push_back(doubled[i]);
  return out;
}

} // namespace

std::vector<vec2> trace_alpha(
    const uint8_t* rgba, int width, int height, int stride, float threshold, float tolerance) {
  if (!rgba || width <= 0 || height <= 0)
    return {};
  const int cutoff = static_cast<int>(std::ceil(std::clamp(threshold, 0.0f, 1.0f) * 255.0f));
  auto opaque = [&](int x, int y) {
    return x >= 0 && y >= 0 && x < width && y < height && rgba[static_cast<size_t>(y) * stride + x * 4 + 3] >= std::max(cutoff, 1);
  };

  // Directed boundary edges, clockwise around opaque pixels (+y down).
  std::multimap<lattice_point, lattice_point> outgoing;
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x) {
      if (!opaque(x, y))
        continue;
      if (!opaque(x, y - 1))
        outgoing.emplace(lattice_point{x, y}, lattice_point{x + 1, y});
      if (!opaque(x + 1, y))
        outgoing.emplace(lattice_point{x + 1, y}, lattice_point{x + 1, y + 1});
      if (!opaque(x, y + 1))
        outgoing.emplace(lattice_point{x + 1, y + 1}, lattice_point{x, y + 1});
      if (!opaque(x - 1, y))
        outgoing.emplace(lattice_point{x, y + 1}, lattice_point{x, y});
    }

  std::vector<vec2> best;
  float best_area = 0.0f;
  while (!outgoing.empty()) {
    const lattice_point start = outgoing.begin()->first;
    std::vector<vec2> loop;
    lattice_point at = start;
    do {
      auto it = outgoing.find(at);
      if (it == outgoing.end())
        break;
      loop.push_back({static_cast<float>(at.first), static_cast<float>(at.second)});
      at = it->second;
      outgoing.erase(it);
    } while (at != start);
    const float area = shoelace(loop);
    if (area > best_area) { // outer loops are clockwise (positive); holes negative
      best_area = area;
      best = std::move(loop);
    }
  }
  if (best.empty())
    return {};
  // Drop collinear staircase points first so the simplifier works on corners.
  std::vector<vec2> corners;
  for (size_t i = 0; i < best.size(); ++i) {
    const vec2 prev = best[(i + best.size() - 1) % best.size()];
    const vec2 next = best[(i + 1) % best.size()];
    const vec2 d0 = best[i] - prev;
    const vec2 d1 = next - best[i];
    if (d0.x * d1.y - d0.y * d1.x != 0.0f)
      corners.push_back(best[i]);
  }
  std::vector<vec2> out = simplify_closed(corners, std::max(tolerance, 0.0f));
  return out.size() >= 3 ? out : std::vector<vec2>{};
}

} // namespace bdg::genie
