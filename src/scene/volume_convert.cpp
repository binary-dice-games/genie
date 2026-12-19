// MIT License © 2026 Binary Dice Games
/// @file volume_convert.cpp
#include "src/scene/volume_convert.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/scene/camera_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/tilemap_component.hpp"

namespace bdg::genie {

using namespace bdg::bison;

bool convert_side_scroller(scene& sc, const tileset_lookup& tileset_of) {
  // Check every tilemap before anything changes, and find the cell height.
  float height = sc.cell_size();
  bool sized = false, supported = true;
  sc.for_each_component<tilemap_component>("TilemapComponent"_key, [&](layer&, object&, tilemap_component& map) {
    if (map.tile_sprite())
      return; // free upright art: not part of the grid
    const tileset_asset* ts = tileset_of ? tileset_of(map) : nullptr;
    const tile_grid grid = map.grid(ts ? ts : map.cached_tileset());
    supported = supported && grid.orientation() == tile_orientation::Orthogonal;
    if (!sized && grid.cell_size().y > 0.0f) {
      height = grid.cell_size().y;
      sized = true;
    }
  });
  if (!supported)
    return false;

  sc["cell_size"_key] = height;
  sc["physics_plane"_key] = key_t{"Vertical"};
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    lyr.for_each_descendant([&](object& obj) {
      // Positions are local and heights add up over parents, so each
      // object converts on its own.
      if (auto* pose = dynamic_cast<pose_component*>(obj.find_component("PoseComponent"_key))) {
        const vec3 at = pose->position();
        pose->set_position(at.x, 0.0f, at.z - at.y);
      }
      if (auto* cam = dynamic_cast<camera_component*>(obj.find_component("CameraComponent"_key)))
        (*cam)["view_pitch"_key] = key_t{"Side"};

      auto* map = dynamic_cast<tilemap_component*>(obj.find_component("TilemapComponent"_key));
      if (!map || map->tile_sprite())
        return; // a tile sprite moves with its pose like any object
      std::vector<tile_coord> cells;
      std::vector<int32_t> ids;
      map->for_each_chunk([&](tile_coord chunk, const int32_t* values) {
        for (int32_t i = 0; i < kTileChunkCells; ++i) {
          if (!values[i])
            continue;
          cells.push_back(
              {chunk.x * kTileChunkSize + i % kTileChunkSize, chunk.y * kTileChunkSize + i / kTileChunkSize});
          ids.push_back(values[i]);
        }
      });
      (*map)["volume"_key] = true;
      map->set_tiles(cells, std::vector<int32_t>(cells.size(), 0));
      for (size_t i = 0; i < cells.size(); ++i)
        map->set_tiles({{cells[i].x, 0}}, {ids[i]}, std::nullopt, {tile_face::south, -cells[i].y - 1});
    });
  });
  return true;
}

} // namespace bdg::genie
