// MIT License © 2026 Binary Dice Games
/**
 * @file shape_fields.hpp
 * @brief The one way a component has a shape: a group of fields registered
 *        with one call and read as a `shape2d`
 *        (spec/74_shapes/DESIGN.md section 3.2).
 *
 * A component derives from `shaped_component` and its registration calls
 * `register_shape_fields()`. That gives it the fields, the script methods
 * ("shape_contains", ...), the viewport gizmo and the Inspector group.
 */
#pragma once

#include "src/math/shape2d.hpp"
#include "src/math/transform2d.hpp"
#include "src/math/vec3.hpp"
#include "src/scene/component.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace bdg::genie {

/// @brief What a component's shape may be.
struct shape_field_options {
  /// Offered kinds, in the order the Inspector lists them.
  std::vector<shape_kind> kinds;
  /// Further values of "shape" that are not shapes, such as "Sprite".
  std::vector<std::string> extra;
  std::string default_shape = "Box";
  float width = 1.0f;
  float height = 1.0f;
  float radius = 0.5f;
  std::vector<vec2> points;
  /// The component needs an area: a spline is always closed, without a field.
  bool area = false;
  /// "shape" has this Inspector order, the others follow it.
  int32_t order = 0;
  std::string category = "Shape";
  std::string description; ///< Of "shape".
  std::uint32_t color = 0xFFFFFF; ///< Of the gizmo, 0xRRGGBB.
};

/// @brief Class attribute of every component with shape fields: how the
///        gizmo and the Inspector find them.
class ShapeFields : public bison::attribute {
 public:
  explicit ShapeFields(shape_field_options options) : options_(std::move(options)) {}
  const shape_field_options& options() const { return options_; }
  bool offers(shape_kind kind) const;

 private:
  shape_field_options options_;
};

/// @brief Points beyond this many are ignored.
inline constexpr size_t kMaxShapePoints = 256;

/// @brief The value of "shape" for @p kind ("Box", ...); empty for `none`.
std::string shape_kind_name(shape_kind kind);
/// @brief The kind named @p name; `none` for any other name.
shape_kind shape_kind_of(bison::key_t name);

/// @brief Adds the shape fields and script methods to @p proto, the prototype
///        of a `shaped_component`.
void register_shape_fields(bison::dynamic& proto, shape_field_options options);

/// @brief The `ShapeFields` of component class @p klass, or null.
const ShapeFields* shape_fields_of(bison::key_t klass);

/// @brief The fields that make @p comp the shape @p params, as field name and
///        value; only those its kind reads. For editor commands.
std::vector<std::pair<bison::key_t, bison::field>> shape_field_values(const shape_params& params);

/**
 * @brief Base of the components that have a shape.
 *
 * The shape is a value inside the component: nothing refers to it from
 * elsewhere, and it moves, turns and scales with the object.
 */
class shaped_component : public component {
 public:
  explicit shaped_component(bison::dynamic&& base) : component(std::move(base)) {}

  /// @brief The shape in the object's space, rebuilt when a field changed
  ///        since the last call. `kind()` is `none` for an extra value
  ///        ("Sprite"); a name the class does not offer is its default.
  const shape2d& shape() const;
  /// @brief Changes whenever `shape()` does.
  std::uint32_t shape_revision() const;

  /// @brief Maps the shape's space to the scene plane: the object's
  ///        `plane_transform()`, unless the component anchors its shape.
  virtual transform2d shape_transform() const;
  /// @brief What `shape_transform()` leaves out: the height above the floor,
  ///        or the depth row of an upright shape.
  virtual float shape_across() const;
  /// @brief Whether the shape is a way the object moves along: its open
  ///        outline starts at the object, where the gizmo has no handle.
  virtual bool shape_starts_at_object() const { return false; }
  /// @brief Whether the direction of a closed outline means something, and is
  ///        drawn; that of an open one always is.
  virtual bool shape_has_direction() const { return false; }
  /// @brief Whether the shape stands upright: `plane_upright()`, unless the
  ///        component lies on the ground by itself.
  virtual bool shape_upright() const;
  /// @brief The length of a `Line` without points, along local +X: how a
  ///        component older than "points" gave it. 0 = none.
  virtual float shape_line_length() const { return 0.0f; }

  /// @brief @p position, a world position as a pose has it, in the shape's
  ///        space.
  vec2 to_shape(vec3 position) const;
  /// @brief The world position of @p local.
  vec3 from_shape(vec2 local) const;

 private:
  struct inputs {
    bison::key_t name;
    float numbers[6] = {};
    bool closed = false;
    std::vector<float> points;
    friend bool operator==(const inputs&, const inputs&) = default;
  };
  void update() const;

  mutable bison::field_cache shape_field_;
  mutable bison::field_cache shape_offset_field_;
  mutable bison::field_cache width_field_;
  mutable bison::field_cache height_field_;
  mutable bison::field_cache radius_field_;
  mutable bison::field_cache points_field_;
  mutable bison::field_cache closed_field_;
  mutable const ShapeFields* fields_ = nullptr;
  mutable inputs inputs_;
  mutable shape2d shape_;
  mutable std::uint32_t revision_ = 0;
};

} // namespace bdg::genie
