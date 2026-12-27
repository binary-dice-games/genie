// MIT License © 2026 Binary Dice Games
/// @file occluder_component.cpp
/// @brief Registers the OccluderComponent prototype and builds its edges.
#include "src/scene/occluder_component.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scripting/script_attributes.hpp"

#include <algorithm>
#include <cmath>

namespace bdg::genie {

using namespace bdg::bison;

occluder_source occluder_component::source() const {
  const key_t k = get_as<key_t>("source"_key, "Auto"_key);
  if (k.id == "Footprint"_key.id)
    return occluder_source::Footprint;
  if (k.id == "Image"_key.id)
    return occluder_source::Image;
  return occluder_source::Auto;
}

namespace {

const sprite_component* sibling_sprite(const object& owner) {
  return owner.component_as<sprite_component>();
}

} // namespace

occluder_source occluder_component::resolved_source(const object& owner) const {
  const occluder_source s = source();
  if (s != occluder_source::Auto)
    return s;
  return sibling_sprite(owner) && image_occluder_ ? occluder_source::Image : occluder_source::Footprint;
}

occluder_outline_inputs occluder_component::outline_inputs(const object& owner) const {
  using kind = occluder_outline_inputs::kind;
  occluder_outline_inputs in;
  switch (resolved_source(owner)) {
  case occluder_source::Auto:
    break;
  case occluder_source::Footprint: {
    float width = footprint_width();
    if (width <= 0.0f) {
      if (const sprite_component* sprite = sibling_sprite(owner))
        width = sprite->width();
    }
    const float depth = footprint_depth();
    if (!(width > 0.0f) || !(depth > 0.0f))
      break;
    vec2 c{0.0f, 0.0f};
    if (const auto* pose = owner.component_as<pose_component>())
      c = pose->sort_offset();
    in = {kind::Footprint, {c.x, c.y, width * 0.5f, depth * 0.5f}};
    break;
  }
  case occluder_source::Image: {
    const sprite_component* sprite = sibling_sprite(owner);
    if (!sprite || !image_occluder_ || image_pixel_size_.x <= 0.0f || image_pixel_size_.y <= 0.0f)
      break;
    const vec2 pivot = sprite->pivot();
    const vec2 image = image_pixel_size_;
    const float width = sprite->width(), height = sprite->height();
    if (image_occluder_->shape == atlas_collider::kind::Box) {
      const rect& b = image_occluder_->box;
      in = {kind::ImageBox, {b.min.x, b.min.y, b.max.x, b.max.y, image.x, image.y, pivot.x, pivot.y, width, height}};
    } else {
      const vec2 c = image_occluder_->centre;
      in = {kind::ImageCircle,
          {c.x, c.y, image_occluder_->radius, 0.0f, image.x, image.y, pivot.x, pivot.y, width, height}};
    }
    break;
  }
  }
  return in;
}

std::vector<vec2> occluder_outline(const occluder_outline_inputs& in) {
  using kind = occluder_outline_inputs::kind;
  const float* v = in.at;
  if (in.shape == kind::None)
    return {};
  if (in.shape == kind::Footprint) {
    const float cx = v[0], cy = v[1], hw = v[2], hd = v[3];
    return {{cx - hw, cy - hd}, {cx + hw, cy - hd}, {cx + hw, cy + hd}, {cx - hw, cy + hd}};
  }
  // Image pixels -> the drawn quad's local space, like any image point.
  std::vector<vec2> px;
  if (in.shape == kind::ImageBox) {
    px = {{v[0], v[1]}, {v[2], v[1]}, {v[2], v[3]}, {v[0], v[3]}};
  } else {
    // A circle is a polygon in image pixels, so a stretched sprite stretches it.
    constexpr int kSides = 24;
    for (int i = 0; i < kSides; ++i) {
      const float a = 6.28318530718f * static_cast<float>(i) / kSides;
      px.push_back({v[0] + std::cos(a) * v[2], v[1] + std::sin(a) * v[2]});
    }
  }
  const vec2 image{v[4], v[5]}, pivot{v[6], v[7]}, size{v[8], v[9]};
  std::vector<vec2> out;
  out.reserve(px.size());
  for (const vec2& p : px)
    out.push_back(image_point_local({p.x / image.x, p.y / image.y}, pivot, size));
  return out;
}

void occluder_component::set_image_occluder(std::optional<atlas_occluder> image, vec2 pixel_size) {
  image_occluder_ = std::move(image);
  image_pixel_size_ = pixel_size;
}

bool occluder_component::append_edges(const object& owner, int polygon_id, std::vector<occlusion::edge>& out) const {
  if (!enabled())
    return false;
  std::vector<vec2> pts = local_points(owner);
  if (pts.size() < 3)
    return false;
  const transform2d world = owner.world_transform();
  for (vec2& p : pts)
    p = world.apply(p);
  const size_t before = out.size();
  occlusion::append_closed(out, std::move(pts), polygon_id, light_mask());
  return out.size() != before;
}

void register_occluder_component() {
  auto proto = dynamic_ptr{"OccluderComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("occluder"));
  proto->addField(
      "enabled"_rkey,
      field{true, attr<DisplayName>("Enabled"),
          attr<Description>("Whether this shape blocks light. Scripts switch it, e.g. to open a door."),
          attr<Category>("Occlusion"), attr<Order>(0)});
  proto->addField(
      "source"_rkey,
      field{"Auto"_key, attr<DisplayName>("Source"),
          attr<Description>("Where the shape comes from. \"Auto\": the shown image's occluder when it has one, "
                            "else a footprint. \"Footprint\": a rectangle centred on the object's floor point. "
                            "\"Image\": the box or circle drawn on the image in the atlas's sprite preview, read as "
                            "a top view of the ground."),
          attr<Enum>(Enum::table{{"Auto", 0}, {"Footprint", 2}, {"Image", 3}}),
          attr<Category>("Occlusion"), attr<Order>(1)});
  proto->addField(
      "light_mask"_rkey,
      field{int32_t{1}, attr<DisplayName>("Light Mask"),
          attr<Description>("Bit mask: blocks only lights whose Occlusion Mask shares a bit with it."),
          attr<Category>("Occlusion"), attr<Order>(2)});
  proto->addField(
      "footprint_width"_rkey,
      field{float{0.0f}, attr<DisplayName>("Footprint Width"),
          attr<Description>("\"Footprint\" source: width in world units; 0 uses the sprite's width."),
          attr<Range>(0.0, 100000.0), attr<Category>("Occlusion"), attr<Order>(3)});
  proto->addField(
      "footprint_depth"_rkey,
      field{float{8.0f}, attr<DisplayName>("Footprint Depth"),
          attr<Description>("\"Footprint\" source: thickness along the ground's y axis, centred on the floor point."),
          attr<Range>(0.0, 100000.0), attr<Category>("Occlusion"), attr<Order>(4)});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Occluder Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Rendering"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("block"), 30));
  (*proto)[dynamic::CLASS].addAttribute(attr<ViewportIcon>("Occluders"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("A shape in the ground plane that blocks light from lights with Blocked By Occluders on."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<occluder_component>("genie"_key, "OccluderComponent"_key));
}

} // namespace bdg::genie
