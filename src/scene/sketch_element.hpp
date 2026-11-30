// MIT License © 2026 Binary Dice Games
/**
 * @file sketch_element.hpp
 * @brief genie::sketch_element -- one drawn element of a sketch layer,
 *        registered "SketchElement" in the "genie" bison namespace
 *        (spec/32_sketch_layer/DESIGN.md section 3.2).
 *
 * A plain record, deliberately not an `object`: no components, pose, physics or
 * Hierarchy row. Numeric vectors follow the engine's vector-field convention
 * (`std::vector<float>` fields): `"origin"`/`"size"` are 2 floats, `"points"`
 * is a flat `[x0, y0, x1, y1, ...]` list, colors are 4 floats. `"cells"` is a
 * flat `std::vector<int32_t>` of 10-value chunks `[cx, cy, w0..w7]` where
 * `w0..w7` pack the chunk's 16 rows of 16 bits (row `2k` in the low half of
 * `wk`, row `2k+1` in the high half).
 */
#pragma once

#include "src/math/color.hpp"
#include "src/math/vec2.hpp"
#include "src/sketch/sketch_cells.hpp"
#include "src/sketch/sketch_geometry.hpp"

#include "src/bison/bison_object.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace bdg::genie {

/// @brief Per-element and per-layer limits (DESIGN 3.4).
struct sketch_limits {
  static constexpr std::size_t kMaxElements = 5000;
  static constexpr std::size_t kMaxPoints = 2000;
  static constexpr std::size_t kMaxCells = 20000;
  static constexpr std::size_t kMaxText = 500;
  static constexpr std::size_t kMaxName = 80;
  static constexpr std::size_t kMaxDescription = 2000;
};

/// @brief Fill styles of an area element.
enum class sketch_fill_style { None, Solid, Hachure, CrossHatch };
/// @brief Stroke dash styles.
enum class sketch_stroke_style { Solid, Dashed, Dotted };

/**
 * @brief One sketch element. See the file comment for the field encoding.
 *
 * Fields (registered by `register_sketch_element()`): identity (`"id"`,
 * `"order"`, `"group"`), shape (`"kind"`, `"origin"`, `"angle"`, `"size"`,
 * `"points"`, `"closed"`, `"cell_size"`, `"cells"`, `"corners"`), style
 * (`"stroke_color"`, `"fill_color"`, `"fill_style"`, `"stroke_width"`,
 * `"stroke_style"`, `"roughness"`, `"opacity"`, `"seed"`), text/symbol
 * (`"text"`, `"font_size"`, `"symbol"`, `"tint"`) and meaning (`"name"`,
 * `"description"`, `"tags"`, `"role"`, `"notes"`, `"show_label"`).
 */
class sketch_element : public bison::cloneable_dynamic<sketch_element> {
 public:
  explicit sketch_element(bison::dynamic&& base) : cloneable_dynamic(std::move(base)) {}

  int32_t id() const { return get_as<int32_t>(bison::key_t{"id"}, 0); }
  int32_t order() const { return get_as<int32_t>(bison::key_t{"order"}, 0); }
  int32_t group() const { return get_as<int32_t>(bison::key_t{"group"}, 0); }
  std::string name() const { return get_as<std::string>(bison::key_t{"name"}, std::string{}); }
  std::string role() const { return get_as<std::string>(bison::key_t{"role"}, std::string{}); }

  /// @brief The element kind (defaults to Rectangle for an unknown key).
  sketch_kind kind() const;
  /// @brief Sets `"kind"`.
  void set_kind(sketch_kind k);

  vec2 origin() const;
  void set_origin(vec2 v);
  vec2 size() const;
  void set_size(vec2 v);

  /// @brief `"points"` decoded (local to origin).
  std::vector<vec2> points() const;
  /// @brief Replaces `"points"`; truncated to `sketch_limits::kMaxPoints`.
  void set_points(const std::vector<vec2>& pts);

  /// @brief `"cells"` decoded into a mask.
  cell_set cells() const;
  /// @brief Replaces `"cells"` from @p cells.
  void set_cells(const cell_set& cells);

  color4 stroke_color() const;
  color4 fill_color() const;
  void set_stroke_color(const color4& c);
  void set_fill_color(const color4& c);

  sketch_fill_style fill_style() const;
  sketch_stroke_style stroke_style() const;
  /// @brief 0 Architect, 1 Artist, 2 Cartoonist.
  int roughness() const;

  /// @brief Geometry snapshot for the spatial queries in `sketch_geometry.hpp`.
  sketch_shape to_shape() const;

  /// @brief Truncates over-limit fields (points, cells, text, name,
  ///        description, notes) in place. Returns true if anything changed.
  bool clamp_limits();
};

/// @brief Packs a cell mask into the flat `"cells"` encoding (cell_set order).
std::vector<int32_t> encode_cells(const cell_set& cells);
/// @brief Inverse of `encode_cells()`; malformed trailing values are ignored.
cell_set decode_cells(const std::vector<int32_t>& values);

/// @brief Registers `"SketchElement"` in the "genie" bison namespace.
void register_sketch_element();

} // namespace bdg::genie
