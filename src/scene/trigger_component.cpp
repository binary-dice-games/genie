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
  proto->addField(
      "shape"_rkey,
      field{
          "Box"_key,
          attr<DisplayName>("Shape"),
          attr<Description>("One of \"Box\", \"Circle\"."),
          attr<Enum>(Enum::table{{"Box", 0}, {"Circle", 1}}),
          attr<Category>("Trigger"), attr<Order>(0)});
  proto->addField(
      "width"_rkey,
      field{
          float{1.0f},
          attr<DisplayName>("Width"),
          attr<Description>("Box full width. Ignored unless shape is \"Box\"."),
          attr<Category>("Trigger"), attr<Order>(1)});
  proto->addField(
      "height"_rkey,
      field{
          float{1.0f},
          attr<DisplayName>("Height"),
          attr<Description>("Box full height. Ignored unless shape is \"Box\"."),
          attr<Category>("Trigger"), attr<Order>(2)});
  proto->addField(
      "radius"_rkey,
      field{
          float{0.5f},
          attr<DisplayName>("Radius"),
          attr<Description>("Circle radius. Ignored unless shape is \"Circle\"."),
          attr<Category>("Trigger"), attr<Order>(3)});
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
