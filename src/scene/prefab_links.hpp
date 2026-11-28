// MIT License © 2026 Binary Dice Games
/**
 * @file prefab_links.hpp
 * @brief Prefab instance ownership, node paths and override recording
 *        (spec/24_prefabs/DESIGN.md sections 6.1-6.2).
 *
 * Pure scene-graph helpers with no session state: `prefab_manager` and the
 * editor's override-tracking hooks both build on them.
 */
#pragma once

#include "src/scene/object.hpp"
#include "src/scene/prefab_instance_component.hpp"

#include <functional>
#include <optional>
#include <unordered_set>
#include <vector>

namespace bdg::genie {

/// @brief Where a node sits relative to its outermost prefab instance.
struct prefab_location {
  object* outermost = nullptr; ///< The outermost instance root `O`.
  std::vector<bison::key_t> path; ///< Path relative to `O` (`[]` = `O`).
};

/**
 * @brief The node's prefab location, or nullopt if no instance owns it and
 *        it is not an instance root itself (a plain or added object).
 *
 * Walks the parent chain through `object_parent` userdata, so parents must
 * be linked.
 */
std::optional<prefab_location> locate_prefab_node(object& node);

/// @brief Visitor for walk_prefab_subtree(): @p path is null for a node no
///        instance owns; @p owner is the owning instance root, or null.
using prefab_visit_fn = std::function<
    void(object& node, const std::vector<bison::key_t>* path, object* owner)>;

/**
 * @brief Visit @p root's subtree (pre-order) with each node's path relative
 *        to @p root.
 *
 * @p root is treated as the outermost instance owning @p root_synced; nested
 * instance roots inside it own their own `"synced_nodes"`. A node nobody
 * owns is visited with a null path and its subtree is not entered unless it
 * is the start of an unrelated instance (also visited with a null path).
 */
void walk_prefab_subtree(
    object& root,
    const std::unordered_set<bison::hash_t>& root_synced,
    const prefab_visit_fn& fn);

/**
 * @brief Whether @p node belongs to a prefab instance without being an
 *        outermost instance root: such nodes cannot be deleted or reparented
 *        (DESIGN decision D5).
 */
bool is_locked_prefab_node(object& node);

/**
 * @brief Turn a detached copy of prefab-owned nodes into plain added
 *        objects: clear `"prefab_node"` on every node of @p root's subtree
 *        except the nodes a nested instance inside the copy owns (those keep
 *        their ids, so the nested instance stays intact and becomes an
 *        outermost instance of its own).
 */
void detach_prefab_ids(object& root);

/**
 * @brief Whether a field is implicitly overridden on an outermost root:
 *        the root's `"name"` and its `PoseComponent` position/rotation.
 */
bool is_implicit_override(
    const std::vector<bison::key_t>& path,
    bison::key_t component,
    bison::key_t field);

/**
 * @brief Record that @p field of @p node (of its component @p component,
 *        or 0 for the object's own field) now differs from the prefab.
 * @return Whether a new record was added (false: not a prefab node, an
 *         implicit/structural field, or already recorded).
 */
bool record_field_override(
    object& node,
    bison::key_t component,
    bison::key_t field);

/// @brief Remove the record added by record_field_override(); used by undo.
bool forget_field_override(
    object& node,
    bison::key_t component,
    bison::key_t field);

/**
 * @brief Record a component added to (@p added true) or removed from a
 *        prefab node. Removing a component the instance itself added drops
 *        its added-component record instead; adding back a removed prefab
 *        component drops the removed-component record.
 * @return An opaque undo token: which list changed and how, or nullopt if
 *         nothing was recorded.
 */
struct component_record_change {
  override_kind kind;
  bool added; ///< true: the record was added; false: it was removed.
  object* outermost;
  override_record record;
};
std::optional<component_record_change>
record_component_change(object& node, bison::key_t component, bool added);

/// @brief Revert a change returned by record_component_change().
void undo_component_change(const component_record_change& change);

} // namespace bdg::genie
