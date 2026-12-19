// MIT License © 2026 Binary Dice Games
/// @file sort_order.cpp
#include "src/scene/sort_order.hpp"

#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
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

float pose_depth(const object& obj) {
  auto* pose = dynamic_cast<pose_component*>(obj.find_component("PoseComponent"_key));
  return pose ? pose->depth() : 0.0f;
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
  if (id == bison::key_t{"Index"}.id)
    return sort_mode::Index;
  if (id == bison::key_t{"YSort"}.id)
    return sort_mode::YSort;
  if (id == bison::key_t{"Axis"}.id)
    return sort_mode::Axis;
  return sort_mode::Depth;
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

vec2 sort_point(object& obj) {
  auto* pose = dynamic_cast<pose_component*>(obj.find_component("PoseComponent"_key));
  const vec2 offset = pose ? pose->sort_offset() : vec2{0.0f, 0.0f};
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
      const vec2 p = as_viewed(sort_point(root), heading);
      key.primary = p.y;
      key.secondary = p.x;
      break;
    }
    case sort_mode::Axis: {
      const vec2 p = as_viewed(sort_point(root), heading);
      const vec2 axis = lyr.sort_axis();
      key.primary = p.x * axis.x + p.y * axis.y;
      key.secondary = p.x;
      break;
    }
    case sort_mode::Depth:
      break;
  }
  return key;
}

void sort_cells(layer& lyr, std::vector<mesh_cell_ref>& cells, view_heading heading, vec2 camera,
    std::optional<float> side_eye) {
  // Hidden objects neither draw nor pick (spec/37_animation_system 3.1).
  std::erase_if(cells, [](const mesh_cell_ref& c) { return !visible_in_tree(*c.obj); });
  const sort_mode mode = layer_sort_mode(lyr);
  if (mode == sort_mode::Depth) {
    // Each object by its own pose depth, larger (further back) first; ties
    // by object id, then cell index (an emitter cell after its object's
    // mesh cells). spec/28_unified_deferred_rendering/DESIGN.md section 3.5.
    std::stable_sort(cells.begin(), cells.end(), [](const mesh_cell_ref& a, const mesh_cell_ref& b) {
      if (a.obj != b.obj) {
        const float da = pose_depth(*a.obj);
        const float db = pose_depth(*b.obj);
        if (da != db)
          return da > db;
        return a.obj->id().id < b.obj->id().id;
      }
      return a.cell_index < b.cell_index;
    });
    return;
  }
  if (cells.empty())
    return;

  // Top-level hierarchy index, only Index mode needs it.
  std::unordered_map<object*, int32_t> top_index;
  if (mode == sort_mode::Index) {
    auto top = ordered_entries(lyr, "objects"_key);
    for (size_t i = 0; i < top.size(); ++i)
      top_index.emplace(top[i].second, static_cast<int32_t>(i));
  }

  // One key per visible group; the in-group order only for groups that
  // show more than their root.
  struct group_info {
    sort_key key;
    std::unordered_map<object*, int32_t> order; // empty: root only
  };
  std::unordered_map<object*, group_info> groups;
  struct item {
    mesh_cell_ref cell;
    object* root;
    int32_t in_group = 0;
    bool own_key = false;  ///< A tilemap tile: sorted by its own point.
    sort_key key;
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
    // A tile of a tilemap on a YSort/Axis layer is its own group at its
    // own sort point (spec/30_tilemaps/DESIGN.md section 4.4).
    if (cell.cell_index == kTilemapTileCell) {
      if (auto* map = dynamic_cast<tilemap_component*>(cell.obj->find_component("TilemapComponent"_key))) {
        const vec2 p = as_viewed(tile_sort_point(*map, {cell.tile_x, cell.tile_y}, heading), heading);
        entry.own_key = true;
        entry.key = it->second.key;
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
      const sort_key& ka = a.own_key ? a.key : groups[a.root].key;
      const sort_key& kb = b.own_key ? b.key : groups[b.root].key;
      if (ka != kb)
        return ka < kb;
      if (a.own_key != b.own_key)
        return b.own_key;  // an object before a tile at the same point
      if (a.cell.tile_y != b.cell.tile_y)
        return a.cell.tile_y < b.cell.tile_y;
      return a.cell.tile_x < b.cell.tile_x;
    }
    if (a.root != b.root)
      return groups[a.root].key < groups[b.root].key;
    if (a.in_group != b.in_group)
      return a.in_group < b.in_group;
    return a.cell.cell_index < b.cell.cell_index;
  });

  for (size_t i = 0; i < items.size(); ++i)
    cells[i] = items[i].cell;

  // A volume map (spec/53_view_directions 3.6): walls cannot be sorted by one
  // y, so its rows and columns order the walls and the objects.
  const tilemap_component* volume = nullptr;
  for (const item& it : items)
    if (!volume && (it.cell.cell_index == kTilemapWallCell || it.cell.cell_index == kTilemapTileCell))
      if (auto* map = dynamic_cast<tilemap_component*>(it.cell.obj->find_component("TilemapComponent"_key)))
        if (map->volume())
          volume = map;
  if (!volume)
    return;
  volume_rows rows = volume_rows_of(*volume, heading, camera);
  rows.side_eye = side_eye;

  std::map<int32_t, std::pair<std::vector<mesh_cell_ref>, std::vector<size_t>>> by_order;
  std::vector<volume_item> volume_items(items.size());
  for (size_t i = 0; i < items.size(); ++i) {
    const item& it = items[i];
    const int32_t order = it.own_key ? it.key.order : groups[it.root].key.order;
    auto* map = it.cell.cell_index == kTilemapWallCell || it.cell.cell_index == kTilemapTileCell
        ? dynamic_cast<tilemap_component*>(it.cell.obj->find_component("TilemapComponent"_key))
        : nullptr;
    if (map && map->volume() && it.cell.cell_index == kTilemapTileCell) {
      by_order[order].first.push_back(it.cell); // the ground, under everything
      continue;
    }
    volume_item& v = volume_items[i];
    if (map && it.cell.cell_index == kTilemapWallCell) {
      v = wall_volume_item(*map, {it.cell.tile_x, it.cell.tile_y},
          {static_cast<tile_face>(it.cell.face), it.cell.level}, heading);
    } else if (map) {
      v.point = as_viewed(tile_sort_point(*map, {it.cell.tile_x, it.cell.tile_y}, heading), heading);
    } else {
      v.point = as_viewed(sort_point(*it.root), heading);
    }
    by_order[order].second.push_back(i);
  }
  size_t next = 0;
  for (auto& [order, group] : by_order) {
    for (const mesh_cell_ref& floor : group.first)
      cells[next++] = floor;
    std::vector<volume_item> chosen;
    for (size_t i : group.second)
      chosen.push_back(volume_items[i]);
    for (size_t k : volume_draw_order(chosen, rows))
      cells[next++] = items[group.second[k]].cell;
  }
}

} // namespace bdg::genie
