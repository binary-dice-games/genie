// MIT License © 2026 Binary Dice Games
/**
 * @file prefab_codec.hpp
 * @brief Object subtree <-> `.prefab` JSON (spec/24_prefabs/DESIGN.md
 *        section 5.1).
 *
 * Format (version 1):
 * @code
 * { "genie_prefab": 1,
 *   "root": {
 *     "class": "Object", "node": "#1a2b3c4d",
 *     "fields": { "name": "Enemy" },
 *     "components": [ { "class": "PoseComponent", "fields": {} } ],
 *     "children": [ { "key": "Weapon", "class": "Object" } ] } }
 * @endcode
 * `"fields"` holds the instance's fields that differ from their class default
 * (field_codec.hpp's fields_to_json()), except the structural ones
 * (`"components"`, `"children"`) and `"id"`, which a
 * prefab writes only for objects another field references (see
 * `node_options`). `"key"` is a child's collection key, or a component's when it
 * differs from its class. Values use field_codec, so nothing is lost.
 */
#pragma once

#include "src/scene/field_codec.hpp"
#include "src/scene/object.hpp"

#include <memory>
#include <string>
#include <unordered_set>

namespace bdg::genie {

/// @brief Current `"genie_prefab"` format version.
inline constexpr int kPrefabFormatVersion = 1;

/// @brief What the object node codec keeps beyond a prefab's needs; scene
///        sources (scene_codec.hpp) set both.
struct node_options {
  /// Write every object's stable `"id"` (read back whenever present).
  bool all_ids = false;
  /// Keep a component whose class this build lacks as plain data, instead of
  /// skipping it.
  bool keep_unknown_components = false;
  /// Ids written even without `all_ids`: the targets of reference fields.
  std::unordered_set<bison::hash_t> referenced;
};

/// @brief One object and its subtree as a document node.
json object_to_node(const object& obj, const node_options& options);

/// @brief The name to write for child @p key of the object named @p name:
///        the registered one, else @p name when the key is its hash.
std::string child_key_name(bison::key_t key, const std::string& name);

/**
 * @brief Inverse of object_to_node(). Parent back-pointers are not linked
 *        (see `link_parents()`); an object without `"id"` gets 0.
 * @throws std::runtime_error on a malformed node or a corrupt value.
 */
std::shared_ptr<object> object_from_node(
    const json& node,
    const node_options& options);

/// @brief Serialize @p root and its subtree to a prefab JSON document.
json to_prefab_json(const object& root);

/// @brief Serialize @p root to deterministic prefab file text
///        (baked::document_text()).
std::string to_prefab_text(const object& root);

/**
 * @brief Build an object subtree from a prefab JSON document.
 *
 * Every object gets `"id"` 0; the caller assigns ids. Parent back-pointers
 * are linked (`link_parents()`). An unknown object class falls back to
 * `"Object"` and an unknown component class is skipped, each with a logged
 * warning.
 *
 * @throws std::runtime_error if the document is not a prefab (missing
 *         `"genie_prefab"`/`"root"`, newer version) or a value is corrupt.
 */
std::shared_ptr<object> from_prefab_json(const json& doc);

/// @brief Parse @p text and call from_prefab_json().
/// @throws std::runtime_error on malformed JSON or a bad document.
std::shared_ptr<object> from_prefab_text(const std::string& text);

/**
 * @brief Point every component's `component_owner` back at its own object
 *        throughout @p root's subtree.
 *
 * `clone_ptr()` copies userdata shallowly, so a cloned subtree's components
 * still name the *original* objects as owners; call this on every copy.
 */
void relink_component_owners(object& root);

/// @brief Every object in @p root's subtree, @p root first (pre-order).
template <typename F>
void for_each_subtree_object(object& root, F&& fn) {
  fn(root);
  auto* children = root.findField<bison::dynamic_ptr>(bison::key_t{"children"});
  if (!children || !*children)
    return;
  (*children)->forEachChild<object>(
      [&](bison::key_t, object& child) { for_each_subtree_object(child, fn); });
}

} // namespace bdg::genie
