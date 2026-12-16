// MIT License © 2026 Binary Dice Games
/// @file nav_terrain_component.cpp
/// @brief Registers the NavTerrainComponent prototype.
#include "src/scene/nav_terrain_component.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/editor/editor_icons.hpp"

namespace bdg::genie {

using namespace bdg::bison;

void register_nav_terrain_component() {
  auto proto = dynamic_ptr{"NavTerrainComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("nav_terrain"));
  proto->addField(
      "shape"_rkey,
      field{
          "Box"_key,
          attr<DisplayName>("Shape"),
          attr<Description>("One of \"Box\", \"Circle\"."),
          attr<Enum>(Enum::table{{"Box", 0}, {"Circle", 1}}),
          attr<Category>("Terrain"), attr<Order>(0)});
  proto->addField(
      "width"_rkey,
      field{
          float{1.0f},
          attr<DisplayName>("Width"),
          attr<Description>("Box full width. Ignored unless shape is \"Box\"."),
          attr<Category>("Terrain"), attr<Order>(1)});
  proto->addField(
      "height"_rkey,
      field{
          float{1.0f},
          attr<DisplayName>("Height"),
          attr<Description>("Box full height. Ignored unless shape is \"Box\"."),
          attr<Category>("Terrain"), attr<Order>(2)});
  proto->addField(
      "radius"_rkey,
      field{
          float{0.5f},
          attr<DisplayName>("Radius"),
          attr<Description>("Circle radius. Ignored unless shape is \"Circle\"."),
          attr<Category>("Terrain"), attr<Order>(3)});
  proto->addField(
      "cost_multiplier"_rkey,
      field{
          float{1.0f},
          attr<DisplayName>("Cost Multiplier"),
          attr<Description>("Multiplies traversal cost of every grid cell this shape covers, "
                            "applied at bake time. <1.0 = cheaper (\"road\"), >1.0 = pricier "
                            "(\"rough terrain\"). Overlapping zones take the max, not the product."),
          attr<Category>("Terrain"), attr<Order>(4)});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Nav Terrain Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Navigation"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("terrain"), 20));
  (*proto)[dynamic::CLASS].addAttribute(attr<ViewportIcon>("Navigation"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Authors a navigation terrain-cost zone (road vs. rough terrain) by "
                        "placing a shaped object -- rasterized by nav_manager::bake() into the "
                        "grid cells' terrain_cost, the same way rigidbody_component shapes are "
                        "rasterized into blocked cells."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<nav_terrain_component>("genie"_key, "NavTerrainComponent"_key));
}

} // namespace bdg::genie
