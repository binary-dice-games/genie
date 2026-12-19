// MIT License © 2026 Binary Dice Games
/// @file tile_sprite_component.cpp
/// @brief Registers TileSpriteComponent (spec/56_scene_grid/DESIGN.md 3.5).
#include "src/scene/tile_sprite_component.hpp"

#include "src/editor/editor_icons.hpp"

namespace bdg::genie {

using namespace bdg::bison;

void register_tile_sprite_component() {
  auto proto = dynamic_ptr{"TileSpriteComponent"_rkey, {}};
  // A new tile sprite is one card, sorted as one object.
  proto->addField(
      "sort_per_tile"_rkey,
      field{
          false,
          attr<DisplayName>("Sort Per Tile"),
          attr<Description>("Off (the default): the tiles are one card standing on their bottom edge, sorted "
                            "as one object. On: each tile stands on its own row and sorts on its own (walls "
                            "made of tiles)."),
          attr<Category>("Tiles"), attr<Order>(3)});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Tile Sprite Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Rendering"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("tilemap"), 71));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
      "Upright tile art that moves freely with its object: props, facades, characters and vehicles built "
      "from tileset tiles. Never snapped to the scene grid; its collision tiles move with the object's "
      "rigidbody (spec/56_scene_grid)."));
  register_component_alias("TilemapComponent"_key);
  dynamic::addClass("genie"_key, std::move(proto), "TilemapComponent"_key,
      dynamic::make_factory<tile_sprite_component>("genie"_key, "TileSpriteComponent"_key));
}

} // namespace bdg::genie
