// MIT License © 2026 Binary Dice Games
/**
 * @file object.hpp
 * @brief genie::object -- the ECS entity of the scene graph, registered as
 *        "Object" in the "genie" bison namespace.
 */
#pragma once

#include "src/math/facing.hpp"
#include "src/math/transform2d.hpp"
#include "src/scene/component.hpp"
#include "src/scene/texture_filter_field.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace bdg::genie {

class layer;
class object_parent;
class animated_sprite_component;
class light_component;
class occluder_component;
class particle_emitter_component;
class pose_component;
class sprite_component;
class text_component;
class tilemap_component;
class video_component;

/// @brief The components an object remembers once looked up, absent ones
///        included (spec/66 CPU-5): the ones asked for every frame.
enum class hot_component : uint8_t {
  pose,
  sprite,
  animated_sprite,
  text,
  tilemap,
  emitter,
  occluder,
  video,
  light,
  tile_sprite,
};
inline constexpr size_t kHotComponents = 10;

/// @brief The slot of a component type `object::component_as<T>()` can return.
template <class T>
struct hot_slot_of;
template <>
struct hot_slot_of<pose_component> {
  static constexpr hot_component value = hot_component::pose;
};
template <>
struct hot_slot_of<sprite_component> {
  static constexpr hot_component value = hot_component::sprite;
};
template <>
struct hot_slot_of<animated_sprite_component> {
  static constexpr hot_component value = hot_component::animated_sprite;
};
template <>
struct hot_slot_of<text_component> {
  static constexpr hot_component value = hot_component::text;
};
template <>
struct hot_slot_of<tilemap_component> {
  static constexpr hot_component value = hot_component::tilemap;
};
template <>
struct hot_slot_of<particle_emitter_component> {
  static constexpr hot_component value = hot_component::emitter;
};
template <>
struct hot_slot_of<occluder_component> {
  static constexpr hot_component value = hot_component::occluder;
};
template <>
struct hot_slot_of<video_component> {
  static constexpr hot_component value = hot_component::video;
};
template <>
struct hot_slot_of<light_component> {
  static constexpr hot_component value = hot_component::light;
};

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
 *  - `"visible"` (`bool`, default `true`) -- `false` hides this object and its
 *    whole subtree from drawing, lighting and picking; simulation is not
 *    affected (spec/37_animation_system/DESIGN.md section 3.1).
 *  - `"id"` (`bison::key_t`) -- stable identifier assigned once, at
 *    creation, by `object::create()`. Unlike a `"children"`-collection key
 *    (which can change if the object is moved to a different parent), the
 *    id never changes for the object's lifetime -- it is how code outside
 *    the scene graph (the editor, gameplay scripts) addresses "that
 *    specific object" across frames without its reference breaking on a
 *    reparent. Resolved via `scene::find_object()`, not by walking
 *    `"children"` collections.
 *
 * `world_transform()` needs a parent back-reference to walk up the tree.
 * Per bison's `dynamic_ptr` tree-only (not graph) serialization, that
 * back-reference must not itself be a serialized field -- it is held via
 * the `object_parent` `bison::userdata` payload, set by `link_parents()`
 * after a scene tree is built/deserialized (see that function's comment).
 *
 * ## Subclassing for scripting/extension
 *
 * `object` can be subclassed like any other `bison::cloneable_dynamic`
 * hierarchy in this codebase -- the same pattern `texture_asset` already
 * uses to extend `asset` (`src/assets/texture_asset.hpp/.cpp`):
 *
 * @code
 * class my_object : public object {
 *  public:
 *   explicit my_object(bison::dynamic&& base) : object(std::move(base)) {}
 *
 *   // Multi-level cloneable_dynamic override, same as texture_asset's own
 *   // (object's own mixin only covers `object` itself).
 *   bison::dynamic_ptr clone_ptr() const override {
 *     bison::dynamic_ptr result{std::make_shared<my_object>(bison::dynamic{})};
 *     clone_into(*result);
 *     return result;
 *   }
 * };
 *
 * void register_my_object() {
 *   auto proto = dynamic_ptr{"MyObject"_rkey, {}};
 *   proto->addField("health"_rkey, field{int32_t{100}, attr<DisplayName>("Health"), attr<Category>("Gameplay")});
 *   (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("My Object"));
 *   (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Gameplay"));
 *   dynamic::addClass("genie"_key, std::move(proto), "Object"_key,
 *                      dynamic::make_factory<my_object>("genie"_key, "MyObject"_key));
 * }
 * @endcode
 *
 * Registering with parent `"Object"_key` (instead of `key_t{0U}`) makes the
 * subclass inherit `"components"`/`"children"`/`"name"`/`"id"` through
 * bison's prototype chain, and is what the Hierarchy window's "Create"
 * picker and the Inspector's own-class section (`src/editor/
 * hierarchy_window.cpp`, `src/editor/inspector_window.cpp`) use to find
 * every registered `object` descendant (walking `PARENT` transitively, not
 * just one level) -- the class-level `DisplayName`/`Category` attributes
 * above are exactly what populates and organizes that picker. No engine or
 * `object` code needs to change to add a new subclass: `dynamic::
 * create_instance()`/`dynamic::deserialize_instance()` already construct
 * the right concrete type by registered class name.
 */
class object : public bison::cloneable_dynamic<object> {
 public:
  explicit object(bison::dynamic&& base) : cloneable_dynamic(std::move(base)) {}

  /**
   * @brief Instantiate a new `"genie"`/`"Object"` with a fresh, stable
   * `"id"` and the given `"name"`.
   *
   * Every object-creating call site (demo scene construction, the editor's
   * `create_object_command`, future gameplay spawn code) should go through
   * this rather than calling `bison::dynamic::instantiate<object>()`
   * directly, so nothing forgets to assign an id -- see `"id"`'s field doc
   * comment above.
   *
   * @param name  Initial `"name"` field value.
   * @return Newly created object, not yet attached to any parent.
   */
  static std::shared_ptr<object> create(const std::string& name);

  /// @brief Attach or replace a component, keyed by its own registered
  ///        class (e.g. `"PoseComponent"_key`). No-op if `"components"`
  ///        isn't a `dynamic_ptr` field (should not happen for a properly
  ///        registered `object`). Sets @p comp's `component_owner` userdata
  ///        to point back at `*this` (see `component.hpp`), so e.g.
  ///        `pose_component::set_position()` can find its owning object.
  void set_component(bison::key_t class_key, bison::dynamic_ptr comp);

  /// @brief Look up a previously attached component by its registered
  ///        class. For the `hot_component` classes the answer, also "none",
  ///        is remembered until the components change.
  /// @return The component, or `nullptr` if none is attached under
  ///         @p class_key.
  component* find_component(bison::key_t class_key) const;

  /// @brief `find_component()` of a hot class, cast to @p T; the cast too is
  ///        made once. The caller includes @p T's header.
  template <class T>
  T* component_as() const {
    constexpr auto slot = static_cast<size_t>(hot_slot_of<T>::value);
    component* found = hot(slot);
    hot_entry& entry = hot_[slot];
    if (!(hot_typed_ & (1u << slot))) {
      entry.typed = dynamic_cast<T*>(found);
      hot_typed_ |= static_cast<uint16_t>(1u << slot);
    }
    return static_cast<T*>(entry.typed);
  }

  /// @brief Forgets the remembered components. `set_component()`,
  ///        `remove_component()`, the collection helpers, `link_parents()` and
  ///        replacing the `"components"` field are seen without it; call it
  ///        after writing an entry into the collection by hand.
  void components_changed();

  /// @brief Detach a previously attached component, keyed by its own
  ///        registered class. No-op if none is attached under
  ///        @p class_key. This is the only supported way to detach a
  ///        single component (as opposed to removing the whole object) --
  ///        mutating the `"components"` collection directly instead would
  ///        leave the owning `layer`'s component index
  ///        (spec/04_scene_graph/DESIGN.md's "Component index" section) stale.
  void remove_component(bison::key_t class_key);

  /// @brief Attach or replace a named child object, linking its subtree's
  ///        parent/owning-layer back-pointers (`link_parents()`) and
  ///        invalidating the owning layer's component index.
  void add_child(bison::key_t name, bison::dynamic_ptr child);

  /// @brief The direct children, in the Hierarchy's order (`sibling_order()`,
  ///        then key).
  std::vector<object*> ordered_children() const;

  /// @brief The nearest descendant with the given `"name"`, level by level in
  ///        the Hierarchy's order; `nullptr` when there is none.
  object* find_child(const std::string& name) const;

  /// @brief This object's `pose_component`, or `nullptr`.
  pose_component* pose() const;

  /// @brief The parent set by `link_parents()`, or `nullptr` for a root or
  ///        an unlinked object. Memoizes the `object_parent` cast of the
  ///        current userdata; a new userdata is seen at the next call.
  object* linked_parent() const;

  /// @brief The layer this object is linked into, or `nullptr`; memoized
  ///        with `linked_parent()`.
  layer* owning_layer() const;

  /// @brief This object's world transform: its own `pose_component`'s
  ///        `local_transform()` (identity if it has none) composed with its
  ///        parent's `world_transform()`, all the way to the root. Requires
  ///        `link_parents()` to have been called since the tree was last
  ///        structurally changed, or every object is treated as a root.
  transform2d world_transform() const;

  /// @brief Where the object looks in the world: its pose's `"facing"` turned
  ///        by every ancestor's (spec/64_directional_sprites section 2.1).
  facing world_facing() const;

  /// @brief Where the object is drawn: `world_transform()` with every
  ///        `pose_component::draw_offset()` of the chain added. Only for
  ///        rendering and culling.
  transform2d draw_transform() const;

  /// @brief Cached `get_as<key_t>("id"_key, key_t{0U})`. Every per-frame
  ///        manager (render, physics, particles, audio, animation, video)
  ///        reads an object's stable id at least once per object per tick to
  ///        key its own live-state map -- see `component.hpp`'s "Hot field
  ///        pointer cache" section.
  bison::key_t id() const { return cached_field_or<bison::key_t>(*this, id_field_, bison::key_t{"id"}, bison::key_t{}); }

  /// @brief This object's own `"visible"` field (see visible_in_tree()).
  /// @brief Cached `"texture_filter"`: how the images of this object and of
  ///        everything under it are sampled; none (`"Inherit"`): as above it
  ///        (`filter_in_tree()`).
  std::optional<genie::texture_filter> filter() const {
    return texture_filter_of(cached_field_or<bison::key_t>(
        *this, texture_filter_field_, bison::key_t{"texture_filter"}, bison::key_t{"Inherit"}));
  }
  bool visible() const { return cached_field_or<bool>(*this, visible_field_, bison::key_t{"visible"}, true); }

  /// @brief The key it was attached under in its layer's `"objects"`, or a
  ///        zero key (`object_parent::entry`).
  bison::key_t collection_entry() const;

  /// @brief `"sibling_order"`: its place among its siblings in the Hierarchy.
  int32_t sibling_order() const {
    return cached_field_or<int32_t>(*this, sibling_order_field_, bison::key_t{"sibling_order"}, 0);
  }

 private:
  mutable bison::field_cache id_field_;
  mutable bison::field_cache components_field_;
  mutable bison::field_cache visible_field_;
  mutable bison::field_cache texture_filter_field_;
  mutable bison::field_cache sibling_order_field_;

  /// One remembered component. `held` keeps it alive, so a write that went
  /// around the object leaves a stale pointer, never a dangling one.
  struct hot_entry {
    std::shared_ptr<bison::dynamic> held;
    component* found = nullptr;
    void* typed = nullptr; ///< `found` as the slot's type, once asked for.
  };
  component* hot(size_t slot) const;
  component* lookup_component(bison::key_t class_key, std::shared_ptr<bison::dynamic>* held) const;
  void forget_hot() const;

  mutable std::array<hot_entry, kHotComponents> hot_{};
  mutable std::shared_ptr<bison::dynamic> hot_collection_; ///< What `hot_` was read from.
  mutable uint16_t hot_known_ = 0;
  mutable uint16_t hot_typed_ = 0;

  // linked_parent() memo (spec/59_main_loop_performance/DESIGN.md section
  // 3.3). The held pointer keeps the userdata alive, so an address compare
  // cannot match a different object that reused the memory.
  const object_parent* parent_data() const;

  mutable std::shared_ptr<bison::userdata> parent_ud_held_;
  mutable const object_parent* parent_ud_ = nullptr;
};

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
  /// The object's key in the layer's `"objects"` (top-level objects only),
  /// which breaks ties between equal `"sibling_order"`s.
  bison::key_t entry{0U};
};

/**
 * @brief Recursively sets every descendant's parent back-pointer (via the
 * `object_parent` userdata payload) to point at its direct parent.
 *
 * Also propagates @p root's own `object_parent::owning_layer` (if any --
 * see `layer::link_objects()`, which sets it before calling this) down to
 * every descendant's `object_parent`, so a moved descendant deep in the
 * tree can still find its owning `layer` to mark cells dirty. It also
 * links every component of @p root and its descendants to its object
 * (`component_owner`), as `object::set_component()` does, so components
 * deserialized with a scene can mark their object dirty too (a
 * `pose_component` setter moving a loaded object re-indexes its subtree).
 *
 * Call once after building or deserializing a scene, and again after any
 * structural change to a `"children"` collection made by writing it
 * directly (a child removed, or moved to a different parent) before relying
 * on `world_transform()`. `object::add_child()` calls it itself.
 * @p root itself is left with no parent set (it has none in this subtree).
 */
void link_parents(object& root);

/// @brief Whether any object of @p root's subtree carries an owning-layer
///        link: it is (or was) in a layer, so attaching it again may move
///        it rather than add it. `layer::add_object()` and
///        `object::add_child()` index a never-linked subtree precisely and
///        fall back to invalidating the component index otherwise. Call it
///        before relinking.
bool subtree_linked_to_a_layer(const object& root);

/// @brief Whether @p obj and every one of its ancestors is visible. Requires
///        linked parents, like `object::world_transform()`.
bool visible_in_tree(const object& obj);

/// @brief `object::filter()` of the nearest of @p obj and its parents that has
///        one (spec/73_texture_filtering/DESIGN.md).
std::optional<texture_filter> filter_in_tree(const object& obj);

/// @brief The world height of @p obj (world units): its own position's `z`
///        plus its ancestors' (spec/56_scene_grid/DESIGN.md 3.2). Requires
///        linked parents.
float height_of(const object& obj);

/**
 * @brief Insert @p entry under @p entry_key into @p owner's named-collection
 * field @p field_name (e.g. `object::"children"`, `object::"components"`,
 * `layer::"objects"`, `scene::"layers"`), used by every collection mutator
 * in the scene graph (`object::add_child()`, `layer::add_object()`, ...).
 *
 * Builds and assigns a **wholly new** `dynamic_ptr` rather than mutating
 * whatever `owner[field_name]` currently holds in place, unless that
 * collection is one this function created for @p owner (marked with a
 * userdata naming its owner): then it inserts in place, so adding to a
 * large collection is O(log n), not a copy
 * (spec/59_main_loop_performance/DESIGN.md section 3.4). This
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
 * @brief Inverse of `set_collection_entry()`: removes @p entry_key from
 * @p owner's named-collection field @p field_name and returns the removed
 * entry.
 *
 * Unlike `set_collection_entry()`, this mutates the collection's
 * `dynamic_ptr` *in place* (via `bison::dynamic::erase()`) rather than
 * rebuilding a wholly new one -- safe here because by the time there is
 * something to remove, the collection field can only be non-empty because a
 * prior `set_collection_entry()` call already replaced the class
 * prototype's shared empty default with a per-instance-owned `dynamic_ptr`
 * (see that function's doc comment on the aliasing hazard this avoids); an
 * in-place erase at this point can no longer alias any other instance's
 * collection.
 *
 * @param owner       Object whose collection field to mutate.
 * @param field_name  Name of the collection field (e.g. `object::"children"`,
 *                    `layer::"objects"`, `scene::"layers"`).
 * @param entry_key   Key of the entry to remove.
 * @return The removed entry, or an empty `dynamic_ptr` if @p field_name
 *         isn't a populated collection or doesn't contain @p entry_key.
 */
bison::dynamic_ptr remove_collection_entry(bison::dynamic& owner, bison::key_t field_name, bison::key_t entry_key);

/**
 * @brief Register `object` as `"Object"` in the `"genie"` bison namespace,
 *        with parent `key_t{0U}` (no bison parent class -- it descends from
 *        `dynamic` directly, not from `component`/`asset`).
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_object();

} // namespace bdg::genie
