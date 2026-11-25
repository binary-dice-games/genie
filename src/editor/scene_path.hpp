// MIT License © 2026 Binary Dice Games
/**
 * @file scene_path.hpp
 * @brief Editor-side addressing over the scene graph: resolves a stable
 *        `object::"id"` (see object.hpp) or a layer's collection key back
 *        to a live `layer*`/`object*` within a loaded scene.
 */
#pragma once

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

} // namespace bdg::genie
