// MIT License © 2026 Binary Dice Games
/// @file vision_component.cpp
#include "src/scene/vision_component.hpp"
#include "src/scene/object.hpp"

#include "src/editor/editor_icons.hpp"
#include "src/scripting/script_attributes.hpp"

#include <string>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

void register_vision() {
  auto proto = dynamic_ptr{"VisionComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("vision"));
  auto add = [&](auto key, auto value, const char* name, const char* description, int order) {
    proto->addField(
        key, field{value, attr<DisplayName>(name), attr<Description>(description), attr<Category>("Sight"), attr<Order>(order)});
  };
  add("enabled"_rkey, true, "Enabled", "Closed eyes see nothing.", 0);
  add("range"_rkey, 400.0f, "Range", "How far the eye sees, in world units.", 1);
  add("fov"_rkey, 360.0f, "Field Of View",
      "Degrees around the object's local up that the eye sees; 360 = all around.", 2);
  add("near_radius"_rkey, 0.0f, "Near Radius", "Sensed within this distance whatever the facing.", 3);
  add("softness"_rkey, 0.0f, "Softness", "Soft edge of the drawn sight mask (0 = hard). Queries are hard-edged.", 4);
  add("occlusion_mask"_rkey, int32_t{1}, "Occlusion Mask", "Bit mask: occluders sharing a bit block this eye.", 5);
  add("channel"_rkey, int32_t{1}, "Channel", "Bit mask: who this eye belongs to (team, player).", 6);
  add("requires_light"_rkey, false, "Requires Light", "Also needs light at a point to see it.", 7);
  add("light_threshold"_rkey, 0.1f, "Light Threshold", "Least light level a Requires Light eye sees by.", 8);
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Vision Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Gameplay"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("camera"), 40));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("An eye: what it sees drives visibility queries, vision maps and sight effects."));
  dynamic::addClass("genie"_key, std::move(proto), "Component"_key,
      dynamic::make_factory<vision_component>("genie"_key, "VisionComponent"_key));
}

const sight_state& state_of(dynamic& self) {
  return static_cast<sight_target_component&>(self).state();
}

void register_sight_target() {
  auto proto = dynamic_ptr{"SightTargetComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("sight_target"));
  auto add = [&](auto key, auto value, const char* name, const char* description, int order) {
    proto->addField(
        key, field{value, attr<DisplayName>(name), attr<Description>(description), attr<Category>("Sight"), attr<Order>(order)});
  };
  add("channel"_rkey, int32_t{1}, "Channel", "Bit mask: which viewers count.", 0);
  add("hide_when_unseen"_rkey, false, "Hide When Unseen",
      "Draw the object and its children only while a viewer sees it.", 1);
  add("fade_time"_rkey, 0.15f, "Fade Time", "Seconds to fade in or out.", 2);
  add("grace_time"_rkey, 0.1f, "Grace Time", "Seconds it stays visible after the last sight of it.", 3);
  add("visible_threshold"_rkey, 0.0f, "Visible Threshold",
      "How much of it must be seen to count as visible: 0 any part, 0.5 half, 1 all of its floor point and footprint corners.", 4);

  using method_fn = dynamic (*)(dynamic&, const dynamic&);
  auto add_method = [&](const char* name, method_fn fn, const char* description) {
    register_key_name(hash(name), name);
    proto->addMethod(key_t{name},
        method{fn, attr<DisplayName>(name), attr<Description>(description), attr<ScriptArgs>(std::vector<std::string>{})});
  };
  add_method("is_visible", [](dynamic& self, const dynamic&) {
    dynamic r;
    r["value"_key] = state_of(self).visible;
    return r;
  }, "Whether a viewer sees the object. Returns a bool.");
  add_method("visibility", [](dynamic& self, const dynamic&) {
    dynamic r;
    r["value"_key] = state_of(self).visibility;
    return r;
  }, "Fraction of the object's sample points seen (0-1).");
  add_method("was_seen", [](dynamic& self, const dynamic&) {
    dynamic r;
    r["value"_key] = state_of(self).ever_seen;
    return r;
  }, "Whether it was ever seen. Returns a bool.");
  add_method("last_seen_time", [](dynamic& self, const dynamic&) {
    dynamic r;
    r["value"_key] = static_cast<float>(state_of(self).last_seen_time);
    return r;
  }, "Sight clock seconds when last seen; -1 if never.");
  add_method("last_seen_position", [](dynamic& self, const dynamic&) {
    dynamic r;
    const vec2 p = state_of(self).last_seen_position;
    r["value"_key] = std::vector<float>{p.x, p.y};
    return r;
  }, "World position [x, y] where it was last seen.");

  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Sight Target Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Gameplay"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("trigger"), 20));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Tracks whether this object is seen; can hide it while it is not."));
  dynamic::addClass("genie"_key, std::move(proto), "Component"_key,
      dynamic::make_factory<sight_target_component>("genie"_key, "SightTargetComponent"_key));
}

} // namespace

float sight_alpha(const object& obj) {
  float alpha = 1.0f;
  for (const object* cur = &obj; cur;) {
    if (const auto* target =
            dynamic_cast<const sight_target_component*>(cur->find_component("SightTargetComponent"_key))) {
      if (target->hide_when_unseen() && target->state().evaluated)
        alpha = std::min(alpha, target->state().alpha);
    }
    const auto ud = std::dynamic_pointer_cast<object_parent>(cur->getUserdata());
    cur = ud ? ud->parent : nullptr;
  }
  return alpha;
}

void register_vision_components() {
  register_vision();
  register_sight_target();
}

} // namespace bdg::genie
