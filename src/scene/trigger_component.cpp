// MIT License © 2026 Binary Dice Games
/// @file trigger_component.cpp
/// @brief Registers the TriggerComponent prototype.
#include "src/scene/trigger_component.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/editor/editor_icons.hpp"

namespace bdg::genie {

using namespace bdg::bison;

void register_trigger_component() {
  auto proto = dynamic_ptr{"TriggerComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("trigger"));
  register_shape_fields(*proto,
      {.kinds = {shape_kind::box, shape_kind::circle, shape_kind::polygon, shape_kind::spline},
          .area = true,
          .category = "Trigger",
          .description = "The sensor's area.",
          .color = 0x3CE6E6});
  proto->addField(
      "collision_layer"_rkey,
      field{
          std::string{},
          attr<DisplayName>("Collision Layer"),
          attr<Description>("The layer this is on, one of physics.layers in the project settings. Empty: "
                            "\"Default\", where tilemaps are too."),
          attr<Category>("Collision"), attr<Order>(20)});
  proto->addField(
      "collides_with"_rkey,
      field{
          std::string{},
          attr<DisplayName>("Collides With"),
          attr<Description>("Comma-separated layers this touches, e.g. \"Default, Enemy\". Empty: every one; "
                            "\"None\": nothing. Two objects touch when each one's list has the other's layer."),
          attr<Category>("Collision"), attr<Order>(21)});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Trigger Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Physics"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("trigger"), 35));
  (*proto)[dynamic::CLASS].addAttribute(attr<ViewportIcon>("Triggers"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Configures a Box2D sensor shape for the owning object. On enter/exit, "
                        "physics_manager calls on_enter/on_exit on both objects (bison method "
                        "calling) and publishes trigger_enter/trigger_exit through event_manager."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<trigger_component>("genie"_key, "TriggerComponent"_key));
}

} // namespace bdg::genie
