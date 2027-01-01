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
  register_shape_fields(*proto,
      {.kinds = {shape_kind::box, shape_kind::circle, shape_kind::polygon, shape_kind::spline},
          .area = true,
          .category = "Obstacle",
          .description = "The cells whose centre is inside are blocked.",
          .color = 0xF06464});
  proto->addField(
      "blocking"_rkey,
      field{
          true,
          attr<DisplayName>("Blocking"),
          attr<Description>("Whether this obstacle currently blocks navigation. Flip directly (e.g. "
                            "a door sets this false on open, true on close) -- read once per "
                            "nav_manager tick, no command/request-id indirection needed."),
          attr<Category>("Obstacle"), attr<Order>(10)});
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
