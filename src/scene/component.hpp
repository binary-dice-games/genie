// MIT License © 2026 Binary Dice Games
/**
 * @file component.hpp
 * @brief genie::component -- empty base for scene-object components,
 *        registered as "Component" in the "genie" bison namespace.
 */
#pragma once

#include "src/bison/bison_object.hpp"

namespace bdg::genie {

class object;

/**
 * @brief `bison::userdata` payload holding a non-owning back-pointer from a
 * component to the `object` it's attached to, set by `object::set_component()`.
 *
 * Never serialized (same reasoning as `object_parent` in `object.hpp`):
 * lets a component (e.g. `pose_component::set_position()`) find its owning
 * object -- and, through that object's own `object_parent` userdata, its
 * owning `layer` -- without a `dynamic_ptr` cycle back up the tree.
 */
class component_owner : public bison::userdata {
 public:
  object* owner = nullptr;
};

/**
 * @brief Empty base class for scene-object components (`pose_component`,
 * `mesh_component`, `material_component`, ...), attached to an `object` via
 * its `"components"` field.
 *
 * Inherits `bison::cloneable_dynamic<component>` so `clone_ptr()` on a plain
 * `component` reference preserves its concrete subtype. Concrete component
 * subclasses still need their own manual `clone_ptr()` override (see
 * `bison::cloneable_dynamic`'s doc comment on multi-level hierarchies, and
 * `texture_asset`/`material_asset` for the established pattern).
 */
class component : public bison::cloneable_dynamic<component> {
 public:
  explicit component(bison::dynamic&& base) : cloneable_dynamic(std::move(base)) {}
};

/**
 * @brief Register `component` as `"Component"` in the `"genie"` bison
 *        namespace.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_component();

} // namespace bdg::genie
