// MIT License © 2026 Binary Dice Games
/// @file light_gizmo.cpp
/// @brief World-space handle math of the light gizmos (see light_gizmo.hpp).
#include "src/imgui/light_gizmo.hpp"

#include <algorithm>
#include <cmath>

namespace bdg::genie {

namespace {

constexpr float kDegToRad = 0.017453292519943295f;
constexpr float kRadToDeg = 57.29577951308232f;
constexpr float kRadiusSnap = 10.0f;
constexpr float kAngleSnap = 5.0f;

vec2 rotated(vec2 v, float degrees) {
  const float c = std::cos(degrees * kDegToRad), s = std::sin(degrees * kDegToRad);
  return {v.x * c - v.y * s, v.x * s + v.y * c};
}

float snapped(float v, float step, bool snap) {
  return snap ? std::round(v / step) * step : v;
}

} // namespace

float signed_angle(vec2 from, vec2 to) {
  if (from.length() < 1e-6f || to.length() < 1e-6f)
    return 0.0f;
  return std::atan2(from.x * to.y - from.y * to.x, from.dot(to));
}

vec2 spot_handle_world(const spot_shape& shape, light_part part, float min_offset) {
  const float inner = std::min(shape.inner_radius, shape.outer_radius);
  switch (part) {
    case light_part::outer_radius:
      return shape.center + shape.forward * std::max(shape.outer_radius, min_offset);
    case light_part::inner_radius:
      return shape.center + shape.forward * std::max(inner, min_offset);
    case light_part::outer_angle:
      return shape.center + rotated(shape.forward, shape.outer_angle * 0.5f) * std::max(shape.outer_radius, min_offset);
    case light_part::inner_angle:
      return shape.center +
          rotated(shape.forward, shape.inner_angle * 0.5f) * std::max((inner + shape.outer_radius) * 0.5f, min_offset);
    case light_part::aim:
    case light_part::elevation:
    case light_part::none:
      break;
  }
  return shape.center;
}

spot_shape drag_spot_part(const spot_shape& start, light_part part, vec2 start_mouse, vec2 mouse, bool snap) {
  spot_shape out = start;
  const vec2 from_center = mouse - start.center;
  switch (part) {
    case light_part::outer_radius:
    case light_part::inner_radius: {
      const float moved = from_center.length() - (start_mouse - start.center).length();
      if (part == light_part::outer_radius) {
        out.outer_radius = std::max(snapped(start.outer_radius + moved, kRadiusSnap, snap), 0.0f);
        out.inner_radius = std::min(out.inner_radius, out.outer_radius);
      } else {
        out.inner_radius = std::clamp(snapped(start.inner_radius + moved, kRadiusSnap, snap), 0.0f, out.outer_radius);
      }
      break;
    }
    case light_part::outer_angle:
    case light_part::inner_angle: {
      const float full =
          std::clamp(snapped(2.0f * std::abs(signed_angle(start.forward, from_center)) * kRadToDeg, kAngleSnap, snap),
              0.0f, 360.0f);
      if (part == light_part::outer_angle) {
        out.outer_angle = full;
        out.inner_angle = std::min(out.inner_angle, full);
      } else {
        out.inner_angle = std::min(full, out.outer_angle);
      }
      break;
    }
    case light_part::aim:
    case light_part::elevation:
    case light_part::none:
      break;
  }
  return out;
}

vec2 sun_aim_world(const sun_shape& shape, float length) {
  return shape.origin + shape.forward * length;
}

vec2 sun_elevation_world(const sun_shape& shape, float radius) {
  return shape.origin + rotated(shape.forward, shape.elevation) * radius;
}

float drag_sun_elevation(const sun_shape& shape, vec2 mouse, bool snap) {
  const float degrees = signed_angle(shape.forward, mouse - shape.origin) * kRadToDeg;
  return std::clamp(snapped(degrees, kAngleSnap, snap), 0.0f, 90.0f);
}

float sun_aim_turn(vec2 origin, vec2 start_mouse, vec2 mouse) {
  return signed_angle(start_mouse - origin, mouse - origin);
}

} // namespace bdg::genie
