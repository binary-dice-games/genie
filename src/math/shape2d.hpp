// MIT License © 2026 Binary Dice Games
/**
 * @file shape2d.hpp
 * @brief genie::shape2d -- a point, box, circle, line, polygon or spline, and
 *        what areas and paths are asked (spec/74_shapes/DESIGN.md section 3.1).
 */
#pragma once

#include "src/math/rect.hpp"
#include "src/math/vec2.hpp"

#include <cstdint>
#include <vector>

namespace bdg::genie {

/// @brief What a `shape2d` is; `none` contains nothing and has no outline.
enum class shape_kind : uint8_t { none, point, box, circle, line, polygon, spline };

/// @brief What defines a shape. Each kind reads its own members only.
struct shape_params {
  shape_kind kind = shape_kind::none;
  vec2 offset;               ///< Point, box, circle: the centre.
  float width = 0.0f;        ///< Box: full extents.
  float height = 0.0f;
  float radius = 0.0f;       ///< Circle.
  std::vector<vec2> points;  ///< Line, polygon, spline.
  bool closed = false;       ///< Spline: joins its ends.

  friend bool operator==(const shape_params&, const shape_params&) = default;
};

/// @brief A place on a shape's outline.
struct outline_point {
  vec2 point;
  vec2 direction{1.0f, 0.0f}; ///< Unit direction of travel.
  vec2 normal;                ///< Unit, outward; an open outline's right-hand side. Zero where undefined.
  float distance = 0.0f;      ///< Along the outline.
};

/**
 * @brief An area or a path, in its own space. Immutable; build a new one to
 *        change it. Not safe to share between threads (it computes lazily).
 *
 * Negative sizes count as 0. Outlines of boxes start at the smallest corner,
 * of circles at +x; both run from +x toward +y. A point, or a shape without
 * extent, has an outline of length 0.
 */
class shape2d {
 public:
  shape2d() = default;
  explicit shape2d(shape_params params);

  const shape_params& params() const { return params_; }
  shape_kind kind() const { return params_.kind; }

  /// @brief Whether it encloses an area.
  bool has_area() const { return area_; }
  /// @brief Whether the outline ends where it starts.
  bool closed() const { return closed_; }
  rect bounds() const { return bounds_; }

  /// @brief Whether @p p is inside or on the edge; false without an area.
  bool contains(vec2 p) const;
  /// @brief How far @p p is inside the edge; 0 outside and without an area.
  float depth(vec2 p) const;

  /// @brief The length of the outline.
  float length() const { return length_; }
  /// @brief The outline at @p distance from its start: clamped to the ends of
  ///        an open outline, wrapped on a closed one.
  outline_point point_at(float distance) const;
  /// @brief The outline point nearest to @p p. Its normal is zero in the
  ///        exact centre of a circle.
  outline_point closest(vec2 p) const;

  /// @brief The point for two numbers in [0, 1), even by area. Without an
  ///        area, or when the outline crosses itself: `sample_edge(u)`.
  vec2 sample_area(float u, float v) const;
  /// @brief The outline point for a number in [0, 1), even by length.
  outline_point sample_edge(float u) const { return point_at(u * length_); }

  /// @brief Points to draw: a closed outline does not repeat the first one.
  std::vector<vec2> outline() const;
  /// @brief Whether a polygon's or closed spline's outline crosses itself.
  bool crosses_itself() const;
  /// @brief The area as convex polygons of at most 8 corners; none without an
  ///        area or when the outline crosses itself.
  const std::vector<std::vector<vec2>>& convex_pieces() const;

  /// @brief Flattened splines stay this close to the curve.
  static constexpr float kFlatness = 0.25f;

 private:
  void measure();
  outline_point on_segment(size_t i, vec2 point) const;
  const std::vector<vec2>& triangles() const;

  shape_params params_;
  bool area_ = false;
  bool closed_ = false;
  bool reversed_ = false; ///< Outward is the right-hand side.
  float length_ = 0.0f;
  rect bounds_;
  std::vector<vec2> path_;    ///< The outline's corners; empty for a circle.
  std::vector<float> starts_; ///< Distance at which each side of `path_` starts.

  struct lazy {
    bool triangles_done = false;
    bool pieces_done = false;
    int8_t crosses = -1;
    std::vector<vec2> triangles;
    std::vector<float> areas; ///< Running sum per triangle.
    std::vector<std::vector<vec2>> pieces;
  };
  mutable lazy lazy_;
};

/// @brief @p from as a shape of kind @p to of about the same size and place
///        (the editor's change of kind). Box and circle fit around points.
shape_params converted_shape(const shape_params& from, shape_kind to);

} // namespace bdg::genie
