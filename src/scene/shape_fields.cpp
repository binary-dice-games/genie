// MIT License © 2026 Binary Dice Games
/// @file shape_fields.cpp
/// @brief Registers, reads and answers questions about the shape of a
///        component (spec/74_shapes/DESIGN.md sections 3.2 and 3.3).
#include "src/scene/shape_fields.hpp"

#include "src/editor/editor_icons.hpp"
#include "src/scene/object.hpp"
#include "src/scripting/script_attributes.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

constexpr std::pair<shape_kind, const char*> kKindNames[] = {{shape_kind::point, "Point"}, {shape_kind::box, "Box"},
    {shape_kind::circle, "Circle"}, {shape_kind::line, "Line"}, {shape_kind::polygon, "Polygon"},
    {shape_kind::spline, "Spline"}};

bool has_points(shape_kind kind) {
  return kind == shape_kind::line || kind == shape_kind::polygon || kind == shape_kind::spline;
}

float finite(float v) {
  return std::isfinite(v) ? v : 0.0f;
}

std::vector<float> flat(const std::vector<vec2>& points) {
  std::vector<float> out;
  out.reserve(points.size() * 2);
  for (vec2 p : points) {
    out.push_back(p.x);
    out.push_back(p.y);
  }
  return out;
}

// ── Script methods ──────────────────────────────────────────────────────────

shaped_component& shaped(dynamic& self) {
  return static_cast<shaped_component&>(self);
}

/// @brief The world position in parameter "position": 2 or 3 numbers.
vec3 position_param(const dynamic& params) {
  vec3 out;
  const auto read = [&](const auto& v) {
    if (v.size() > 0)
      out.x = static_cast<float>(v[0]);
    if (v.size() > 1)
      out.y = static_cast<float>(v[1]);
    if (v.size() > 2)
      out.z = static_cast<float>(v[2]);
  };
  if (const field* f = params.findField("position"_key)) {
    if (const auto* floats = f->get<std::vector<float>>())
      read(*floats);
    else if (const auto* ints = f->get<std::vector<int32_t>>()) // a list of whole numbers
      read(*ints);
  }
  return out;
}

template <class T>
dynamic value_of(T value) {
  dynamic r;
  r["value"_key] = std::move(value);
  return r;
}

dynamic value_of(vec3 v) {
  return value_of(std::vector<float>{v.x, v.y, v.z});
}

void add_method(dynamic& proto, key_t name, const char* label, std::vector<std::string> args, const char* description,
    method_fn fn) {
  proto.addMethod(name, method{std::move(fn), attr<DisplayName>(label), attr<ScriptArgs>(std::move(args)),
                            attr<Description>(description)});
}

void register_methods(dynamic& proto) {
  using strings = std::vector<std::string>;
  add_method(proto, "shape_contains"_rkey, "shape_contains", strings{"position:vec3"},
      "Whether a world position is inside the shape; False for one without an area. Params: \"position\" (vec3, or "
      "vec2 for height 0). Returns a bool.",
      [](dynamic& self, const dynamic& p) -> dynamic {
        const shaped_component& c = shaped(self);
        return value_of(c.shape().contains(c.to_shape(position_param(p))));
      });
  add_method(proto, "shape_closest"_rkey, "shape_closest", strings{"position:vec3"},
      "The position on the shape's outline nearest to a world position. Params: \"position\" (vec3). Returns a vec3.",
      [](dynamic& self, const dynamic& p) -> dynamic {
        const shaped_component& c = shaped(self);
        return value_of(c.from_shape(c.shape().closest(c.to_shape(position_param(p))).point));
      });
  add_method(proto, "shape_distance"_rkey, "shape_distance", strings{"position:vec3"},
      "How far along the outline its point nearest to a world position is, for shape_point() and "
      "shape_direction(). Params: \"position\" (vec3). Returns a float.",
      [](dynamic& self, const dynamic& p) -> dynamic {
        const shaped_component& c = shaped(self);
        return value_of(c.shape().closest(c.to_shape(position_param(p))).distance);
      });
  add_method(proto, "shape_length"_rkey, "shape_length", strings{},
      "The length of the shape's outline, before the object's scale. Returns a float.",
      [](dynamic& self, const dynamic&) -> dynamic { return value_of(shaped(self).shape().length()); });
  add_method(proto, "shape_point"_rkey, "shape_point", strings{"distance:float"},
      "The world position at a distance along the outline: clamped at the ends of an open one, going round a closed "
      "one. Params: \"distance\" (float, before the object's scale). Returns a vec3.",
      [](dynamic& self, const dynamic& p) -> dynamic {
        const shaped_component& c = shaped(self);
        return value_of(c.from_shape(c.shape().point_at(p.get_as<float>("distance"_key, 0.0f)).point));
      });
  add_method(proto, "shape_direction"_rkey, "shape_direction", strings{"distance:float"},
      "The direction of travel at a distance along the outline, of length 1. Params: \"distance\" (float). Returns a "
      "vec3.",
      [](dynamic& self, const dynamic& p) -> dynamic {
        const shaped_component& c = shaped(self);
        const vec2 d = c.shape().point_at(p.get_as<float>("distance"_key, 0.0f)).direction;
        const vec3 along = c.from_shape(d) - c.from_shape({});
        const float length = along.length();
        return value_of(length > 0.0f ? along * (1.0f / length) : vec3{1.0f, 0.0f, 0.0f});
      });
  add_method(proto, "shape_sample"_rkey, "shape_sample", strings{"u:float", "v:float"},
      "The position inside the shape (on its outline, for one without an area) for two random numbers from 0 to 1, "
      "evenly spread. Params: \"u\", \"v\" (float). Returns a vec3.",
      [](dynamic& self, const dynamic& p) -> dynamic {
        const shaped_component& c = shaped(self);
        return value_of(
            c.from_shape(c.shape().sample_area(p.get_as<float>("u"_key, 0.0f), p.get_as<float>("v"_key, 0.0f))));
      });
}

} // namespace

bool ShapeFields::offers(shape_kind kind) const {
  return std::find(options_.kinds.begin(), options_.kinds.end(), kind) != options_.kinds.end();
}

std::string shape_kind_name(shape_kind kind) {
  for (const auto& [k, name] : kKindNames)
    if (k == kind)
      return name;
  return {};
}

shape_kind shape_kind_of(key_t name) {
  for (const auto& [kind, text] : kKindNames)
    if (key_t{text}.id == name.id)
      return kind;
  return shape_kind::none;
}

const ShapeFields* shape_fields_of(key_t klass) {
  // Prototypes live for the process: the pointer stays valid.
  const dynamic_ptr proto = find_class_prototype("genie"_key, klass);
  return proto ? (*proto)[dynamic::CLASS].findAttribute<ShapeFields>() : nullptr;
}

void register_shape_fields(dynamic& proto, shape_field_options o) {
  const auto offers = [&](shape_kind kind) { return std::find(o.kinds.begin(), o.kinds.end(), kind) != o.kinds.end(); };
  Enum::table names;
  std::string list;
  const auto add_name = [&](const std::string& name) {
    names.emplace_back(name, static_cast<int32_t>(names.size()));
    list += (list.empty() ? "One of \"" : ", \"") + name + "\"";
  };
  for (shape_kind kind : o.kinds)
    add_name(shape_kind_name(kind));
  for (const std::string& name : o.extra)
    add_name(name);

  int32_t order = o.order;
  proto.addField("shape"_rkey,
      field{key_t{o.default_shape}, attr<DisplayName>("Shape"),
          attr<Description>(list + "." + (o.description.empty() ? "" : " " + o.description)),
          attr<Enum>(std::move(names)), attr<Category>(o.category), attr<Order>(order++)});
  if (offers(shape_kind::point) || offers(shape_kind::box) || offers(shape_kind::circle))
    proto.addField("offset"_rkey,
        field{std::vector<float>{0.0f, 0.0f}, attr<DisplayName>("Offset"),
            attr<Description>("Shape centre relative to the object origin, in the object's local space (scaled and "
                              "rotated with it). Use it when the origin is not the sprite's centre, e.g. an image "
                              "pivot at the feet. Shapes made of points have none."),
            attr<Category>(o.category), attr<Order>(order++)});
  if (offers(shape_kind::box)) {
    proto.addField("width"_rkey,
        field{o.width, attr<DisplayName>("Width"),
            attr<Description>("Box full width. Ignored unless shape is \"Box\"."), attr<Category>(o.category),
            attr<Order>(order++)});
    proto.addField("height"_rkey,
        field{o.height, attr<DisplayName>("Height"),
            attr<Description>("Box full height. Ignored unless shape is \"Box\"."), attr<Category>(o.category),
            attr<Order>(order++)});
  }
  if (offers(shape_kind::circle))
    proto.addField("radius"_rkey,
        field{o.radius, attr<DisplayName>("Radius"),
            attr<Description>("Circle radius. Ignored unless shape is \"Circle\"."), attr<Category>(o.category),
            attr<Order>(order++)});
  if (std::any_of(o.kinds.begin(), o.kinds.end(), has_points))
    proto.addField("points"_rkey,
        field{flat(o.points), attr<DisplayName>("Points"),
            attr<Description>("The corners of a Line or Polygon, or what a Spline goes through: x, y pairs in the "
                              "object's local space, at most 256. Drag them in the Scene view."),
            attr<Category>(o.category), attr<Order>(order++)});
  if (offers(shape_kind::spline) && !o.area)
    proto.addField("closed"_rkey,
        field{false, attr<DisplayName>("Closed"),
            attr<Description>("A Spline goes back to its first point and has an inside. Ignored for other shapes."),
            attr<Category>(o.category), attr<Order>(order++)});
  register_methods(proto);
  proto[dynamic::CLASS].addAttribute(attr<ShapeFields>(std::move(o)));
}

std::vector<std::pair<key_t, field>> shape_field_values(const shape_params& p) {
  std::vector<std::pair<key_t, field>> out;
  out.emplace_back("shape"_key, field{key_t{shape_kind_name(p.kind)}});
  if (has_points(p.kind)) {
    out.emplace_back("points"_key, field{flat(p.points)});
    if (p.kind == shape_kind::spline)
      out.emplace_back("closed"_key, field{p.closed});
    return out;
  }
  out.emplace_back("offset"_key, field{std::vector<float>{p.offset.x, p.offset.y}});
  if (p.kind == shape_kind::box) {
    out.emplace_back("width"_key, field{p.width});
    out.emplace_back("height"_key, field{p.height});
  } else if (p.kind == shape_kind::circle) {
    out.emplace_back("radius"_key, field{p.radius});
  }
  return out;
}

void shaped_component::update() const {
  if (!fields_)
    if (const field* klass = findField(key_t{dynamic::CLASS}); klass && klass->is<key_t>())
      fields_ = shape_fields_of(klass->as<key_t>());

  inputs now;
  now.name = cached_field_or<key_t>(*this, shape_field_, "shape"_key, key_t{});
  if (const field* f = cached_field(*this, shape_offset_field_, "offset"_key))
    if (const auto* v = f->get<std::vector<float>>(); v && v->size() >= 2) {
      now.numbers[0] = finite((*v)[0]);
      now.numbers[1] = finite((*v)[1]);
    }
  now.numbers[2] = finite(cached_field_or<float>(*this, width_field_, "width"_key, 0.0f));
  now.numbers[3] = finite(cached_field_or<float>(*this, height_field_, "height"_key, 0.0f));
  now.numbers[4] = finite(cached_field_or<float>(*this, radius_field_, "radius"_key, 0.0f));
  now.numbers[5] = finite(shape_line_length());
  now.closed = (fields_ && fields_->options().area) || cached_field_or<bool>(*this, closed_field_, "closed"_key, false);
  // Compared in place: the points are copied only when they changed.
  const std::vector<float>* points = nullptr;
  if (const field* f = cached_field(*this, points_field_, "points"_key))
    points = f->get<std::vector<float>>();
  const bool same_points = points ? *points == inputs_.points : inputs_.points.empty();
  if (revision_ != 0 && same_points && now.name.id == inputs_.name.id && now.closed == inputs_.closed &&
      std::equal(std::begin(now.numbers), std::end(now.numbers), std::begin(inputs_.numbers)))
    return;
  if (points)
    now.points = *points;

  shape_params p;
  p.kind = shape_kind_of(now.name);
  if (fields_ && !fields_->offers(p.kind)) {
    const auto& extra = fields_->options().extra;
    const bool is_extra = std::any_of(
        extra.begin(), extra.end(), [&](const std::string& name) { return key_t{name}.id == now.name.id; });
    p.kind = is_extra ? shape_kind::none : shape_kind_of(key_t{fields_->options().default_shape});
  }
  p.offset = {now.numbers[0], now.numbers[1]};
  p.width = now.numbers[2];
  p.height = now.numbers[3];
  p.radius = now.numbers[4];
  p.closed = now.closed;
  const size_t count = std::min(now.points.size() / 2, kMaxShapePoints);
  p.points.reserve(count);
  for (size_t i = 0; i < count; ++i)
    p.points.push_back({finite(now.points[2 * i]), finite(now.points[2 * i + 1])});
  if (p.kind == shape_kind::line && p.points.empty() && now.numbers[5] != 0.0f)
    p.points = {{0.0f, 0.0f}, {now.numbers[5], 0.0f}};
  shape_ = shape2d(std::move(p));
  inputs_ = std::move(now);
  ++revision_;
}

const shape2d& shaped_component::shape() const {
  update();
  return shape_;
}

std::uint32_t shaped_component::shape_revision() const {
  update();
  return revision_;
}

bool shaped_component::shape_upright() const {
  const object* obj = owner_object();
  return obj && plane_upright(*obj);
}

transform2d shaped_component::shape_transform() const {
  const object* obj = owner_object();
  return obj ? plane_transform(*obj, shape_upright()) : transform2d{};
}

float shaped_component::shape_across() const {
  const object* obj = owner_object();
  if (!obj)
    return 0.0f;
  return shape_upright() ? obj->world_transform().ty : height_of(*obj);
}

vec2 shaped_component::to_shape(vec3 position) const {
  const transform2d at = shape_transform();
  // Scaled to nothing, it is nowhere near anything.
  if (std::abs(at.m00 * at.m11 - at.m01 * at.m10) < 1e-12f)
    return {1e30f, 1e30f};
  return at.inverse().apply({position.x, shape_upright() ? -position.z : position.y});
}

vec3 shaped_component::from_shape(vec2 local) const {
  const vec2 p = shape_transform().apply(local);
  const float across = shape_across();
  return shape_upright() ? vec3{p.x, across, -p.y} : vec3{p.x, p.y, across};
}

} // namespace bdg::genie
