// MIT License © 2026 Binary Dice Games
/// @file nav_blocking_component.cpp
/// @brief Registers the NavBlockingComponent prototype.
#include "src/scene/nav_blocking_component.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/editor/editor_icons.hpp"

namespace bdg::genie {

using namespace bdg::bison;

void register_nav_blocking_component() {
  auto proto = dynamic_ptr{"NavBlockingComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("nav_blocking"));
  proto->addField(
      "shape"_rkey,
      field{
          "Box"_key,
          attr<DisplayName>("Shape"),
          attr<Description>("One of \"Box\", \"Circle\"."),
          attr<Enum>(Enum::table{{"Box", 0}, {"Circle", 1}}),
          attr<Category>("Obstacle"), attr<Order>(0)});
  proto->addField(
      "width"_rkey,
      field{
          float{1.0f},
          attr<DisplayName>("Width"),
          attr<Description>("Box full width. Ignored unless shape is \"Box\"."),
          attr<Category>("Obstacle"), attr<Order>(1)});
  proto->addField(
      "height"_rkey,
      field{
          float{1.0f},
          attr<DisplayName>("Height"),
          attr<Description>("Box full height. Ignored unless shape is \"Box\"."),
          attr<Category>("Obstacle"), attr<Order>(2)});
  proto->addField(
      "radius"_rkey,
      field{
          float{0.5f},
          attr<DisplayName>("Radius"),
          attr<Description>("Circle radius. Ignored unless shape is \"Circle\"."),
          attr<Category>("Obstacle"), attr<Order>(3)});
  proto->addField(
      "blocking"_rkey,
      field{
          true,
          attr<DisplayName>("Blocking"),
          attr<Description>("Whether this obstacle currently blocks navigation. Flip directly (e.g. "
                            "a door sets this false on open, true on close) -- read once per "
                            "nav_manager tick, no command/request-id indirection needed."),
          attr<Category>("Obstacle"), attr<Order>(4)});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Nav Blocking Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Navigation"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("block"), 20));
  (*proto)[dynamic::CLASS].addAttribute(attr<ViewportIcon>("Navigation"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Marks the owning object as a dynamic navigation obstacle (door, enemy, "
                        "...) -- nav_manager marks/unmarks the grid cells it covers as blocked "
                        "every tick, without a full bake."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<nav_blocking_component>("genie"_key, "NavBlockingComponent"_key));
}

} // namespace bdg::genie
