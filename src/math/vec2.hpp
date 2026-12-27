// MIT License © 2026 Binary Dice Games
/**
 * @file vec2.hpp
 * @brief 2D vector type used throughout genie's math/scene layers.
 */
#pragma once

#include <cmath>
#include <cstddef>

namespace bdg::genie {

/**
 * @brief A 2D vector (or point), stored as two `float` components.
 */
struct vec2 {
  float x = 0.0f;
  float y = 0.0f;

  friend vec2 operator+(const vec2& a, const vec2& b) {
    return {a.x + b.x, a.y + b.y};
  }

  friend vec2 operator-(const vec2& a, const vec2& b) {
    return {a.x - b.x, a.y - b.y};
  }

  friend vec2 operator-(const vec2& a) { return {-a.x, -a.y}; }

  friend vec2 operator*(const vec2& a, const vec2& b) {
    return {a.x * b.x, a.y * b.y};
  }

  friend vec2 operator*(const vec2& a, float s) { return {a.x * s, a.y * s}; }

  friend vec2 operator*(float s, const vec2& a) { return a * s; }

  friend vec2 operator/(const vec2& a, const vec2& b) {
    return {a.x / b.x, a.y / b.y};
  }

  friend vec2 operator/(const vec2& a, float s) { return {a.x / s, a.y / s}; }

  vec2& operator+=(const vec2& o) {
    x += o.x;
    y += o.y;
    return *this;
  }

  vec2& operator-=(const vec2& o) {
    x -= o.x;
    y -= o.y;
    return *this;
  }

  vec2& operator*=(float s) {
    x *= s;
    y *= s;
    return *this;
  }

  vec2& operator/=(float s) {
    x /= s;
    y /= s;
    return *this;
  }

  friend bool operator==(const vec2& a, const vec2& b) {
    return a.x == b.x && a.y == b.y;
  }

  friend bool operator!=(const vec2& a, const vec2& b) { return !(a == b); }

  /// @brief Dot product.
  float dot(const vec2& o) const { return x * o.x + y * o.y; }

  /// @brief Euclidean length (magnitude) of the vector.
  float length() const { return std::sqrt(dot(*this)); }

  /// @brief Unit-length copy of this vector. Undefined for a zero vector.
  vec2 normalized() const {
    float len = length();
    return {x / len, y / len};
  }
};

} // namespace bdg::genie
