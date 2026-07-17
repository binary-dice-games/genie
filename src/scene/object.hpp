// MIT License © 2026 Binary Dice Games
/**
 * @file object.hpp
 * @brief genie::object -- the ECS entity of the scene graph, registered as
 *        "Object" in the "genie" bison namespace.
 */
#pragma once

#include "src/math/transform2d.hpp"
#include "src/scene/component.hpp"

#include <string>

namespace bdg::genie {

/**
 * @brief The scene graph's entity: a named node holding components and
 * nested child objects.
 *
 * Fields (registered by `register_object()`):
 *  - `"components"` (`dynamic_ptr`) -- named collection of `component`
 *    instances, keyed by the component's registered class name (e.g.
 *    `"PoseComponent"_key`) -- matches wish's `Element::"children"` pattern
 *    for a generic named collection field. One component per class per
 *    object.
 *  - `"children"` (`dynamic_ptr`) -- named collection of nested `object`s,
 *    same collection pattern. A child object's `pose_component` is relative
 *    to its parent (see `world_transform()`).
 *  - `"name"` (`std::string`) -- for lookup/debugging.
 *
 * `world_transform()` needs a parent back-reference to walk up the tree.
 * Per bison's `dynamic_ptr` tree-only (not graph) serialization, that
 * back-reference must not itself be a serialized field -- it is held via
 * the `object_parent` `bison::userdata` payload, set by `link_parents()`
 * after a scene tree is built/deserialized (see that function's comment).
 */
class object : public bison::cloneable_dynamic<object> {
 public:
  explicit object(bison::dynamic&& base) : cloneable_dynamic(std::move(base)) {}

  /// @brief Attach or replace a component, keyed by its own registered
  ///        class (e.g. `"PoseComponent"_key`). No-op if `"components"`
  ///        isn't a `dynamic_ptr` field (should not happen for a properly
  ///        registered `object`). Sets @p comp's `component_owner` userdata
  ///        to point back at `*this` (see `component.hpp`), so e.g.
  ///        `pose_component::set_position()` can find its owning object.
  void set_component(bison::key_t class_key, bison::dynamic_ptr comp);

  /// @brief Look up a previously attached component by its registered
  ///        class.
  /// @return The component, or `nullptr` if none is attached under
  ///         @p class_key.
  component* find_component(bison::key_t class_key) const;

  /// @brief Attach or replace a named child object.
  void add_child(bison::key_t name, bison::dynamic_ptr child);

  /// @brief This object's world transform: its own `pose_component`'s
  ///        `local_transform()` (identity if it has none) composed with its
  ///        parent's `world_transform()`, all the way to the root. Requires
  ///        `link_parents()` to have been called since the tree was last
  ///        structurally changed, or every object is treated as a root.
  transform2d world_transform() const;
};

class layer;

/**
 * @brief `bison::userdata` payload holding a non-owning parent
 * back-pointer, set by `link_parents()`, plus a non-owning back-pointer to
 * the `layer` this object's subtree belongs to, set by `layer::link_objects()`
 * and propagated down to every descendant by `link_parents()`.
 *
 * Never serialized and never meaningfully copied: `bison::dynamic`'s
 * `clone_into()`/copy constructor shallow-copy the `userdata` slot, so a
 * cloned tree's parent/owning-layer pointers still point into the
 * *original* tree until `link_parents()`/`layer::link_objects()` is called
 * again on the clone.
 */
class object_parent : public bison::userdata {
 public:
  object* parent = nullptr;
  layer* owning_layer = nullptr;
};

/**
 * @brief Recursively sets every descendant's parent back-pointer (via the
 * `object_parent` userdata payload) to point at its direct parent.
 *
 * Also propagates @p root's own `object_parent::owning_layer` (if any --
 * see `layer::link_objects()`, which sets it before calling this) down to
 * every descendant's `object_parent`, so a moved descendant deep in the
 * tree can still find its owning `layer` to mark cells dirty.
 *
 * Call once after building or deserializing a scene, and again after any
 * structural change to a `"children"` collection (a child added, removed,
 * or moved to a different parent) before relying on `world_transform()`.
 * @p root itself is left with no parent set (it has none in this subtree).
 */
void link_parents(object& root);

/**
 * @brief Insert @p entry under @p entry_key into @p owner's named-collection
 * field @p field_name (e.g. `object::"children"`, `object::"components"`,
 * `layer::"objects"`, `scene::"layers"`), used by every collection mutator
 * in the scene graph (`object::add_child()`, `layer::add_object()`, ...).
 *
 * Always builds and assigns a **wholly new** `dynamic_ptr` rather than
 * mutating whatever `owner[field_name]` currently holds in place. This
 * matters because a freshly-instantiated `dynamic` that has never had
 * @p field_name explicitly assigned holds the *class prototype's own*
 * default `dynamic_ptr` value, lazily copied by reference (bison's
 * `dynamic_ptr` is a `shared_ptr`, so the copy aliases the same pointee) --
 * every other not-yet-written instance of the same class shares that exact
 * default object. Mutating it in place would silently corrupt every
 * sibling instance's (and the prototype's own) default collection, which is
 * how to reproduce infinite `link_parents()` recursion: two objects'
 * default `"children"` unintentionally aliasing the same map lets one
 * object appear as its own descendant. `wish::ui_importer`/`file_dialog.cpp`
 * follow the same wholesale-replace convention for this exact reason.
 */
void set_collection_entry(bison::dynamic& owner, bison::key_t field_name, bison::key_t entry_key,
                           bison::dynamic_ptr entry);

/**
 * @brief Register `object` as `"Object"` in the `"genie"` bison namespace,
 *        with parent `key_t{0U}` (no bison parent class -- it descends from
 *        `dynamic` directly, not from `component`/`asset`).
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_object();

} // namespace bdg::genie
