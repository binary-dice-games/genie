// MIT License © 2026 Binary Dice Games
/// @file prefab_links.cpp
/// @brief Prefab ownership walk, node paths and override recording.
#include "src/scene/prefab_links.hpp"

#include <algorithm>
#include <functional>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

struct owner_ctx {
  object* root;
  std::unordered_set<hash_t> synced;
  std::vector<bison::key_t> prefix;
};

hash_t node_id(const object& o) {
  return o.get_as<bison::key_t>("prefab_node"_key, bison::key_t{0U}).id;
}

/// @brief The innermost context owning @p node, or null.
const owner_ctx* find_owner(
    const std::vector<owner_ctx>& stack,
    const object& node) {
  const hash_t id = node_id(node);
  if (id == 0U)
    return nullptr;
  for (auto it = stack.rbegin(); it != stack.rend(); ++it)
    if (it->synced.count(id))
      return &*it;
  return nullptr;
}

std::unordered_set<hash_t> synced_of(const object& o) {
  if (auto* pic = find_prefab_instance(o))
    return pic->synced_nodes();
  return {};
}

void walk(
    object& node,
    std::vector<owner_ctx>& stack,
    const prefab_visit_fn& fn) {
  const owner_ctx* owner = find_owner(stack, node);
  if (!owner) {
    fn(node, nullptr, nullptr);
    return; // an unowned node starts a different (or no) instance
  }
  std::vector<bison::key_t> path = owner->prefix;
  path.push_back(bison::key_t{node_id(node)});
  fn(node, &path, owner->root);
  const bool nested_root = find_prefab_instance(node) != nullptr;
  if (nested_root)
    stack.push_back(owner_ctx{&node, synced_of(node), path});
  if (auto* ch = node.findField<dynamic_ptr>("children"_key); ch && *ch)
    (*ch)->forEachChild<object>(
        [&](bison::key_t, object& child) { walk(child, stack, fn); });
  if (nested_root)
    stack.pop_back();
}

object* parent_of(const object& o) {
  auto ud = std::dynamic_pointer_cast<object_parent>(o.getUserdata());
  return ud ? ud->parent : nullptr;
}

prefab_instance_component* outermost_pic(const prefab_location& loc) {
  return loc.outermost ? find_prefab_instance(*loc.outermost) : nullptr;
}

} // namespace

void walk_prefab_subtree(
    object& root,
    const std::unordered_set<hash_t>& root_synced,
    const prefab_visit_fn& fn) {
  const std::vector<bison::key_t> empty;
  fn(root, &empty, &root);
  std::vector<owner_ctx> stack{owner_ctx{&root, root_synced, {}}};
  if (auto* ch = root.findField<dynamic_ptr>("children"_key); ch && *ch)
    (*ch)->forEachChild<object>(
        [&](bison::key_t, object& child) { walk(child, stack, fn); });
}

std::optional<prefab_location> locate_prefab_node(object& node) {
  std::vector<object*> chain;
  for (object* cur = &node; cur; cur = parent_of(*cur))
    chain.push_back(cur);
  std::reverse(chain.begin(), chain.end());

  std::vector<owner_ctx> stack;
  std::optional<prefab_location> loc;
  for (object* c : chain) {
    const owner_ctx* owner = find_owner(stack, *c);
    if (owner) {
      std::vector<bison::key_t> path = owner->prefix;
      path.push_back(bison::key_t{node_id(*c)});
      object* outer = stack.front().root;
      loc = prefab_location{outer, path};
      if (find_prefab_instance(*c))
        stack.push_back(owner_ctx{c, synced_of(*c), path});
    } else if (find_prefab_instance(*c)) {
      stack.assign(1, owner_ctx{c, synced_of(*c), {}});
      loc = prefab_location{c, {}};
    } else {
      stack.clear();
      loc.reset();
    }
  }
  return loc;
}

void detach_prefab_ids(object& root) {
  std::vector<owner_ctx> stack;
  std::function<void(object&)> visit = [&](object& n) {
    const bool owned = find_owner(stack, n) != nullptr;
    if (!owned)
      n["prefab_node"_key] = bison::key_t{0U};
    const bool instance = find_prefab_instance(n) != nullptr;
    if (instance)
      stack.push_back(owner_ctx{&n, synced_of(n), {}});
    if (auto* ch = n.findField<dynamic_ptr>("children"_key); ch && *ch)
      (*ch)->forEachChild<object>(
          [&](bison::key_t, object& child) { visit(child); });
    if (instance)
      stack.pop_back();
  };
  visit(root);
}

bool is_locked_prefab_node(object& node) {
  auto loc = locate_prefab_node(node);
  return loc && !loc->path.empty();
}

bool is_implicit_override(
    const std::vector<bison::key_t>& path,
    bison::key_t component,
    bison::key_t field) {
  if (!path.empty())
    return false;
  if (component.id == 0U)
    return field == "name"_key || field == "sibling_order"_key;
  return component == "PoseComponent"_key &&
      (field == "position"_key || field == "rotation"_key);
}

namespace {

bool skip_field(bison::key_t component, bison::key_t field) {
  if (component == "PrefabInstanceComponent"_key)
    return true;
  return component.id == 0U &&
      (field == "id"_key || field == "prefab_node"_key ||
       field == "components"_key || field == "children"_key);
}

} // namespace

bool record_field_override(
    object& node,
    bison::key_t component,
    bison::key_t field) {
  if (skip_field(component, field))
    return false;
  auto loc = locate_prefab_node(node);
  if (!loc || is_implicit_override(loc->path, component, field))
    return false;
  auto* pic = outermost_pic(*loc);
  if (!pic)
    return false;
  // A component the instance added belongs to the instance entirely; its
  // fields are not overrides.
  if (component.id != 0U &&
      pic->has_record(
          override_kind::added_component,
          override_record{loc->path, component, {}}))
    return false;
  return pic->add_record(
      override_kind::field, override_record{loc->path, component, field});
}

bool forget_field_override(
    object& node,
    bison::key_t component,
    bison::key_t field) {
  auto loc = locate_prefab_node(node);
  if (!loc)
    return false;
  auto* pic = outermost_pic(*loc);
  return pic &&
      pic->remove_record(
          override_kind::field, override_record{loc->path, component, field});
}

std::optional<component_record_change>
record_component_change(object& node, bison::key_t component, bool added) {
  if (component == "PrefabInstanceComponent"_key)
    return std::nullopt;
  auto loc = locate_prefab_node(node);
  if (!loc)
    return std::nullopt;
  auto* pic = outermost_pic(*loc);
  if (!pic)
    return std::nullopt;
  override_record r{loc->path, component, {}};
  const override_kind same =
      added ? override_kind::added_component : override_kind::removed_component;
  const override_kind opposite =
      added ? override_kind::removed_component : override_kind::added_component;
  if (pic->remove_record(opposite, r))
    return component_record_change{opposite, false, loc->outermost, r};
  if (pic->add_record(same, r))
    return component_record_change{same, true, loc->outermost, r};
  return std::nullopt;
}

void undo_component_change(const component_record_change& change) {
  if (!change.outermost)
    return;
  auto* pic = find_prefab_instance(*change.outermost);
  if (!pic)
    return;
  if (change.added)
    pic->remove_record(change.kind, change.record);
  else
    pic->add_record(change.kind, change.record);
}

} // namespace bdg::genie
