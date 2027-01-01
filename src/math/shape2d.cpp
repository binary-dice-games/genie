// MIT License © 2026 Binary Dice Games
/// @file shape2d.cpp
/// @brief Geometry of points, boxes, circles, lines, polygons and splines.
#include "src/math/shape2d.hpp"

#include "src/math/polygon.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace bdg::genie {

namespace {

constexpr float kTau = 6.28318530717958647692f;
constexpr int kCircleSegments = 48;
/// A point this close to an edge is on it.
constexpr float kOnEdge = 1e-3f;

/// @brief Without points that repeat the one before (or, closed, the first).
std::vector<vec2> distinct(const std::vector<vec2>& points, bool closed) {
  std::vector<vec2> out;
  for (vec2 p : points)
    if (out.empty() || (p - out.back()).length() > 1e-4f)
      out.push_back(p);
  while (closed && out.size() > 1 && (out.front() - out.back()).length() <= 1e-4f)
    out.pop_back();
  return out;
}

/// @brief One section of a centripetal Catmull-Rom spline, from `p[1]` to
///        `p[2]` (Barry and Goldman's form).
struct spline_section {
  vec2 p[4];
  float t[4];

  spline_section(vec2 a, vec2 b, vec2 c, vec2 d) : p{a, b, c, d} {
    t[0] = 0.0f;
    for (int i = 1; i < 4; ++i)
      t[i] = t[i - 1] + std::max(std::sqrt((p[i] - p[i - 1]).length()), 1e-4f);
  }

  /// @param f  0 at `p[1]`, 1 at `p[2]`.
  vec2 at(float f) const {
    const float s = t[1] + (t[2] - t[1]) * f;
    const auto mix = [&](vec2 a, vec2 b, int i, int j) { return a + (b - a) * ((s - t[i]) / (t[j] - t[i])); };
    const vec2 a1 = mix(p[0], p[1], 0, 1), a2 = mix(p[1], p[2], 1, 2), a3 = mix(p[2], p[3], 2, 3);
    return mix(mix(a1, a2, 0, 2), mix(a2, a3, 1, 3), 1, 2);
  }

  /// @brief Appends the curve after @p from up to and including @p to.
  void flatten(float from, float to, vec2 a, vec2 b, int depth, std::vector<vec2>& out) const {
    bool flat = depth >= 2;
    for (float f : {0.25f, 0.5f, 0.75f})
      flat = flat && segment_distance2(at(from + (to - from) * f), a, b) <= shape2d::kFlatness * shape2d::kFlatness;
    if (flat || depth >= 8) {
      out.push_back(b);
      return;
    }
    const float middle = 0.5f * (from + to);
    const vec2 m = at(middle);
    flatten(from, middle, a, m, depth + 1, out);
    flatten(middle, to, m, b, depth + 1, out);
  }
};

std::vector<vec2> flattened_spline(const std::vector<vec2>& p, bool closed) {
  const size_t n = p.size();
  if (n < 3)
    return p;
  std::vector<vec2> out{p[0]};
  const size_t sections = closed ? n : n - 1;
  for (size_t i = 0; i < sections; ++i) {
    const vec2 b = p[i], c = p[(i + 1) % n];
    // Past an open end the curve goes on as it came.
    const vec2 a = i > 0 ? p[i - 1] : closed ? p[n - 1] : b * 2.0f - c;
    const vec2 d = closed || i + 2 < n ? p[(i + 2) % n] : c * 2.0f - b;
    spline_section(a, b, c, d).flatten(0.0f, 1.0f, b, c, 0, out);
  }
  if (closed)
    out.pop_back(); // the first point again
  return out;
}

} // namespace

shape2d::shape2d(shape_params params) : params_(std::move(params)) {
  params_.width = std::max(params_.width, 0.0f);
  params_.height = std::max(params_.height, 0.0f);
  params_.radius = std::max(params_.radius, 0.0f);
  const vec2 c = params_.offset;
  switch (params_.kind) {
    case shape_kind::none:
      return;
    case shape_kind::point:
      path_ = {c};
      break;
    case shape_kind::box: {
      const vec2 h{0.5f * params_.width, 0.5f * params_.height};
      path_ = {{c.x - h.x, c.y - h.y}, {c.x + h.x, c.y - h.y}, {c.x + h.x, c.y + h.y}, {c.x - h.x, c.y + h.y}};
      closed_ = true;
      area_ = h.x > 0.0f && h.y > 0.0f;
      break;
    }
    case shape_kind::circle:
      closed_ = true;
      area_ = params_.radius > 0.0f;
      length_ = kTau * params_.radius;
      bounds_ = {{c.x - params_.radius, c.y - params_.radius}, {c.x + params_.radius, c.y + params_.radius}};
      return;
    case shape_kind::line:
      path_ = distinct(params_.points, false);
      break;
    case shape_kind::polygon:
      path_ = distinct(params_.points, true);
      closed_ = path_.size() >= 3;
      break;
    case shape_kind::spline: {
      const std::vector<vec2> points = distinct(params_.points, params_.closed);
      closed_ = params_.closed && points.size() >= 3;
      path_ = flattened_spline(points, closed_);
      break;
    }
  }
  if (path_.empty())
    path_ = {vec2{}};
  if (closed_ && params_.kind != shape_kind::box) {
    const float area = signed_area(path_);
    area_ = std::abs(area) > 1e-6f;
    reversed_ = area < 0.0f;
  }
  measure();
}

void shape2d::measure() {
  bounds_ = {path_[0], path_[0]};
  for (vec2 p : path_) {
    bounds_.min = {std::min(bounds_.min.x, p.x), std::min(bounds_.min.y, p.y)};
    bounds_.max = {std::max(bounds_.max.x, p.x), std::max(bounds_.max.y, p.y)};
  }
  const size_t sides = closed_ ? path_.size() : path_.size() - 1;
  starts_.reserve(sides);
  for (size_t i = 0; i < sides; ++i) {
    starts_.push_back(length_);
    length_ += (path_[(i + 1) % path_.size()] - path_[i]).length();
  }
}

outline_point shape2d::on_segment(size_t i, vec2 point) const {
  outline_point out;
  out.point = point;
  const vec2 a = path_[i];
  const vec2 along = path_[(i + 1) % path_.size()] - a;
  const float length = along.length();
  if (length > 0.0f)
    out.direction = along / length;
  const vec2 right{-out.direction.y, out.direction.x};
  out.normal = closed_ && !reversed_ ? -right : right;
  out.distance = starts_[i] + (point - a).length();
  return out;
}

bool shape2d::contains(vec2 p) const {
  if (!area_)
    return false;
  const vec2 d = p - params_.offset;
  switch (params_.kind) {
    case shape_kind::box:
      return std::abs(d.x) <= 0.5f * params_.width && std::abs(d.y) <= 0.5f * params_.height;
    case shape_kind::circle:
      return d.dot(d) <= params_.radius * params_.radius;
    default:
      if (!(p.x >= bounds_.min.x - kOnEdge && p.x <= bounds_.max.x + kOnEdge && p.y >= bounds_.min.y - kOnEdge &&
              p.y <= bounds_.max.y + kOnEdge))
        return false;
      return ring_contains(path_, p) || (closest(p).point - p).length() <= kOnEdge;
  }
}

float shape2d::depth(vec2 p) const {
  if (!area_)
    return 0.0f;
  const vec2 d = p - params_.offset;
  switch (params_.kind) {
    case shape_kind::box:
      return std::max(std::min(0.5f * params_.width - std::abs(d.x), 0.5f * params_.height - std::abs(d.y)), 0.0f);
    case shape_kind::circle:
      return std::max(params_.radius - d.length(), 0.0f);
    default:
      if (!bounds_.contains(p) || !ring_contains(path_, p))
        return 0.0f;
      return (closest(p).point - p).length();
  }
}

outline_point shape2d::point_at(float distance) const {
  if (params_.kind == shape_kind::none)
    return {};
  if (!std::isfinite(distance))
    distance = 0.0f;
  if (length_ > 0.0f) {
    if (closed_) {
      distance = std::fmod(distance, length_);
      if (distance < 0.0f)
        distance += length_;
    } else {
      distance = std::clamp(distance, 0.0f, length_);
    }
  }
  if (params_.kind == shape_kind::circle) {
    const float angle = params_.radius > 0.0f ? distance / params_.radius : 0.0f;
    const vec2 n{std::cos(angle), std::sin(angle)};
    return {params_.offset + n * params_.radius, {-n.y, n.x}, n, params_.radius > 0.0f ? distance : 0.0f};
  }
  if (starts_.empty())
    return {path_[0], {1.0f, 0.0f}, {}, 0.0f};
  size_t i = static_cast<size_t>(std::upper_bound(starts_.begin(), starts_.end(), distance) - starts_.begin());
  i = i > 0 ? i - 1 : 0;
  const vec2 a = path_[i];
  const vec2 along = path_[(i + 1) % path_.size()] - a;
  const float side = along.length();
  outline_point out = on_segment(i, side > 0.0f ? a + along * std::min((distance - starts_[i]) / side, 1.0f) : a);
  out.distance = length_ > 0.0f ? distance : 0.0f;
  return out;
}

outline_point shape2d::closest(vec2 p) const {
  if (params_.kind == shape_kind::none)
    return {};
  if (params_.kind == shape_kind::circle) {
    const vec2 d = p - params_.offset;
    if (d.length() < 1e-6f) {
      outline_point out = point_at(0.0f);
      out.normal = {};
      return out;
    }
    float angle = std::atan2(d.y, d.x);
    if (angle < 0.0f)
      angle += kTau;
    return point_at(std::min(angle * params_.radius, std::nextafter(length_, 0.0f)));
  }
  if (starts_.empty())
    return {path_[0], {1.0f, 0.0f}, {}, 0.0f};
  size_t best = 0;
  float best_distance = std::numeric_limits<float>::max();
  for (size_t i = 0; i < starts_.size(); ++i) {
    const float d = segment_distance2(p, path_[i], path_[(i + 1) % path_.size()]);
    if (d < best_distance) {
      best_distance = d;
      best = i;
    }
  }
  return on_segment(best, closest_point_on_segment(p, path_[best], path_[(best + 1) % path_.size()]));
}

const std::vector<vec2>& shape2d::triangles() const {
  if (!lazy_.triangles_done) {
    lazy_.triangles_done = true;
    if (area_ && !crosses_itself())
      lazy_.triangles = triangulate(path_);
    float sum = 0.0f;
    for (size_t i = 0; i + 2 < lazy_.triangles.size(); i += 3) {
      sum += std::abs(signed_area({&lazy_.triangles[i], 3}));
      lazy_.areas.push_back(sum);
    }
  }
  return lazy_.triangles;
}

vec2 shape2d::sample_area(float u, float v) const {
  if (!area_)
    return sample_edge(u).point;
  if (params_.kind == shape_kind::box)
    return params_.offset + vec2{(u - 0.5f) * params_.width, (v - 0.5f) * params_.height};
  if (params_.kind == shape_kind::circle) {
    // The root spreads points evenly by area; they would crowd the centre.
    const float r = params_.radius * std::sqrt(u);
    return params_.offset + vec2{std::cos(kTau * v), std::sin(kTau * v)} * r;
  }
  const std::vector<vec2>& corners = triangles();
  if (corners.empty())
    return sample_edge(u).point;
  const std::vector<float>& areas = lazy_.areas;
  const float at = u * areas.back();
  const size_t i = std::min(
      static_cast<size_t>(std::upper_bound(areas.begin(), areas.end(), at) - areas.begin()), areas.size() - 1);
  // What is left of u inside the triangle is even again.
  const float before = i > 0 ? areas[i - 1] : 0.0f;
  const float s = std::sqrt(std::clamp((at - before) / std::max(areas[i] - before, 1e-12f), 0.0f, 1.0f));
  const vec2 a = corners[3 * i], b = corners[3 * i + 1], c = corners[3 * i + 2];
  return a * (1.0f - s) + b * (s * (1.0f - v)) + c * (s * v);
}

std::vector<vec2> shape2d::outline() const {
  if (params_.kind != shape_kind::circle)
    return path_;
  std::vector<vec2> out;
  for (int i = 0; i < kCircleSegments; ++i) {
    const float a = kTau * static_cast<float>(i) / kCircleSegments;
    out.push_back(params_.offset + vec2{std::cos(a), std::sin(a)} * params_.radius);
  }
  return out;
}

bool shape2d::crosses_itself() const {
  if (!closed_ || params_.kind == shape_kind::box || params_.kind == shape_kind::circle)
    return false;
  if (lazy_.crosses < 0)
    lazy_.crosses = ring_crosses_itself(path_) ? 1 : 0;
  return lazy_.crosses == 1;
}

const std::vector<std::vector<vec2>>& shape2d::convex_pieces() const {
  if (!lazy_.pieces_done) {
    lazy_.pieces_done = true;
    if (area_ && params_.kind == shape_kind::box)
      lazy_.pieces = {path_};
    else if (area_ && params_.kind == shape_kind::circle)
      lazy_.pieces = genie::convex_pieces(outline());
    else if (area_ && !crosses_itself())
      lazy_.pieces = genie::convex_pieces(path_);
  }
  return lazy_.pieces;
}

shape_params converted_shape(const shape_params& from, shape_kind to) {
  shape_params out = from;
  out.kind = to;
  if (to == from.kind || to == shape_kind::none || from.kind == shape_kind::none)
    return out;
  if (from.kind == shape_kind::point) { // no size to keep: one that can be seen
    constexpr float kSize = 64.0f;
    return converted_shape({.kind = shape_kind::box, .offset = from.offset, .width = kSize, .height = kSize}, to);
  }
  const auto from_points = [](shape_kind k) {
    return k == shape_kind::line || k == shape_kind::polygon || k == shape_kind::spline;
  };
  const rect box = shape2d(from).bounds();
  const vec2 centre = (box.min + box.max) * 0.5f;
  const vec2 size = box.max - box.min;
  if (!from_points(to)) {
    out.offset = centre;
    if (to == shape_kind::box) {
      out.width = size.x;
      out.height = size.y;
    } else if (to == shape_kind::circle) {
      out.radius = 0.5f * std::max(size.x, size.y);
    }
    return out;
  }
  if (from_points(from.kind)) {
    // A line has no third corner for an area: one beside its middle.
    if (to == shape_kind::polygon && from.points.size() == 2) {
      const vec2 a = from.points[0], b = from.points[1];
      const vec2 along = b - a;
      out.points.push_back((a + b) * 0.5f + vec2{-along.y, along.x} * 0.5f);
    }
    return out;
  }
  if (to == shape_kind::line) {
    out.points = {{box.min.x, centre.y}, {box.max.x, centre.y}};
    return out;
  }
  out.points.clear();
  if (from.kind == shape_kind::circle) {
    for (int i = 0; i < 8; ++i)
      out.points.push_back(centre + vec2{std::cos(kTau * i / 8), std::sin(kTau * i / 8)} * from.radius);
  } else {
    out.points = {box.min, {box.max.x, box.min.y}, box.max, {box.min.x, box.max.y}};
  }
  out.closed = true;
  return out;
}

} // namespace bdg::genie
