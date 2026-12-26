// MIT License © 2026 Binary Dice Games
/// @file sort_order.cpp
#include "src/scene/sort_order.hpp"

#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/shown_image.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/tilemap_draw.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <unordered_map>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

/// @brief A collection's object entries in Hierarchy order: ascending
///        `"sibling_order"`, ties by collection key (as
///        `hierarchy_window.cpp`'s `sort_siblings()`).
std::vector<std::pair<bison::key_t, object*>> ordered_entries(const dynamic& owner, bison::key_t field) {
  std::vector<std::pair<bison::key_t, object*>> out;
  if (auto* f = owner.findField<dynamic_ptr>(field); f && *f)
    (*f)->forEachChild<object>([&](bison::key_t k, object& child) { out.emplace_back(k, &child); });
  std::stable_sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
    const int32_t oa = a.second->template get_as<int32_t>("sibling_order"_key, 0);
    const int32_t ob = b.second->template get_as<int32_t>("sibling_order"_key, 0);
    return oa != ob ? oa < ob : a.first.id < b.first.id;
  });
  return out;
}

/// @brief World sort point @p p as seen in a view looking @p heading: only
///        the order matters, so the turn's origin does not.
vec2 as_viewed(vec2 p, view_heading heading) {
  view_2d view;
  view.heading = heading;
  return view.turn_vector(p);
}

/// @brief The local width of @p sprite as a view looking @p heading shows it.
float drawn_width(const object& obj, sprite_component& sprite, view_heading heading) {
  view_2d view;
  view.heading = heading;
  const shown_sprite_image shown = shown_image(obj, sprite, nullptr, &view);
  return shown.set ? shown.size.x : sprite.width();
}

int32_t pose_sort_order(const object& obj) {
  auto* pose = dynamic_cast<pose_component*>(obj.find_component("PoseComponent"_key));
  return pose ? pose->sort_order() : 0;
}

/// @brief Depth-first order of @p root's subtree: the parent first, then
///        its children by (`"sort_order"`, Hierarchy order), recursively.
void collect_group_order(object& obj, std::unordered_map<object*, int32_t>& out) {
  out.emplace(&obj, static_cast<int32_t>(out.size()));
  auto children = ordered_entries(obj, "children"_key);
  std::stable_sort(children.begin(), children.end(), [](const auto& a, const auto& b) {
    return pose_sort_order(*a.second) < pose_sort_order(*b.second);
  });
  for (auto& [k, child] : children)
    collect_group_order(*child, out);
}

} // namespace

sort_mode layer_sort_mode(const layer& lyr) {
  const auto id = lyr.sort_mode_key().id;
  if (id == bison::key_t{"YSort"}.id)
    return sort_mode::YSort;
  if (id == bison::key_t{"Axis"}.id)
    return sort_mode::Axis;
  return sort_mode::Index;
}

object& group_root(object& obj) {
  object* cur = &obj;
  for (;;) {
    auto ud = std::dynamic_pointer_cast<object_parent>(cur->getUserdata());
    if (!ud || !ud->parent)
      return *cur;
    cur = ud->parent;
  }
}

vec2 sort_point(object& obj, view_heading heading) {
  auto* pose = dynamic_cast<pose_component*>(obj.find_component("PoseComponent"_key));
  vec2 offset = pose ? pose->sort_offset() : vec2{0.0f, 0.0f};
  // A one-card tile sprite sorts by the middle of the floor line it stands
  // on (spec/56_scene_grid/DESIGN.md 3.5), plus the pose's offset.
  if (auto* map = dynamic_cast<tilemap_component*>(obj.find_component("TileSpriteComponent"_key));
      map && !map->sort_per_tile()) {
    if (const auto b = map->bounds(map->shown_page(heading)))
      offset = offset + tile_floor_point(*map, {(*b)[0], (*b)[1]}, heading);
  }
  return obj.world_transform().apply(offset);
}

sort_key group_key(const layer& lyr, object& root, int32_t hierarchy_index, view_heading heading) {
  sort_key key;
  key.order = pose_sort_order(root);
  key.id = root.id().id;
  switch (layer_sort_mode(lyr)) {
    case sort_mode::Index:
      key.primary = static_cast<float>(hierarchy_index);
      break;
    case sort_mode::YSort: {
      const vec2 p = as_viewed(sort_point(root, heading), heading);
      key.primary = p.y;
      key.secondary = p.x;
      break;
    }
    case sort_mode::Axis: {
      const vec2 p = as_viewed(sort_point(root, heading), heading);
      const vec2 axis = lyr.sort_axis();
      key.primary = p.x * axis.x + p.y * axis.y;
      key.secondary = p.x;
      break;
    }
  }
  return key;
}

void sort_cells(layer& lyr, std::vector<mesh_cell_ref>& cells, view_heading heading, vec2 camera,
    std::optional<float> side_eye) {
  // Hidden objects neither draw nor pick (spec/37_animation_system 3.1).
  std::erase_if(cells, [](const mesh_cell_ref& c) { return !visible_in_tree(*c.obj); });
  const sort_mode mode = layer_sort_mode(lyr);
  if (cells.empty())
    return;

  // Top-level hierarchy index, only Index mode needs it.
  // Only the order among what is visible matters (per-tile cells, which
  // compare by position, exist on YSort and Axis layers only), so just the
  // visible groups are ranked: no cost for the rest of the layer, and nothing
  // to invalidate when a "sibling_order" is written.
  std::unordered_map<object*, int32_t> top_index;
  if (mode == sort_mode::Index) {
    struct root_order {
      int32_t order;
      hash_t entry;
      object* root;
    };
    std::vector<root_order> roots;
    for (const auto& cell : cells) {
      object& root = group_root(*cell.obj);
      if (!top_index.try_emplace(&root, 0).second)
        continue;
      auto ud = std::dynamic_pointer_cast<object_parent>(root.getUserdata());
      roots.push_back({root.get_as<int32_t>("sibling_order"_key, 0), ud ? ud->entry.id : 0U, &root});
    }
    std::sort(roots.begin(), roots.end(), [](const root_order& a, const root_order& b) {
      return a.order != b.order ? a.order < b.order : a.entry < b.entry;
    });
    for (size_t i = 0; i < roots.size(); ++i)
      top_index[roots[i].root] = static_cast<int32_t>(i);
  }

  // One key per visible group; the in-group order only for groups that
  // show more than their root.
  struct group_info {
    sort_key key;
    std::unordered_map<object*, int32_t> order; // empty: root only
  };
  std::unordered_map<object*, group_info> groups;
  // A large map sends thousands of tiles: place them with its grid and
  // transform resolved once.
  std::unordered_map<const tilemap_component*, tilemap_places> places;
  auto places_of = [&](const tilemap_component& map) -> const tilemap_places& {
    return places.try_emplace(&map, map, heading).first->second;
  };
  struct item {
    mesh_cell_ref cell;
    object* root;
    int32_t in_group = 0;
    bool own_key = false;  ///< A tilemap tile: sorted by its own point.
    sort_key key;          ///< Its own or its group's.
    tilemap_component* map = nullptr; ///< Of a tile or wall cell.
    vec2 point{};          ///< A tile's sort point, as viewed.
  };
  std::vector<item> items;
  items.reserve(cells.size());
  for (const auto& cell : cells) {
    object& root = group_root(*cell.obj);
    auto [it, inserted] = groups.try_emplace(&root);
    if (inserted) {
      auto idx = top_index.find(&root);
      it->second.key = group_key(lyr, root, idx == top_index.end() ? 0 : idx->second, heading);
    }
    item entry{cell, &root, 0};
    entry.key = it->second.key;
    if (cell.cell_index == kTilemapTileCell || cell.cell_index == kTilemapWallCell)
      entry.map = dynamic_cast<tilemap_component*>(cell.obj->find_component("TilemapComponent"_key));
    // A tile of a tilemap on a YSort/Axis layer is its own group at its
    // own sort point (spec/30_tilemaps/DESIGN.md section 4.4).
    if (cell.cell_index == kTilemapTileCell) {
      if (tilemap_component* map = entry.map) {
        const vec2 p = as_viewed(places_of(*map).sort_point({cell.tile_x, cell.tile_y}), heading);
        entry.own_key = true;
        entry.point = p;
        if (mode == sort_mode::Axis) {
          const vec2 axis = lyr.sort_axis();
          entry.key.primary = p.x * axis.x + p.y * axis.y;
        } else {
          entry.key.primary = p.y;
        }
        entry.key.secondary = p.x;
      }
    }
    items.push_back(entry);
  }
  for (auto& it : items) {
    if (it.cell.obj == it.root)
      continue;
    auto& info = groups[it.root];
    if (info.order.empty())
      collect_group_order(*it.root, info.order);
    auto pos = info.order.find(it.cell.obj);
    it.in_group = pos == info.order.end() ? 0 : pos->second;
  }

  std::stable_sort(items.begin(), items.end(), [&](const item& a, const item& b) {
    if (a.own_key || b.own_key) {
      if (a.key != b.key)
        return a.key < b.key;
      if (a.own_key != b.own_key)
        return b.own_key;  // an object before a tile at the same point
      if (a.cell.tile_y != b.cell.tile_y)
        return a.cell.tile_y < b.cell.tile_y;
      return a.cell.tile_x < b.cell.tile_x;
    }
    if (a.root != b.root)
      return a.key < b.key;
    if (a.in_group != b.in_group)
      return a.in_group < b.in_group;
    return a.cell.cell_index < b.cell.cell_index;
  });

  for (size_t i = 0; i < items.size(); ++i)
    cells[i] = items[i].cell;

  // Floors are the ground, under everything of their sort order
  // (spec/57_one_tilemap_model/DESIGN.md section 3.4). A map with walls
  // (spec/53_view_directions 3.6) cannot be sorted by one y either: its rows
  // and columns order the walls and the objects.
  auto ground_map = [](const item& it) -> tilemap_component* {
    return it.map && !it.map->tile_sprite() ? it.map : nullptr;
  };
  bool any_ground = false;
  const tilemap_component* volume = nullptr;
  const tilemap_component* checked = nullptr; // tiles of one map come in runs
  for (const item& it : items) {
    if (const tilemap_component* map = ground_map(it)) {
      any_ground = true;
      if (!volume && map != checked && map->has_structure())
        volume = map;
      checked = map;
    }
  }
  if (!any_ground)
    return;
  volume_rows rows;
  if (volume) {
    rows = volume_rows_of(*volume, heading, camera);
    rows.side_eye = side_eye;
  }

  // Under a map's floor (spec/54_tilemap_levels 3.3): its faces below level 0
  // and, with them, the objects standing down there.
  const bool cellars = volume && ground_hides_below(side_eye) &&
      std::any_of(items.begin(), items.end(), [&](const item& it) {
        return it.cell.cell_index == kTilemapWallCell && it.cell.level < 0 && ground_map(it);
      });
  struct order_group {
    std::vector<size_t> below;         ///< Under the ground.
    std::vector<mesh_cell_ref> ground; ///< Under everything else.
    std::vector<size_t> above;
  };
  std::map<int32_t, order_group> by_order;
  std::vector<volume_item> volume_items(items.size());
  for (size_t i = 0; i < items.size(); ++i) {
    const item& it = items[i];
    const int32_t order = it.key.order;
    tilemap_component* ground = ground_map(it);
    if (ground && it.cell.cell_index == kTilemapTileCell) {
      by_order[order].ground.push_back(it.cell);
      continue;
    }
    if (!volume) {
      by_order[order].above.push_back(i);
      continue;
    }
    tilemap_component* map = it.map;
    volume_item& v = volume_items[i];
    if (map && it.cell.cell_index == kTilemapWallCell) {
      v = places_of(*map).wall_item(
          {it.cell.tile_x, it.cell.tile_y}, {static_cast<tile_face>(it.cell.face), it.cell.level});
    } else if (map) {
      v.point = it.own_key ? it.point
                           : as_viewed(places_of(*map).sort_point({it.cell.tile_x, it.cell.tile_y}), heading);
    } else {
      v.point = as_viewed(sort_point(*it.root, heading), heading);
    }
    if (!v.wall) {
      v.z = placed_height(*it.root);
      if (auto* sprite = dynamic_cast<sprite_component*>(it.root->find_component("SpriteComponent"_key)))
        v.half_width = 0.5f * drawn_width(*it.root, *sprite, heading) *
            it.root->draw_transform().apply_vector({1.0f, 0.0f}).length();
    }
    const bool below = cellars && (it.cell.cell_index == kTilemapWallCell ? it.cell.level < 0 : v.z < -0.5f);
    (below ? by_order[order].below : by_order[order].above).push_back(i);
  }
  size_t next = 0;
  auto put = [&](const std::vector<size_t>& group) {
    if (!volume) {
      for (size_t i : group)
        cells[next++] = items[i].cell;
      return;
    }
    std::vector<volume_item> chosen;
    for (size_t i : group)
      chosen.push_back(volume_items[i]);
    for (size_t k : volume_draw_order(chosen, rows))
      cells[next++] = items[group[k]].cell;
  };
  for (auto& [order, group] : by_order) {
    put(group.below);
    for (const mesh_cell_ref& floor : group.ground)
      cells[next++] = floor;
    put(group.above);
  }
}

} // namespace bdg::genie
