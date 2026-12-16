// MIT License © 2026 Binary Dice Games
/**
 * @file object_ref.hpp
 * @brief genie::ObjectRef -- component fields that reference another scene
 *        object by its stable id, and what keeps them valid when objects are
 *        copied.
 */
#pragma once

#include "src/bison/bison_object.hpp"

#include <string>
#include <unordered_map>
#include <unordered_set>

namespace bdg::genie {

class object;

/**
 * Marks a `bison::key_t` component field as holding the stable `"id"` of
 * another object of the same scene (0: none). The Inspector shows a slot that
 * accepts an object dragged from the Hierarchy. Pair it with `Hidden` so no
 * plain row is shown.
 */
class ObjectRef : public bison::attribute {
 public:
  /// @param component Component class the referenced object must have (e.g.
  ///        "TextComponent"), or empty to accept any object.
  explicit ObjectRef(std::string component = {}) : component_(std::move(component)) {}

  const std::string& component() const { return component_; }

 private:
  std::string component_;
};

/// @brief Old object id to new object id.
using object_id_map = std::unordered_map<bison::hash_t, bison::hash_t>;

/// @brief Rewrite every ObjectRef field in @p root's subtree whose value is a
///        key of @p ids. References outside the map are left alone.
void remap_object_refs(object& root, const object_id_map& ids);

/// @brief Give @p root and its descendants fresh stable ids, keeping the
///        references among them. Use for every copy of a subtree.
void assign_fresh_object_ids(object& root);

/// @brief The ids named by any ObjectRef field in @p root's subtree.
std::unordered_set<bison::hash_t> referenced_object_ids(const object& root);

} // namespace bdg::genie
