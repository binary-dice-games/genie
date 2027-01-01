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
  register_shape_fields(*proto,
      {.kinds = {shape_kind::box, shape_kind::circle, shape_kind::polygon, shape_kind::spline},
          .area = true,
          .category = "Terrain",
          .description = "The cells whose centre is inside have the cost.",
          .color = 0xE6B428});
  proto->addField(
      "cost_multiplier"_rkey,
      field{
          float{1.0f},
          attr<DisplayName>("Cost Multiplier"),
          attr<Description>("Multiplies traversal cost of every grid cell this shape covers, "
                            "applied at bake time. <1.0 = cheaper (\"road\"), >1.0 = pricier "
                            "(\"rough terrain\"). Overlapping zones take the max, not the product."),
          attr<Category>("Terrain"), attr<Order>(10)});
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
