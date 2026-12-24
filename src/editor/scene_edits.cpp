// MIT License © 2026 Binary Dice Games
/// @file scene_edits.cpp
/// @brief Implementation of the shared scene edits (scene_edits.hpp).
#include "src/editor/scene_edits.hpp"

#include "src/editor/editor_command.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/layer_commands.hpp"
#include "src/editor/sketch_commands.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/prefab_links.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"

#include "src/bison/bison_common.hpp"
#include "src/rmi/shared/ids.hpp"

#include <algorithm>
#include <functional>
#include <memory>
#include <string>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

/// @brief True if any ancestor of @p ref is in @p selected.
bool has_selected_ancestor(context& gs, const object_ref& ref, const std::vector<object_ref>& selected) {
  auto loc = locate_object(gs, ref);
  while (loc && loc->parent_object) {
    if (std::find(selected.begin(), selected.end(), *loc->parent_object) != selected.end())
      return true;
    loc = locate_object(gs, *loc->parent_object);
  }
  return false;
}

/// An object to move and where it is now.
struct moved_object {
  object_ref ref;
  object_location from;
};

} // namespace

std::vector<std::pair<key_t, object*>> ordered_objects(const dynamic_ptr* children) {
  std::vector<std::pair<key_t, object*>> out;
  if (!children || !*children)
    return out;
  (*children)->forEachChild<object>([&](key_t k, object& child) { out.emplace_back(k, &child); });
  std::stable_sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
    const int32_t oa = a.second->template get_as<int32_t>("sibling_order"_key, 0);
    const int32_t ob = b.second->template get_as<int32_t>("sibling_order"_key, 0);
    return oa != ob ? oa < ob : a.first.id < b.first.id;
  });
  return out;
}

void delete_selection(context& gs) {
  auto* em = gs.editor_manager.get();
  if (!em)
    return;
  const auto selected = em->selected_objects();
  if (selected.empty()) {
    if (auto layer_sel = em->selected_layer()) {
      em->execute(gs, std::make_unique<remove_layer_command>(layer_sel->first, layer_sel->second));
      em->clear_selection();
    }
    return;
  }
  for (const auto& ref : selected) {
    if (has_selected_ancestor(gs, ref, selected))
      continue; // removed with its ancestor's subtree
    if (auto loc = locate_object(gs, ref))
      em->execute(gs, std::make_unique<remove_object_command>(ref, loc->layer_key, loc->parent_object, loc->own_key));
  }
  em->clear_selection();
}

void duplicate_selection(context& gs) {
  auto* em = gs.editor_manager.get();
  if (!em)
    return;
  const auto selected = em->selected_objects();
  std::vector<object_ref> clones;
  for (const auto& ref : selected) {
    if (has_selected_ancestor(gs, ref, selected))
      continue;
    auto loc = locate_object(gs, ref);
    if (!loc)
      continue;
    auto cmd = std::make_unique<duplicate_object_command>(ref, *loc);
    auto* raw = cmd.get();
    if (em->execute(gs, std::move(cmd)) && raw->created_id().id)
      clones.push_back(object_ref{ref.scene_name, raw->created_id()});
  }
  if (!clones.empty())
    em->set_selection(std::move(clones));
}

void add_layer(context& gs, key_t scene_name, bool sketch) {
  auto* em = gs.editor_manager.get();
  auto sc = em && gs.scene_manager && scene_name.id ? gs.scene_manager->find(scene_name) : nullptr;
  if (!sc)
    return;
  if (sketch) {
    auto cmd = std::make_unique<create_sketch_layer_command>(scene_name, "Sketch", active_sketch_plane(*em, *sc));
    auto* raw = cmd.get();
    if (em->execute(gs, std::move(cmd)))
      (*sc)["active_sketch"_key] = raw->used_name(); // the new sketch is the one to draw in
  } else {
    auto cmd = std::make_unique<create_layer_command>(scene_name, "Layer");
    auto* raw = cmd.get();
    if (em->execute(gs, std::move(cmd)))
      em->select_layer(scene_name, key_t{raw->used_name()});
  }
}

bool move_dragged_objects(context& gs, key_t scene_name, key_t dragged_id, const object_drop& drop) {
  auto* em = gs.editor_manager.get();
  auto sc = em && gs.scene_manager ? gs.scene_manager->find(scene_name) : nullptr;
  layer* target_layer = sc ? resolve_layer(gs, scene_name, drop.layer_key) : nullptr;
  if (!target_layer || target_layer->locked() || is_sketch_layer(gs, scene_name, drop.layer_key))
    return false;

  // What moves, in display order.
  const bool drag_selection = em->is_selected(object_ref{scene_name, dragged_id});
  std::vector<moved_object> moved;
  const std::function<void(const dynamic_ptr*, key_t, std::optional<object_ref>)> collect =
      [&](const dynamic_ptr* children, key_t layer_key, std::optional<object_ref> parent) {
        for (auto& [key, obj] : ordered_objects(children)) {
          const object_ref ref{scene_name, obj->id()};
          const bool wanted = drag_selection ? em->is_selected(ref) : ref.object_id.id == dragged_id.id;
          if (wanted && !is_locked_prefab_node(*obj))
            moved.push_back({ref, {layer_key, parent, key}});
          else
            collect(obj->findField<dynamic_ptr>("children"_key), layer_key, ref);
        }
      };
  sc->for_each_layer_ordered([&](key_t key, layer& lyr) {
    if (!lyr.locked())
      collect(lyr.findField<dynamic_ptr>("objects"_key), key, std::nullopt);
  });
  if (moved.empty())
    return false;
  const auto is_moved = [&](key_t id) {
    return std::any_of(moved.begin(), moved.end(), [&](const moved_object& m) { return m.ref.object_id.id == id.id; });
  };
  // Never next to or under one of the moved objects.
  for (auto at = drop.object; at;) {
    if (is_moved(at->object_id))
      return false;
    const auto loc = locate_object(gs, *at);
    at = loc ? loc->parent_object : std::nullopt;
  }

  std::optional<object_ref> parent = drop.object;
  if (drop.object && drop.where != object_drop::place::inside) {
    const auto loc = locate_object(gs, *drop.object);
    if (!loc)
      return false;
    parent = loc->parent_object;
  }
  object* parent_object = parent ? resolve_object(gs, *parent) : nullptr;
  if (parent && !parent_object)
    return false;

  // The new parent's final order, with the moved objects' fresh keys at the
  // drop position (last when dropped inside).
  std::vector<key_t> new_keys;
  for (size_t i = 0; i < moved.size(); ++i)
    new_keys.push_back(rmi::shared::generate_id());
  std::vector<key_t> order;
  const auto insert_moved = [&] { order.insert(order.end(), new_keys.begin(), new_keys.end()); };
  for (auto& [key, obj] : ordered_objects(parent_object ? parent_object->findField<dynamic_ptr>("children"_key)
                                                        : target_layer->findField<dynamic_ptr>("objects"_key))) {
    const bool here = drop.object && obj->id().id == drop.object->object_id.id;
    if (here && drop.where == object_drop::place::before)
      insert_moved();
    if (!is_moved(obj->id()))
      order.push_back(key);
    if (here && drop.where == object_drop::place::after)
      insert_moved();
  }
  if (!drop.object || drop.where == object_drop::place::inside)
    insert_moved();

  // Several objects move as one undo step; the order is set by the last one,
  // once every new key exists.
  const bool grouped = moved.size() > 1 && em->begin_group("Move " + std::to_string(moved.size()) + " objects");
  bool any = false;
  for (size_t i = 0; i < moved.size(); ++i) {
    const auto& [ref, from] = moved[i];
    auto cmd = std::make_unique<reparent_object_command>(
        ref, from.layer_key, from.parent_object, from.own_key, drop.layer_key, parent, new_keys[i]);
    if (i + 1 == moved.size())
      cmd->set_sibling_order(order);
    any = em->execute(gs, std::move(cmd)) || any;
  }
  if (grouped)
    em->end_group();
  return any;
}

} // namespace bdg::genie
