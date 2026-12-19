// MIT License © 2026 Binary Dice Games
/// @file volume_convert.cpp
#include "src/scene/volume_convert.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/scene/camera_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/tilemap_component.hpp"

namespace bdg::genie {

using namespace bdg::bison;

std::optional<volume_conversion> volume_conversion::apply(scene& sc, asset_manager* assets, bool top_down) {
  if (sc.volume_space())
    return std::nullopt;

  // Check every tilemap before anything changes, and find the level height.
  float height = sc.cell_size();
  bool sized = false, supported = true;
  sc.for_each_component<tilemap_component>("TilemapComponent"_key, [&](layer&, object&, tilemap_component& map) {
    if (map.tile_sprite())
      return; // free upright art: not part of the grid
    const tileset_asset* ts = assets ? map.resolved_tileset(*assets) : map.cached_tileset();
    const tile_grid grid = map.grid(ts);
    supported = supported && grid.orientation() == tile_orientation::Orthogonal;
    if (!sized && grid.cell_size().y > 0.0f) {
      height = grid.cell_size().y;
      sized = true;
    }
  });
  if (!supported)
    return std::nullopt;

  volume_conversion out;
  // `fallback` is the field's default, for an instance without it.
  const auto set = [&out](dynamic& target, key_t name, auto value, decltype(value) fallback) {
    const auto previous = target.get_as<decltype(value)>(name, fallback);
    target[name] = value;
    out.undo_.push_back([&target, name, previous] { target[name] = previous; });
  };

  set(sc, "space"_key, key_t{"Volume"}, key_t{"Planar"});
  set(sc, "cell_size"_key, height, sc.cell_size());
  if (top_down) {
    // A flat map's tiles are a volume map's ground floor.
    sc.for_each_component<tilemap_component>(
        "TilemapComponent"_key, [&](layer&, object&, tilemap_component& map) {
          if (!map.tile_sprite())
            set(map, "volume"_key, true, false);
        });
    return out;
  }
  set(sc, "physics_plane"_key, key_t{"Vertical"}, key_t{"Floor"});

  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    lyr.for_each_descendant([&](object& obj) {
      // Positions are local and elevations add up over parents, so each
      // object converts on its own.
      if (auto* pose = dynamic_cast<pose_component*>(obj.find_component("PoseComponent"_key))) {
        const vec3 at = pose->position();
        pose->set_position(at.x, 0.0f, at.z - at.y);
        out.undo_.push_back([pose, at] { pose->set_position(at.x, at.y, at.z); });
      }
      if (auto* cam = dynamic_cast<camera_component*>(obj.find_component("CameraComponent"_key)))
        set(*cam, "view_pitch"_key, key_t{"Side"}, key_t{"Top"});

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
      out.undo_.push_back([map, cells, ids] {
        for (const tile_coord& c : cells)
          map->set_tiles({{c.x, 0}}, {0}, std::nullopt, {tile_face::south, -c.y - 1});
        (*map)["volume"_key] = true; // floor cells are written before it is planar
        map->set_tiles(cells, ids);
        (*map)["volume"_key] = false;
      });
    });
  });
  return out;
}

void volume_conversion::revert() {
  for (auto it = undo_.rbegin(); it != undo_.rend(); ++it)
    (*it)();
  undo_.clear();
}

} // namespace bdg::genie
