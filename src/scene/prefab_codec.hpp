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
 * `"fields"` holds every field the instance itself holds except the
 * structural ones (`"components"`, `"children"`) and `"id"`, which is never
 * written. `"key"` is a child's collection key, or a component's when it
 * differs from its class. Values use field_codec, so nothing is lost.
 */
#pragma once

#include "src/scene/field_codec.hpp"
#include "src/scene/object.hpp"

#include <memory>
#include <string>

namespace bdg::genie {

/// @brief Current `"genie_prefab"` format version.
inline constexpr int kPrefabFormatVersion = 1;

/// @brief Serialize @p root and its subtree to a prefab JSON document.
json to_prefab_json(const object& root);

/// @brief Serialize @p root to deterministic prefab file text (2-space
///        indented, trailing newline).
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

/// @brief The prototype field @p field_key of class @p klass (searching
///        its parent chain in the "genie" namespace), or null.
const bison::field* class_field_proto(
    bison::key_t klass,
    bison::key_t field_key);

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
