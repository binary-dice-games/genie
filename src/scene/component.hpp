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

// ── Hot field pointer cache ───────────────────────────────────────────────
//
// Scene-tree classes (`object`, and every `component` subclass) are walked
// once or more per frame by the render passes, `physics_manager`,
// `particle_manager`, etc., and read a handful of their own fields on
// (nearly) every visit -- e.g. `pose_component::"position"/"rotation"/
// "scale"/"depth"` via `local_transform()`/`depth()`, called for every
// object every frame. Even though `bison::dynamic::findField()` is already
// O(1) via its own pointer cache, a warm `unordered_map` lookup still costs
// more than a plain member read at that call volume.
//
// `bison::dynamic` never erases a *named*-key field once created (the only
// erase paths operate strictly on the numeric/array-index range -- see
// `extern/wish/CLAUDE.md`'s "Performance: hot-path bison::dynamic field
// access" section, which this mirrors), and its `fields_` map never
// invalidates pointers/references to existing elements on insert/erase of
// other keys. So once a named field exists on an instance, its `field*` is
// stable for that instance's
// lifetime, and caching the pointer (not the field's value) is always safe:
// reading through it observes the live value with no invalidation logic
// needed, regardless of which of `dynamic`'s independent write paths
// (`operator[]`, `as<T>()`, `addField()`, a direct `field*` mutation)
// touched the field.
//
// These are free functions (rather than members, as wish's `ui_element`
// uses -- see its own identical doc comment) because more than one
// unrelated class hierarchy here needs them: `component` subclasses and
// `object` both cache hot fields, but `object` does not derive from
// `component`.

/// @brief Resolve and cache `self.findField(key)` in `*cache`, reusing it on
///        every later call. `*cache` must be a `mutable bison::field*`
///        member dedicated to this one field.
inline bison::field* cached_field(const bison::dynamic& self, bison::field*& cache, bison::key_t key) {
  if (!cache)
    cache = self.findField(key);
  return cache;
}

/// @brief Like `cached_field()`, but returns the field's value as `T` (via
///        `field::get_as<T>()`, which cross-type-converts) or
///        @p default_value if the field is absent -- matches
///        `dynamic::get_as<T>(key, default_value)`'s semantics exactly, so
///        callers migrating from `get_as()` see no behavior change.
template <typename T>
T cached_field_or(const bison::dynamic& self, bison::field*& cache, bison::key_t key, T default_value) {
  bison::field* f = cached_field(self, cache, key);
  return f ? f->get_as<T>() : default_value;
}

/// @brief Like `cached_field()`, but never returns null: a field absent
///        from this instance and its prototype chain is created (as an
///        empty entry) via `operator[]` and cached. For a field that a hot
///        *write* path needs to mutate through a `field&` (e.g.
///        `field_vector_view`), not just read.
inline bison::field* ensured_field(bison::dynamic& self, bison::field*& cache, bison::key_t key) {
  if (!cache)
    cache = &self[key];
  return cache;
}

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
 * `sprite_component`, `light_component`, ...), attached to an `object` via
 * its `"components"` field.
 *
 * Inherits `bison::cloneable_dynamic<component>` so `clone_ptr()` on a plain
 * `component` reference preserves its concrete subtype. Concrete component
 * subclasses still need their own manual `clone_ptr()` override (see
 * `bison::cloneable_dynamic`'s doc comment on multi-level hierarchies, and
 * `texture_asset`/`sprite_component` for the established pattern).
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
