// MIT License © 2026 Binary Dice Games
/// @file sort_order.cpp
#include "src/scene/sort_order.hpp"

#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"

#include <algorithm>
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

sort_key group_key(const layer& lyr, object& root, int32_t hierarchy_index) {
  sort_key key;
  key.order = pose_sort_order(root);
  key.id = root.id().id;
  switch (layer_sort_mode(lyr)) {
    case sort_mode::Index:
      key.primary = static_cast<float>(hierarchy_index);
      break;
    case sort_mode::YSort: {
      const vec2 p = sort_point(root);
      key.primary = p.y;
      key.secondary = p.x;
      break;
    }
    case sort_mode::Axis: {
      const vec2 p = sort_point(root);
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

void sort_cells(layer& lyr, std::vector<mesh_cell_ref>& cells, std::vector<sort_rank>* rank_out) {
  const sort_mode mode = layer_sort_mode(lyr);
  if (mode == sort_mode::Depth) {
    // Each object by its own pose depth, larger (further back) first; ties
    // by object id, then cell index (an emitter cell after its object's
    // mesh cells). spec/28_unified_deferred_rendering/DESIGN.md section 3.5.
    if (rank_out)
      rank_out->clear();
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
  if (cells.empty()) {
    if (rank_out)
      rank_out->clear();
    return;
  }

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
  };
  std::vector<item> items;
  items.reserve(cells.size());
  for (const auto& cell : cells) {
    object& root = group_root(*cell.obj);
    auto [it, inserted] = groups.try_emplace(&root);
    if (inserted) {
      auto idx = top_index.find(&root);
      it->second.key = group_key(lyr, root, idx == top_index.end() ? 0 : idx->second);
    }
    items.push_back({cell, &root, 0});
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
    if (a.root != b.root)
      return groups[a.root].key < groups[b.root].key;
    if (a.in_group != b.in_group)
      return a.in_group < b.in_group;
    return a.cell.cell_index < b.cell.cell_index;
  });

  for (size_t i = 0; i < items.size(); ++i)
    cells[i] = items[i].cell;

  if (!rank_out)
    return;
  rank_out->assign(items.size(), sort_rank{});
  int32_t group = -1;
  size_t group_begin = 0;
  auto close_group = [&](size_t end) {
    // Number the distinct objects of items [group_begin, end); an
    // emitter cell is an item of its own, so its particles get a depth
    // just in front of their own object's sprite.
    int32_t item_index = -1;
    object* prev = nullptr;
    bool prev_emitter = false;
    for (size_t j = group_begin; j < end; ++j) {
      const bool emitter = items[j].cell.cell_index == kEmitterCell;
      if (items[j].cell.obj != prev || emitter != prev_emitter) {
        ++item_index;
        prev = items[j].cell.obj;
        prev_emitter = emitter;
      }
      (*rank_out)[j].item = item_index;
    }
    for (size_t j = group_begin; j < end; ++j)
      (*rank_out)[j].item_count = item_index + 1;
  };
  for (size_t i = 0; i < items.size(); ++i) {
    if (i == 0 || items[i].root != items[i - 1].root) {
      if (i > 0)
        close_group(i);
      ++group;
      group_begin = i;
    }
    (*rank_out)[i].group = group;
  }
  close_group(items.size());
  for (auto& r : *rank_out)
    r.group_count = group + 1;
}

float rank_depth(const sort_rank& rank) {
  const float groups = static_cast<float>(std::max(rank.group_count, 1));
  const float slot = 1.0f / groups;
  // Group 0 (drawn first, furthest back) gets the farthest slot; within a
  // slot the objects step nearer, never touching the slot's bounds.
  const float slot_far = 1.0f - static_cast<float>(rank.group) * slot;
  const float step = slot / static_cast<float>(std::max(rank.item_count, 1) + 1);
  return slot_far - static_cast<float>(rank.item + 1) * step;
}

float depth_slice::map(float d) const {
  if (!(d >= 0.0f)) // also catches NaN
    d = 0.0f;
  return near_depth + std::min(d, 1.0f) * size;
}

depth_slice layer_depth_slice(int32_t layer_index, int32_t layer_count) {
  const float n = static_cast<float>(std::max(layer_count, 1));
  const float i = static_cast<float>(std::clamp(layer_index, 0, std::max(layer_count, 1) - 1));
  // Each layer owns [near, near + band); its depths use all but a small
  // gap at the far end, so no depth of a front layer ever equals one of the
  // layer behind it (draw order between batches is arbitrary, so a tie
  // could go either way).
  const float band = kMaxSliceDepth / n;
  depth_slice slice;
  slice.size = band * 0.99f;
  slice.near_depth = kMaxSliceDepth * (1.0f - (i + 1.0f) / n);
  return slice;
}

} // namespace bdg::genie
