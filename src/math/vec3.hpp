// MIT License © 2026 Binary Dice Games
/**
 * @file vec3.hpp
 * @brief 3D vector type: a point of the scene grid, `x` sideways, `y` depth
 *        on the floor, `z` height (spec/56_scene_grid/DESIGN.md 3.2).
 */
#pragma once

#include <cmath>

#include "src/math/vec2.hpp"

namespace bdg::genie {

/**
 * @brief A 3D vector (or point), stored as three `float` components.
 */
struct vec3 {
  float x = 0.0f;
  float y = 0.0f;
  float z = 0.0f;

  /// @brief `(x, y)`: the point on the floor.
  vec2 xy() const { return {x, y}; }

  friend vec3 operator+(const vec3& a, const vec3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
  friend vec3 operator-(const vec3& a, const vec3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
  friend vec3 operator-(const vec3& a) { return {-a.x, -a.y, -a.z}; }
  friend vec3 operator*(const vec3& a, float s) { return {a.x * s, a.y * s, a.z * s}; }
  friend vec3 operator*(float s, const vec3& a) { return a * s; }

  friend bool operator==(const vec3& a, const vec3& b) { return a.x == b.x && a.y == b.y && a.z == b.z; }
  friend bool operator!=(const vec3& a, const vec3& b) { return !(a == b); }

  /// @brief Dot product.
  float dot(const vec3& o) const { return x * o.x + y * o.y + z * o.z; }

  /// @brief Euclidean length (magnitude) of the vector.
  float length() const { return std::sqrt(dot(*this)); }
};

} // namespace bdg::genie
