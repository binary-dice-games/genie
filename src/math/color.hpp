// MIT License © 2026 Binary Dice Games
/**
 * @file color.hpp
 * @brief RGB/RGBA color types used throughout genie's scene/render layers.
 */
#pragma once

namespace bdg::genie {

/**
 * @brief An RGB color, stored as three `float` components in `[0, 1]`.
 */
struct color3 {
  float r = 0.0f;
  float g = 0.0f;
  float b = 0.0f;

  friend color3 operator+(const color3& a, const color3& b) {
    return {a.r + b.r, a.g + b.g, a.b + b.b};
  }

  friend color3 operator-(const color3& a, const color3& b) {
    return {a.r - b.r, a.g - b.g, a.b - b.b};
  }

  friend color3 operator-(const color3& a) { return {-a.r, -a.g, -a.b}; }

  friend color3 operator*(const color3& a, const color3& b) {
    return {a.r * b.r, a.g * b.g, a.b * b.b};
  }

  friend color3 operator*(const color3& a, float s) {
    return {a.r * s, a.g * s, a.b * s};
  }

  friend color3 operator*(float s, const color3& a) { return a * s; }

  friend color3 operator/(const color3& a, const color3& b) {
    return {a.r / b.r, a.g / b.g, a.b / b.b};
  }

  friend color3 operator/(const color3& a, float s) {
    return {a.r / s, a.g / s, a.b / s};
  }

  color3& operator+=(const color3& o) {
    r += o.r;
    g += o.g;
    b += o.b;
    return *this;
  }

  color3& operator-=(const color3& o) {
    r -= o.r;
    g -= o.g;
    b -= o.b;
    return *this;
  }

  color3& operator*=(float s) {
    r *= s;
    g *= s;
    b *= s;
    return *this;
  }

  color3& operator/=(float s) {
    r /= s;
    g /= s;
    b /= s;
    return *this;
  }

  friend bool operator==(const color3& a, const color3& b) {
    return a.r == b.r && a.g == b.g && a.b == b.b;
  }

  friend bool operator!=(const color3& a, const color3& b) { return !(a == b); }
};

/**
 * @brief An RGBA color, stored as four `float` components in `[0, 1]`.
 */
struct color4 {
  float r = 0.0f;
  float g = 0.0f;
  float b = 0.0f;
  float a = 0.0f;

  friend color4 operator+(const color4& x, const color4& y) {
    return {x.r + y.r, x.g + y.g, x.b + y.b, x.a + y.a};
  }

  friend color4 operator-(const color4& x, const color4& y) {
    return {x.r - y.r, x.g - y.g, x.b - y.b, x.a - y.a};
  }

  friend color4 operator-(const color4& x) { return {-x.r, -x.g, -x.b, -x.a}; }

  friend color4 operator*(const color4& x, const color4& y) {
    return {x.r * y.r, x.g * y.g, x.b * y.b, x.a * y.a};
  }

  friend color4 operator*(const color4& x, float s) {
    return {x.r * s, x.g * s, x.b * s, x.a * s};
  }

  friend color4 operator*(float s, const color4& x) { return x * s; }

  friend color4 operator/(const color4& x, const color4& y) {
    return {x.r / y.r, x.g / y.g, x.b / y.b, x.a / y.a};
  }

  friend color4 operator/(const color4& x, float s) {
    return {x.r / s, x.g / s, x.b / s, x.a / s};
  }

  color4& operator+=(const color4& o) {
    r += o.r;
    g += o.g;
    b += o.b;
    a += o.a;
    return *this;
  }

  color4& operator-=(const color4& o) {
    r -= o.r;
    g -= o.g;
    b -= o.b;
    a -= o.a;
    return *this;
  }

  color4& operator*=(float s) {
    r *= s;
    g *= s;
    b *= s;
    a *= s;
    return *this;
  }

  color4& operator/=(float s) {
    r /= s;
    g /= s;
    b /= s;
    a /= s;
    return *this;
  }

  friend bool operator==(const color4& x, const color4& y) {
    return x.r == y.r && x.g == y.g && x.b == y.b && x.a == y.a;
  }

  friend bool operator!=(const color4& x, const color4& y) { return !(x == y); }
};

} // namespace bdg::genie
