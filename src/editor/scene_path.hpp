// MIT License © 2026 Binary Dice Games
/**
 * @file scene_path.hpp
 * @brief Editor-side addressing over the scene graph: resolves a stable
 *        `object::"id"` (see object.hpp) or a layer's collection key back
 *        to a live `layer*`/`object*` within a loaded scene.
 */
#pragma once

#include <optional>

#include "src/bison/bison_object.hpp"

namespace bdg::genie {

class context;
class layer;
class object;

/**
 * @brief Addresses a single object by its stable id (see `object::"id"`'s
 * doc comment), scoped to one named, loaded scene.
 *
 * Survives the object being moved to a different parent -- unlike a
 * positional `"children"`-chain path, which would not (see
 * `spec/09_editor/DESIGN.md`).
 */
struct object_ref {
  bison::key_t scene_name;
  bison::key_t object_id;
};

/// @brief Same scene and same object id -- the only notion of equality
///        `object_ref` needs (never compared across different scenes).
bool operator==(const object_ref& a, const object_ref& b);

/**
 * @brief Resolve @p ref against the session's `scene_manager`.
 * @return The object, or `nullptr` if the named scene isn't loaded or
 *         `ref.object_id` is unknown within it.
 */
object* resolve_object(context& ctx, const object_ref& ref);

/**
 * @brief Resolve a layer by its own collection key within a named, loaded
 * scene.
 *
 * Layers are a flat, non-reparentable collection (unlike objects), so a
 * positional key is already a stable address for them -- no id scheme is
 * needed.
 *
 * @return The layer, or `nullptr` if the named scene isn't loaded or
 *         @p layer_key isn't one of its layers.
 */
layer* resolve_layer(context& ctx, bison::key_t scene_name, bison::key_t layer_key);

/**
 * @brief Where an object sits in its scene's tree: the owning layer's key,
 *        its immediate parent object (unset when top-level in the layer),
 *        and the collection key it is stored under in that parent -- the
 *        exact addressing `create_object_command`/`remove_object_command`/
 *        `duplicate_object_command` take.
 */
struct object_location {
  bison::key_t layer_key;
  std::optional<object_ref> parent_object;
  bison::key_t own_key;
};

/**
 * @brief Find @p ref's location by walking its scene's layers (DFS).
 * @return The location, or nullopt if the scene isn't loaded or the object
 *         isn't in it. O(n) in the scene's object count.
 */
std::optional<object_location> locate_object(context& ctx, const object_ref& ref);

/**
 * @brief Whether layer @p layer_key of scene @p scene_name is locked
 *        (`layer::locked()`, spec/09_editor/DESIGN.md section 3, "Layer
 *        visibility and lock"). False when the scene or layer is not loaded.
 */
/// @brief True if @p layer_key of @p scene_name is a sketch layer: it holds
///        sketch elements, never objects (spec/32_sketch_layer DESIGN 3.1).
bool is_sketch_layer(context& ctx, bison::key_t scene_name, bison::key_t layer_key);

bool is_layer_locked(context& ctx, bison::key_t scene_name, bison::key_t layer_key);

/**
 * @brief Whether @p ref's object lives in a locked layer. Uses the object's
 *        owning-layer back-pointer, falling back to `locate_object()` when
 *        it is not linked. False when the object is not found.
 */
bool is_object_locked(context& ctx, const object_ref& ref);

} // namespace bdg::genie
