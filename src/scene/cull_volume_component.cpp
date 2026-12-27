// MIT License © 2026 Binary Dice Games
/// @file cull_volume_component.cpp
#include "src/scene/cull_volume_component.hpp"

#include "src/editor/editor_icons.hpp"
#include "src/scene/object.hpp"
#include "src/scripting/script_attributes.hpp"

#include <string>
#include <utility>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

vec3 read_vec3(const field* f, vec3 fallback) {
  const auto* v = f ? f->get<std::vector<float>>() : nullptr;
  return v && v->size() >= 3 ? vec3{(*v)[0], (*v)[1], (*v)[2]} : fallback;
}

void register_cull_volume() {
  auto proto = dynamic_ptr{"CullVolumeComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("cull_volume"));
  proto->addField("enabled"_rkey,
      field{true, attr<DisplayName>("Enabled"),
          attr<Description>("Whether the volume hides anything. Switching it fades over Fade Time."),
          attr<Category>("Cull Volume"), attr<Order>(0)});
  proto->addField("mode"_rkey,
      field{"Exclude"_rkey, attr<DisplayName>("Mode"),
          attr<Description>("Exclude hides what is inside the box, Include hides what is outside it. With several "
                            "Include volumes, what is in any of them shows; Exclude wins over Include."),
          attr<Enum>(Enum::table{{"Exclude", 0}, {"Include", 1}}), attr<Category>("Cull Volume"), attr<Order>(1)});
  proto->addField("size"_rkey,
      field{std::vector<float>{128.0f, 128.0f, 96.0f}, attr<DisplayName>("Size"),
          attr<Description>("Extent (x, y, z) in world units. The box is always aligned with the world axes; the "
                            "object's rotation and scale have no effect. A tile or object is inside when its "
                            "centre is: floors at their level, walls and standing objects half a cell higher."),
          attr<Category>("Cull Volume"), attr<Order>(2)});
  proto->addField("offset"_rkey,
      field{std::vector<float>{0.0f, 0.0f, 0.0f}, attr<DisplayName>("Offset"),
          attr<Description>("Moves the box from where it stands: centred on the object in x and y, its bottom at "
                            "the object's height."),
          attr<Category>("Cull Volume"), attr<Order>(3)});
  proto->addField("scope"_rkey,
      field{"Scene"_rkey, attr<DisplayName>("Scope"),
          attr<Description>("Scene affects every layer but the screen-space ones, Layer only the volume's own."),
          attr<Enum>(Enum::table{{"Scene", 0}, {"Layer", 1}}), attr<Category>("Cull Volume"), attr<Order>(4)});
  proto->addField("fade_time"_rkey,
      field{0.25f, attr<DisplayName>("Fade Time"),
          attr<Description>("Seconds for a full fade, in or out; 0 switches at once."),
          attr<Category>("Cull Volume"), attr<Order>(5)});

  proto->addMethod("set_enabled"_rkey,
      method{[](dynamic& self, const dynamic& p) -> dynamic {
               static_cast<cull_volume_component&>(self).set_enabled(
                   p.get_as<bool>("enabled"_key, true), p.get_as<float>("fade_time"_key, -1.0f));
               return dynamic{};
             },
          attr<DisplayName>("set_enabled"),
          attr<ScriptArgs>(std::vector<std::string>{"enabled:bool", "fade_time:float"}),
          attr<Description>("Switch the volume. Params: \"enabled\" (bool), optional \"fade_time\" (float, seconds "
                            "for this change only; 0 = at once, absent or negative = the Fade Time field).")});
  proto->addMethod("weight"_rkey,
      method{[](dynamic& self, const dynamic&) -> dynamic {
               dynamic r;
               r["value"_key] = static_cast<cull_volume_component&>(self).weight();
               return r;
             },
          attr<DisplayName>("weight"), attr<ScriptArgs>(std::vector<std::string>{}),
          attr<Description>("How far the volume's effect has faded in (0-1).")});
  proto->addMethod("contains"_rkey,
      method{[](dynamic& self, const dynamic& p) -> dynamic {
               dynamic r;
               r["value"_key] = static_cast<cull_volume_component&>(self).box().contains(
                   {p.get_as<float>("x"_key, 0.0f), p.get_as<float>("y"_key, 0.0f), p.get_as<float>("z"_key, 0.0f)});
               return r;
             },
          attr<DisplayName>("contains"), attr<ScriptArgs>(std::vector<std::string>{"x:float", "y:float", "z:float"}),
          attr<Description>("Whether a world point is in the box, enabled or not. Params: \"x\", \"y\", \"z\" "
                            "(float). Returns a bool.")});

  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Cull Volume Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Rendering"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("cull_volume"), 35));
  (*proto)[dynamic::CLASS].addAttribute(attr<ViewportIcon>("Cull Volumes"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("A box that hides the tiles and objects inside (or outside) it while enabled, such as a "
                        "roof while the player is in the house. Game views only."));
  dynamic::addClass("genie"_key, std::move(proto), "Component"_key,
      dynamic::make_factory<cull_volume_component>("genie"_key, "CullVolumeComponent"_key));
}

void register_cull_target() {
  auto proto = dynamic_ptr{"CullTargetComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("cull_target"));
  proto->addField("response"_rkey,
      field{"Together"_rkey, attr<DisplayName>("Response"),
          attr<Description>("Together: cull volumes test the object and all its children at this object's position, "
                            "as one. Ignore: volumes never hide them."),
          attr<Enum>(Enum::table{{"Together", 0}, {"Ignore", 1}}), attr<Category>("Cull Volume"), attr<Order>(0)});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Cull Target Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Rendering"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("cull_volume"), 15));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("How cull volumes treat this object and its children: as one thing, or not at all."));
  dynamic::addClass("genie"_key, std::move(proto), "Component"_key,
      dynamic::make_factory<cull_target_component>("genie"_key, "CullTargetComponent"_key));
}

} // namespace

vec3 cull_volume_component::size() const {
  return read_vec3(cached_field(*this, size_field_, "size"_key), {128.0f, 128.0f, 96.0f});
}

vec3 cull_volume_component::offset() const {
  return read_vec3(cached_field(*this, offset_field_, "offset"_key), {});
}

cull_box cull_volume_component::box() const {
  vec3 at = offset();
  if (object* obj = owner_object()) {
    const transform2d world = obj->world_transform();
    at = at + vec3{world.tx, world.ty, height_of(*obj)};
  }
  const vec3 s = size();
  // Not "s <= 0": a NaN contains nothing either.
  if (!(s.x > 0.0f && s.y > 0.0f && s.z > 0.0f))
    return {at, at};
  return {{at.x - s.x * 0.5f, at.y - s.y * 0.5f, at.z}, {at.x + s.x * 0.5f, at.y + s.y * 0.5f, at.z + s.z}};
}

bool cull_volume_component::in_effect() const {
  if (!enabled())
    return false;
  const object* obj = owner_object();
  return !obj || visible_in_tree(*obj);
}

void cull_volume_component::set_enabled(bool enabled, float fade_time) {
  *ensured_field(*this, enabled_field_, "enabled"_key) = enabled;
  fade_.once_time = fade_time >= 0.0f ? fade_time : -1.0f;
  fade_.once_enabled = enabled;
}

void register_cull_volume_components() {
  register_cull_volume();
  register_cull_target();
}

} // namespace bdg::genie
