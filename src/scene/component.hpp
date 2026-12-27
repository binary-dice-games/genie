// MIT License © 2026 Binary Dice Games
/**
 * @file component.hpp
 * @brief genie::component -- empty base for scene-object components,
 *        registered as "Component" in the "genie" bison namespace.
 */
#pragma once

#include "src/bison/bison_object.hpp"

#include <memory>

namespace bdg::genie {

class object;

// ── Hot field pointer cache ───────────────────────────────────────────────
//
// Scene-tree classes (`object`, and every `component` subclass) are walked
// once or more per frame by the render passes, `physics_manager`,
// `particle_manager`, etc., and read a handful of their own fields on
// (nearly) every visit -- e.g. `pose_component::"position"/"rotation"/
// "scale"` via `local_transform()`, called for every
// object every frame. A member read is cheaper than `findField()`'s lookup at
// that call volume, so each of those fields has a `bison::field_cache`. It
// holds where the field is, not its value, or that it is missing, so it needs
// no invalidation, whichever of `dynamic`'s write paths touches the field.
//
// These are free functions (rather than members, as wish's `ui_element`
// uses -- see its own identical doc comment) because more than one
// unrelated class hierarchy here needs them: `component` subclasses and
// `object` both cache hot fields, but `object` does not derive from
// `component`.

/// @brief `self.findField(key)` through @p cache, which must be a `mutable
///        bison::field_cache` member of @p self dedicated to this one field.
inline bison::field* cached_field(const bison::dynamic& self, bison::field_cache& cache, bison::key_t key) {
  return self.findField(key, cache);
}

/// @brief Like `cached_field()`, but returns the field's value as `T` (via
///        `field::get_as<T>()`, which cross-type-converts) or
///        @p default_value if the field is absent -- matches
///        `dynamic::get_as<T>(key, default_value)`'s semantics exactly, so
///        callers migrating from `get_as()` see no behavior change.
template <typename T>
T cached_field_or(const bison::dynamic& self, bison::field_cache& cache, bison::key_t key, T default_value) {
  bison::field* f = cached_field(self, cache, key);
  return f ? f->get_as<T>() : default_value;
}

/// @brief Like `cached_field()`, but never returns null: a field absent
///        from this instance and its prototype chain is created (as an
///        empty entry) via `operator[]` and cached. For a field that a hot
///        *write* path needs to mutate through a `field&` (e.g.
///        `field_vector_view`), not just read.
inline bison::field* ensured_field(bison::dynamic& self, bison::field_cache& cache, bison::key_t key) {
  if (bison::field* f = self.findField(key, cache))
    return f;
  return &self[key];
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

  /// @brief A base class key this component is also found under, or 0.
  ///        A subclass that keeps its base's behaviour (`TileSpriteComponent`
  ///        is a `TilemapComponent`) returns its base, so
  ///        `object::find_component()` and `layer::for_each_component()` for
  ///        the base find it too. Register the key with
  ///        `register_component_alias()`.
  virtual bison::key_t alias_class() const { return bison::key_t{0U}; }

  /// @brief Queues the owning object for sprite synchronization
  ///        (`layer::queue_sprite_sync()`), without re-culling it. For a
  ///        write that changes what its sprite shows. No-op when unattached.
  void queue_sprite_sync() const;

  /// @brief Marks the owning object dirty in its layer (`layer::mark_dirty()`),
  ///        for a write that moves or resizes what it draws: its culling boxes
  ///        are rebuilt. A plain field write does not do this. No-op when
  ///        unattached.
  void mark_owner_dirty() const;

  /// @brief For a writer that just set field @p key by itself, without a
  ///        setter: the layer keeps what it draws (`sprite_item`) and has to
  ///        be told. Marks the owner dirty when the field places, orders or
  ///        sizes what is drawn (a pose's transform, "sort_offset" and
  ///        "sort_order", "width", "height", "pivot"), and has the sprite
  ///        read again for any other.
  void note_field_write(bison::key_t key) const;

 protected:
  /// @brief The object this component is attached to, or null. Cheap: the
  ///        userdata is cast once.
  object* owner_object() const;

 private:
  // owner_object()'s memo of the current userdata's cast.
  mutable std::shared_ptr<bison::userdata> owner_ud_held_;
  mutable const component_owner* owner_ud_ = nullptr;
};

/// @brief Marks @p base as a class some component reports as its
///        `alias_class()`, so lookups of @p base also search subclasses.
///        Call at class registration; thread-safe; idempotent.
void register_component_alias(bison::key_t base);

/// @brief Whether some component class aliases @p base.
bool has_component_alias(bison::key_t base);

/**
 * @brief Register `component` as `"Component"` in the `"genie"` bison
 *        namespace.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_component();

} // namespace bdg::genie
