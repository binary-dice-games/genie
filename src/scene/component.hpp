// MIT License © 2026 Binary Dice Games
/**
 * @file component.hpp
 * @brief genie::component -- empty base for scene-object components,
 *        registered as "Component" in the "genie" bison namespace.
 */
#pragma once

#include "src/bison/bison_object.hpp"

namespace bdg::genie {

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
