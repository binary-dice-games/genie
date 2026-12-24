// MIT License © 2026 Binary Dice Games
/**
 * @file scene_edits.hpp
 * @brief Undoable edits several editor panels offer: deleting and duplicating
 *        the selection, adding layers, and moving dragged objects. They work
 *        on the scene, not on a panel's rows, so they also reach selected
 *        objects of layers a panel does not show.
 */
#pragma once

#include "src/editor/scene_path.hpp"

#include "src/bison/bison_object.hpp"

#include <optional>
#include <utility>
#include <vector>

namespace bdg::genie {

class context;
class object;

/// @brief wish `drag_type`/`drop_type` of an object row (Hierarchy) or a
///        layer row (Layers panel). wish elements take one `drop_type`, and a
///        layer row takes both.
inline constexpr const char* kSceneRowDragType = "HierarchyObject";

/// @brief The objects of an `"objects"`/`"children"` collection with their
///        keys, in display order: `"sibling_order"`, ties by key.
/// @param children  May be null (no objects).
std::vector<std::pair<bison::key_t, object*>> ordered_objects(const bison::dynamic_ptr* children);

/// @brief Deletes the selected objects, or with none selected the selected
///        layer, and clears the selection.
void delete_selection(context& gs);

/// @brief Duplicates the selected objects (not again inside a selected
///        ancestor) and selects the copies.
void duplicate_selection(context& gs);

/// @brief Adds a layer in front of the others: an ordinary one becomes
///        selected, a sketch the active sketch.
void add_layer(context& gs, bison::key_t scene_name, bool sketch);

/// @brief Where dragged objects land.
struct object_drop {
  enum class place { before, after, inside };
  bison::key_t layer_key;           ///< The layer dropped on or in.
  std::optional<object_ref> object; ///< The object dropped on; unset: the layer's top level.
  place where = place::inside;      ///< Relative to `object`; ignored without one.
};

/**
 * @brief Moves the dragged object, or the whole selection when it is part of
 *        it, as one undo step. Objects inside another moved one travel with
 *        it; locked layers' objects and prefab nodes stay.
 * @return False if nothing moved: the target is a sketch or locked layer, is
 *         one of the moved objects or lies inside one.
 */
bool move_dragged_objects(context& gs, bison::key_t scene_name, bison::key_t dragged_id, const object_drop& drop);

} // namespace bdg::genie
