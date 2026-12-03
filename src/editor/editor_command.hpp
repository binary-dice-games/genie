// MIT License © 2026 Binary Dice Games
/**
 * @file editor_command.hpp
 * @brief The editor's undo/redo command primitives: create/remove an
 *        object, attach/detach a component, set a field, and call a
 *        method -- the three kinds `bison::dynamic` supports (see
 *        `spec/09_editor/DESIGN.md`), plus the component-attachment pair
 *        needed to make components themselves addable/removable.
 */
#pragma once

#include "src/math/transform2d.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/editor/history_kind.hpp"
#include "src/editor/scene_path.hpp"
#include "src/scene/prefab_links.hpp"

#include "src/bison/bison_object.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace bdg::genie {

class context;
class object;

/// @brief One field a command sets.
struct edited_property {
  object_ref target;
  bison::key_t component{0U}; ///< 0: the object itself.
  bison::key_t field;
};

/**
 * @brief Write @p value into the live field @p target keeping an enum
 *        field's attributes: an edit carries a bare value, and assigning the
 *        whole field would strip the `Enum` the inspector needs to accept
 *        the next change. Other field types are assigned as a whole.
 */
void assign_field_value(bison::field& target, const bison::field& value);

/**
 * @brief Base type for the editor's undo/redo command queue
 * (`editor_manager`).
 *
 * Three primitive kinds exist, per the editor's design contract:
 * create/remove (an object via `create_object_command`/
 * `remove_object_command`, or a component via `add_component_command`/
 * `remove_component_command` -- the same "create/remove" kind applied one
 * level deeper in the object's tree), `set_field_command` (set a field, on
 * an object or on one of its components), and `call_method_command` (call
 * a method). Every scene mutation the editor makes -- regardless of which
 * UI action triggered it -- goes through one of these six concrete
 * subclasses; there is no generic closure-based command type.
 */
class editor_command {
 public:
  virtual ~editor_command() = default;

  /// @brief Apply this command's forward action.
  virtual void redo(context& ctx) = 0;

  /// @brief Reverse this command's forward action, restoring prior state.
  virtual void undo(context& ctx) = 0;

  /// @brief Short generic text ("Set Field"); the fallback when no
  ///        descriptive label was captured. Not used for equality or dispatch.
  virtual std::string description() const = 0;

  /**
   * @brief Builds the descriptive history label (spec/29_undo_history
   *        section 5.2) from the current state, e.g. `Move "Player" to
   *        (120, 48)`. Called before the command mutates anything. Default:
   *        `description()`.
   */
  virtual std::string describe(context& ctx) const {
    (void)ctx;
    return description();
  }

  /// @brief The label captured by `capture_label()`, else `description()`.
  std::string label() const {
    return label_.empty() ? description() : label_;
  }

  /// @brief Caches `describe(ctx)` as the label; later calls keep the first
  ///        one. `editor_manager::execute()` calls it before `redo()`.
  void capture_label(context& ctx) {
    if (label_.empty())
      label_ = describe(ctx);
  }

  /**
   * @brief The object/component fields this command sets, so record mode can
   *        key them (spec/37_animation_system section 7.2). Default: none
   *        (the command is never recorded).
   */
  virtual std::vector<edited_property> edited_properties(context& ctx) const {
    (void)ctx;
    return {};
  }

  /// @brief Put the live values back to what they were before this command,
  ///        for a command whose gesture already applied them (a gizmo drag).
  virtual void revert_live(context& ctx) {
    (void)ctx;
  }

  /// @brief True for a command that edits sketch content
  ///        (spec/32_sketch_layer DESIGN 9): MCP `undo`/`redo`/
  ///        `jump_to_history` refuse to traverse it, so an agent can never
  ///        revert or replay the user's drawing. Groups report true when any
  ///        child does.
  virtual bool is_sketch() const { return false; }

  /// @brief Icon category for the History panel. Default: `other`.
  virtual history_kind kind() const {
    return history_kind::other;
  }

  /// @brief Labels of a group's children, oldest first, at most @p limit.
  ///        Default: none (not a group).
  virtual std::vector<std::string> child_labels(size_t limit) const {
    (void)limit;
    return {};
  }

  /// @brief Number of a group's children (0: not a group).
  virtual size_t child_count() const {
    return 0;
  }

  /**
   * @brief Absorbs @p next, a later edit of the same property in the same
   *        gesture (spec/29_undo_history section 6): on success this command
   *        keeps its own undo state, takes @p next's new value and label,
   *        and @p next is discarded. @p next has already run.
   * @return Whether @p next was absorbed. Default: never.
   */
  virtual bool try_merge(editor_command& next) {
    (void)next;
    return false;
  }

  /// @brief Whether running this command now would edit a locked layer or
  ///        an object in one (`layer::locked()`). `editor_manager::execute()`
  ///        refuses such a command (it never runs or enters the undo
  ///        stack); undo/redo of commands already on the stack is not
  ///        checked. Default: false (commands that touch no layer).
  virtual bool edits_locked_layer(context& ctx) const {
    (void)ctx;
    return false;
  }

 protected:
  /// Label captured by capture_label() (or replaced by a merge).
  std::string label_;
};

/**
 * @brief Creates a new `"genie"`/`"Object"` as a top-level object of a
 * layer, or as a nested child of another object.
 */
class create_object_command : public editor_command {
 public:
  /**
   * @param scene_name     Scene the new object belongs to.
   * @param parent_layer   Layer the new object is created under (its own
   *                       `scene::"layers"` collection key).
   * @param parent_object  If set, the new object is nested under this
   *                       existing object (a child of `parent_object`)
   *                       rather than being a top-level object of
   *                       `parent_layer` directly.
   * @param new_key        Collection key the new object is stored under.
   * @param name           Initial `"name"` field value.
   * @param object_class   Registered `"genie"`-namespace class to
   *                       instantiate -- `"Object"_key` (the default) for a
   *                       plain `object`, or any registered `object`
   *                       descendant's class key (see `object.hpp`'s
   *                       "Subclassing for scripting/extension" doc
   *                       comment) to create that concrete subclass
   *                       instead. Falls back to a plain `object` if
   *                       `object_class` isn't registered or doesn't
   *                       descend from `object`.
   */
  create_object_command(bison::key_t scene_name, bison::key_t parent_layer, std::optional<object_ref> parent_object,
                         bison::key_t new_key, std::string name, bison::key_t object_class = bison::key_t{"Object"});

  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override;
  std::string describe(context& ctx) const override;
  history_kind kind() const override;
  bool edits_locked_layer(context& ctx) const override;

  /// @brief The id assigned to the created object -- valid after the first
  ///        `redo()` call, so a caller (e.g. the hierarchy window) can
  ///        select the newly created object immediately.
  bison::key_t created_id() const {
    return created_id_;
  }

 private:
  bison::key_t scene_name_;
  bison::key_t parent_layer_;
  std::optional<object_ref> parent_object_;
  bison::key_t new_key_;
  std::string name_;
  bison::key_t object_class_;
  bison::key_t created_id_{0U};
  /// The created object, cached by the first redo() call and reused by
  /// every subsequent one (e.g. after an undo()) -- redo() must reproduce
  /// the exact object it created the first time, not generate a fresh one
  /// with a new "id" on every call. Explicitly null-initialized: unlike a
  /// typical smart pointer, `bison::dynamic_ptr`'s own zero-argument
  /// construction (`dynamic_ptr(key_t klass = 0U)`) allocates a real, empty
  /// `dynamic` rather than being null, so leaving this default-initialized
  /// would make the `if (!created_object_)` check in `redo()` below always
  /// false.
  bison::dynamic_ptr created_object_{nullptr};
};

/**
 * @brief Removes an object (and its descendants) from the scene graph.
 *
 * The parent addressing (@p parent_layer / @p parent_object / @p removed_key)
 * mirrors `create_object_command`'s constructor exactly -- the caller (which
 * already walked the tree to display it) supplies it directly rather than
 * this command reverse-engineering it from `object_parent` userdata.
 */
class remove_object_command : public editor_command {
 public:
  /**
   * @param target         Object to remove.
   * @param parent_layer   Layer @p target belongs to (its own
   *                       `scene::"layers"` collection key).
   * @param parent_object  If set, @p target's immediate parent is this
   *                       object (a nested child) rather than
   *                       @p parent_layer directly.
   * @param removed_key    Collection key @p target is stored under in its
   *                       immediate parent's collection.
   */
  remove_object_command(object_ref target, bison::key_t parent_layer, std::optional<object_ref> parent_object,
                         bison::key_t removed_key);

  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override;
  std::string describe(context& ctx) const override;
  history_kind kind() const override;
  bool edits_locked_layer(context& ctx) const override;

 private:
  object_ref target_;
  bison::key_t parent_layer_;
  std::optional<object_ref> parent_object_;
  bison::key_t removed_key_;
  /// Captured by the first redo() call (a deep clone_ptr() of the removed
  /// subtree, preserving its "id") so undo() can restore it exactly.
  /// Explicitly null-initialized -- see create_object_command::created_object_'s
  /// doc comment on why `bison::dynamic_ptr`'s default construction can't be
  /// relied on to be null.
  bison::dynamic_ptr removed_clone_{nullptr};
};

/**
 * @brief Duplicates an object (and its subtree) as its next sibling.
 *
 * The clone is a deep `clone_ptr()` of the source, with a fresh stable
 * `"id"` assigned to every node of the cloned subtree (ids must stay unique
 * per scene, spec/09_editor/DESIGN.md "Object addressing") and `" (1)"`
 * appended to the root's name. Created once by the first redo() and
 * re-inserted unchanged by later redos, like `create_object_command`.
 */
class duplicate_object_command : public editor_command {
 public:
  /**
   * @param source    Object to duplicate.
   * @param location  @p source's location (`locate_object()`); the clone
   *                  goes into the same parent collection under a new key.
   */
  duplicate_object_command(object_ref source, object_location location);

  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override;
  std::string describe(context& ctx) const override;
  history_kind kind() const override;
  bool edits_locked_layer(context& ctx) const override;

  /// @brief The clone's id; valid after the first redo() (0 if the source
  ///        could not be resolved).
  bison::key_t created_id() const {
    return created_id_;
  }

 private:
  object_ref source_;
  object_location location_;
  bison::key_t new_key_;
  bison::key_t created_id_{};
  /// See create_object_command::created_object_ on why this is explicitly
  /// null-initialized.
  bison::dynamic_ptr clone_{nullptr};
};

/**
 * @brief Moves an existing object from one parent (a layer or another
 * object) to another, preserving its identity and subtree.
 *
 * Reuses the exact same primitives `create_object_command`/
 * `remove_object_command` are built on (`remove_collection_entry()`,
 * `object::add_child()`/`layer::add_object()`, the `attach_object()`/
 * `evict_from_quad_tree()` helpers) -- unlike a remove, the moved object is
 * never cloned or destroyed: the same `dynamic_ptr` is detached from its old
 * parent's collection and reinserted under its new one, so its own `"id"`
 * and full subtree are untouched.
 *
 * The caller (the Hierarchy window's drop handler) is responsible for
 * rejecting invalid drops before constructing this command -- dropping an
 * object onto itself, onto one of its own descendants, or onto its current
 * immediate parent (a no-op) -- this command does not re-validate any of
 * that; it trusts the addressing it's given, the same way
 * `remove_object_command` trusts its caller-supplied parent addressing.
 */
class reparent_object_command : public editor_command {
 public:
  /**
   * @param target            Object being moved.
   * @param old_parent_layer   Layer @p target belonged to before the move
   *                           (its own `scene::"layers"` collection key).
   * @param old_parent_object  If set, @p target's old immediate parent was
   *                           this object (a nested child) rather than
   *                           @p old_parent_layer directly.
   * @param old_key            Collection key @p target occupied in its old
   *                           parent's collection.
   * @param new_parent_layer   Layer @p target moves into.
   * @param new_parent_object  If set, @p target becomes a nested child of
   *                           this object rather than a top-level object of
   *                           @p new_parent_layer.
   * @param new_key            Fresh collection key @p target will occupy
   *                           under its new parent (generated by the caller,
   *                           same convention as `create_object_command`'s
   *                           own `new_key` parameter).
   */
  reparent_object_command(object_ref target, bison::key_t old_parent_layer,
                           std::optional<object_ref> old_parent_object, bison::key_t old_key,
                           bison::key_t new_parent_layer, std::optional<object_ref> new_parent_object,
                           bison::key_t new_key);

  /// @brief Also renumber the new parent's children to this order (entry
  ///        keys, @p new_key included) via each child's `"sibling_order"`;
  ///        the previous values are restored on undo. Without it the object
  ///        keeps its own `"sibling_order"` value.
  void set_sibling_order(std::vector<bison::key_t> keys) { new_order_ = std::move(keys); }

  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override;
  std::string describe(context& ctx) const override;
  history_kind kind() const override;
  bool edits_locked_layer(context& ctx) const override;

 private:
  /// Set when redo() refused to move a prefab-owned node (spec/24_prefabs D5).
  bool refused_{false};
  /// Children collection of the new parent (object or layer).
  bison::dynamic* new_collection(context& ctx) const;

  std::vector<bison::key_t> new_order_;
  std::vector<std::pair<bison::key_t, int32_t>> saved_orders_; ///< old "sibling_order" per entry key.
  int32_t target_old_order_ = 0;
  object_ref target_;
  bison::key_t old_parent_layer_;
  std::optional<object_ref> old_parent_object_;
  bison::key_t old_key_;
  bison::key_t new_parent_layer_;
  std::optional<object_ref> new_parent_object_;
  bison::key_t new_key_;
  /// Rewrites the moved object's pose so it stays where it was.
  void keep_world_transform(context& ctx, object& obj, const transform2d& world);
  /// The local pose before the move; unset when there was nothing to rewrite.
  struct local_pose {
    vec2 position, scale;
    float rotation = 0.0f;
  };
  std::optional<local_pose> old_pose_;
  std::vector<bison::key_t> recorded_pose_overrides_;
};

/**
 * @brief Attaches a new default-constructed component to an object.
 *
 * The component class must already be registered in the `"genie"` namespace
 * with `"Component"_key` as its parent (every real component class is --
 * see `src/scene/component.hpp`); the Inspector's "Add Component" list is
 * built by reflecting over the class registry for exactly this property,
 * never by hardcoding a class name (see `spec/09_editor/DESIGN.md`).
 */
class add_component_command : public editor_command {
 public:
  /**
   * @param target           Object to attach the component to.
   * @param component_class  Registered class key of the component to
   *                         create (e.g. `"PoseComponent"_key`).
   */
  add_component_command(object_ref target, bison::key_t component_class);

  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override;
  std::string describe(context& ctx) const override;
  history_kind kind() const override;
  bool edits_locked_layer(context& ctx) const override;

 private:
  /// Prefab override mark this redo recorded, undone with it (spec/24_prefabs).
  std::optional<component_record_change> prefab_change_;
  object_ref target_;
  bison::key_t component_class_;
};

/**
 * @brief Detaches a component from an object, capturing its field values
 * (via a clone) for undo.
 */
class remove_component_command : public editor_command {
 public:
  /**
   * @param target           Object to detach the component from.
   * @param component_class  Registered class key of the component to
   *                         remove.
   */
  remove_component_command(object_ref target, bison::key_t component_class);

  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override;
  std::string describe(context& ctx) const override;
  history_kind kind() const override;
  bool edits_locked_layer(context& ctx) const override;

 private:
  /// Prefab override mark this redo recorded, undone with it (spec/24_prefabs).
  std::optional<component_record_change> prefab_change_;
  object_ref target_;
  bison::key_t component_class_;
  /// Captured by the first redo() call (a deep clone_ptr() of the removed
  /// component, preserving any field edits made before removal) so undo()
  /// can restore it exactly. Explicitly null-initialized -- see
  /// `create_object_command::created_object_`'s doc comment on why
  /// `bison::dynamic_ptr`'s default construction can't be relied on to be
  /// null.
  bison::dynamic_ptr removed_clone_{nullptr};
};

/**
 * @brief Sets a single field on an object (or on one of its attached
 * components) to a new value, capturing the prior value for undo.
 */
class set_field_command : public editor_command {
 public:
  /**
   * @param target          Object whose field to set.
   * @param field_name      Field key to set.
   * @param new_value       New value, held as a single-entry wrapper
   *                        (`new_value[field_name] = ...`, set by the
   *                        caller) so it can carry any of `bison::field`'s
   *                        value types generically -- the same "carry one
   *                        field value around as a whole `dynamic`" idiom
   *                        already used for RMI method params/event
   *                        payloads elsewhere in this codebase.
   * @param component_class If set, @p field_name is set on the attached
   *                        component registered under this class key
   *                        (via `object::find_component()`) instead of on
   *                        @p target itself -- still conceptually "a field
   *                        in the object's tree," just one level deeper, so
   *                        this stays the same command kind rather than a
   *                        separate one (see `spec/09_editor/DESIGN.md`).
   */
  set_field_command(object_ref target, bison::key_t field_name, bison::dynamic new_value,
                     std::optional<bison::key_t> component_class = std::nullopt);

  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override;
  std::string describe(context& ctx) const override;
  history_kind kind() const override;
  bool try_merge(editor_command& next) override;
  std::vector<edited_property> edited_properties(context& ctx) const override;
  bool edits_locked_layer(context& ctx) const override;

 private:
  /// Whether this redo recorded a prefab override mark (spec/24_prefabs).
  bool recorded_override_{false};
  object_ref target_;
  bison::key_t field_name_;
  bison::dynamic new_value_;
  bison::dynamic old_value_;
  bool captured_{false};
  std::optional<bison::key_t> component_class_;
};

/**
 * @brief Sets a single field on a scene `layer` (`"camera_distance"`,
 * `"screen_space"`, `"order"`, `"visible"`, ...), capturing the prior value
 * for undo -- the layer Inspector's edit path
 * (spec/25_camera_parallax/DESIGN.md section 7.3). Addresses the layer by
 * `(scene, layer key)`, re-resolved each call like `set_field_command`'s
 * `object_ref`. An `"order"` edit refreshes the scene's layer order.
 */
class set_layer_field_command : public editor_command {
 public:
  /**
   * @param scene_name  Scene owning the layer.
   * @param layer_key   The layer's own `scene::"layers"` collection key.
   * @param field_name  Field key to set.
   * @param new_value   Single-entry wrapper (`new_value[field_name] = ...`),
   *                    same convention as `set_field_command`.
   */
  set_layer_field_command(bison::key_t scene_name, bison::key_t layer_key, bison::key_t field_name,
                          bison::dynamic new_value);

  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override;
  std::string describe(context& ctx) const override;
  history_kind kind() const override;
  bool try_merge(editor_command& next) override;
  bool edits_locked_layer(context& ctx) const override;

 private:
  void apply(context& ctx, const bison::dynamic& value);

  bison::key_t scene_name_;
  bison::key_t layer_key_;
  bison::key_t field_name_;
  bison::dynamic new_value_;
  bison::dynamic old_value_;
  bool captured_{false};
};

/**
 * @brief Sets a single field on a loaded asset (e.g. a `material_asset`, or
 * one of its `"shader_params"`/`"shader_textures"` nested sub-objects) to a
 * new value, capturing the prior value for undo.
 *
 * Parallels `set_field_command`, but addresses its target by `(asset_class,
 * asset_name)` resolved through `context::asset_manager::find()` each time,
 * not by `object_ref` -- an asset is not part of any one object's tree (it
 * may be referenced by several `material_component`s at once, per
 * `asset_manager`'s single-cache-per-class-and-path contract), so there is
 * no scene-tree path to re-resolve it from. This is the Inspector's own
 * mechanism for editing a referenced asset's fields one level in
 * (spec/09_editor/DESIGN.md's "Asset/material field editing" section, which
 * closed the previously-open "Inspector never drills into a referenced asset"
 * gap).
 */
class set_asset_field_command : public editor_command {
 public:
  /**
   * @param asset_class   The asset's registered class key, e.g.
   *                      `"MaterialAsset"_key`.
   * @param asset_name    The asset's lookup name (the same string passed to
   *                      `asset_manager::load()`/`find()`).
   * @param field_name    Field key to set.
   * @param new_value     New value, held as a single-entry wrapper (same
   *                      idiom as `set_field_command::new_value`).
   * @param nested_field  If set, @p field_name is set on the `dynamic_ptr`
   *                      sub-object found at this field of the resolved
   *                      asset (e.g. `"shader_params"_key`) instead of on
   *                      the asset itself.
   */
  set_asset_field_command(bison::key_t asset_class, std::string asset_name, bison::key_t field_name,
                           bison::dynamic new_value, std::optional<bison::key_t> nested_field = std::nullopt);

  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override;
  std::string describe(context& ctx) const override;
  history_kind kind() const override;
  bool try_merge(editor_command& next) override;

 private:
  bison::key_t asset_class_;
  std::string asset_name_;
  bison::key_t field_name_;
  bison::dynamic new_value_;
  bison::dynamic old_value_;
  bool captured_{false};
  std::optional<bison::key_t> nested_field_;
};

/**
 * @brief Sets a `material_asset`'s `"shader_name"` field, through
 * `material_asset::set_shader_name()` rather than a raw field write.
 *
 * Mirrors `call_method_command`'s own rationale (see its doc comment): a
 * raw `set_asset_field_command` write to `"shader_name"` would leave
 * `material_asset::resolved_shader_`'s cache pointed at the *old* shader
 * (only `set_shader_name()` invalidates it) and would never rebuild
 * `"shader_params"`/`"shader_textures"` for the newly assigned shader.
 * `redo()`/`undo()` each re-resolve the material via `asset_manager::find()`
 * fresh (same reasoning as `set_asset_field_command`) and call
 * `set_shader_name()` with the new/old name respectively.
 */
class set_material_shader_command : public editor_command {
 public:
  /**
   * @param material_name  The material's lookup name.
   * @param new_shader_name New `"shader_name"` value.
   */
  set_material_shader_command(std::string material_name, std::string new_shader_name);

  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override;
  std::string describe(context& ctx) const override;
  history_kind kind() const override;

 private:
  std::string material_name_;
  std::string new_shader_name_;
  std::string old_shader_name_;
  bool captured_{false};
};

/**
 * @brief Sets a `material_asset`'s `"image"` field, through
 * `material_asset::set_image()` rather than a raw field write.
 *
 * Same rationale as `set_material_shader_command`: a raw
 * `set_asset_field_command` write to `"image"` would leave
 * `material_asset::resolved_atlas_`'s cache pointed at the *old* atlas, so a
 * user dragging a different atlas image onto an already-resolved material
 * would see no visible change until the scene reloaded. `redo()`/`undo()`
 * each re-resolve the material via `asset_manager::find()` fresh and call
 * `set_image()` with the new/old reference respectively.
 */
class set_material_image_command : public editor_command {
 public:
  /**
   * @param material_name  The material's lookup name.
   * @param new_image      New `"image"` value (a `"<atlas path>#<image
   *                       name>"` reference, `atlas_asset.hpp`'s
   *                       `split_atlas_reference()`).
   */
  set_material_image_command(std::string material_name, std::string new_image);

  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override;
  std::string describe(context& ctx) const override;
  history_kind kind() const override;

 private:
  std::string material_name_;
  std::string new_image_;
  std::string old_image_;
  bool captured_{false};
};

/**
 * @brief Replaces a tileset's whole definition (spec/30_tilemaps/DESIGN.md
 *        section 6.3): the Tileset panel applies an edit to the loaded
 *        `tileset_asset`, then records the definition before and after.
 *        Addressed by path, re-resolved through `asset_manager::find()` in
 *        both `redo()` and `undo()`, like the material commands. Each
 *        `redo()`/`undo()` also writes the `.tileset` file (and its
 *        source copy), as material edits do, so the file never lags the
 *        editor.
 */
class edit_tileset_command : public editor_command {
 public:
  edit_tileset_command(std::string path, tileset_definition before, tileset_definition after,
      std::string description = "Edit Tileset");

  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override;

 private:
  void apply(context& ctx, const tileset_definition& def);

  std::string path_;
  tileset_definition before_;
  tileset_definition after_;
  std::string description_;
};

/// @brief Applies @p edit to the loaded tileset at @p path and records it
///        as one undoable `edit_tileset_command` (an edit that throws, or
///        changes nothing, records nothing; the exception propagates).
/// @return Whether a command was recorded.
bool edit_tileset(context& ctx, const std::string& path, const std::string& description,
    const std::function<void(tileset_asset&)>& edit);

/**
 * @brief Calls a method on an object (or on one of its attached components),
 * with a caller-supplied inverse call for undo.
 *
 * `bison` has no automatic method inverse, so whoever registers this
 * command is responsible for supplying one. First exercised by iteration 3's
 * transform gizmo (`src/imgui/genie_ui_renderer.cpp`), which calls
 * `PoseComponent::"set_position"`/`"set_rotation"`/`"set_scale"` rather than
 * `set_field_command` specifically *because* those are real methods (not raw
 * field writes) that also mark the owning `layer`'s quad-tree cells dirty --
 * see `pose_component.hpp`'s doc comment on why a plain field write does not
 * do this, and `spec/09_editor/DESIGN.md` for why the Inspector's generic,
 * field-name-agnostic `set_field_command` usage does not need to care.
 */
class call_method_command : public editor_command {
 public:
  /**
   * @param target          Object the method is called on.
   * @param redo_method     Method key to call on `redo()`.
   * @param redo_params     Params for the `redo()` call.
   * @param undo_method     Method key to call on `undo()`.
   * @param undo_params     Params for the `undo()` call.
   * @param component_class If set, both calls target the attached component
   *                        registered under this class key (via
   *                        `object::find_component()`) instead of `target`
   *                        itself -- mirrors `set_field_command`'s own
   *                        `component_class` parameter (see its doc
   *                        comment): still conceptually "a method call
   *                        addressed into the object's tree," just one
   *                        level deeper, so this stays the same command
   *                        kind rather than a new one.
   */
  call_method_command(object_ref target, bison::key_t redo_method, bison::dynamic redo_params,
                       bison::key_t undo_method, bison::dynamic undo_params,
                       std::optional<bison::key_t> component_class = std::nullopt);

  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override;
  std::string describe(context& ctx) const override;
  history_kind kind() const override;
  bool try_merge(editor_command& next) override;
  void revert_live(context& ctx) override { undo(ctx); }
  std::vector<edited_property> edited_properties(context& ctx) const override;
  bool edits_locked_layer(context& ctx) const override;

 private:
  /// Whether this redo recorded a prefab override mark (spec/24_prefabs).
  bool recorded_override_{false};
  object_ref target_;
  bison::key_t redo_method_;
  bison::dynamic redo_params_;
  bison::key_t undo_method_;
  bison::dynamic undo_params_;
  std::optional<bison::key_t> component_class_;
};


/**
 * @brief Several commands applied and reverted as one undo step.
 *
 * `editor_manager::begin_group()`/`end_group()` build one from the commands
 * executed in between (spec/22_mcp_server/DESIGN.md section 4). The children
 * have already run once when the group is pushed; `redo()` re-runs them in
 * order, `undo()` reverts them in reverse order.
 */
class group_command : public editor_command {
 public:
  /**
   * @param label  The group's label.
   * @param single_child_prefix  If set and the group ends up holding exactly
   *        one command, the label is this prefix plus that command's own
   *        descriptive label (an MCP tool call without an explicit label:
   *        `AI: Move "Torch" to (120, 48)` rather than `AI: Set transform`).
   */
  explicit group_command(std::string label, std::optional<std::string> single_child_prefix = std::nullopt)
      : group_label_(std::move(label)), single_child_prefix_(std::move(single_child_prefix)) {}

  /// @brief Append @p cmd (already executed by the caller).
  void add(std::unique_ptr<editor_command> cmd) {
    children_.push_back(std::move(cmd));
  }

  bool empty() const {
    return children_.empty();
  }

  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override {
    if (single_child_prefix_ && children_.size() == 1)
      return *single_child_prefix_ + children_.front()->label();
    return group_label_;
  }
  history_kind kind() const override {
    return single_child_prefix_ && children_.size() == 1 ? children_.front()->kind() : history_kind::group;
  }
  bool is_sketch() const override {
    for (const auto& c : children_)
      if (c->is_sketch())
        return true;
    return false;
  }
  std::vector<std::string> child_labels(size_t limit) const override;
  size_t child_count() const override {
    return children_.size();
  }

 private:
  std::string group_label_;
  std::optional<std::string> single_child_prefix_;
  std::vector<std::unique_ptr<editor_command>> children_;
};

/**
 * @brief Creates an empty scene with the named layers and registers it in the
 *        `scene_manager`; undo unloads it.
 */
class create_scene_command : public editor_command {
 public:
  /**
   * @param name    Scene name (also its `scene_manager` key).
   * @param layers  Layer collection keys to create, back to front; at least
   *                one ("Layer" is used when empty).
   */
  create_scene_command(std::string name, std::vector<std::string> layers);

  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override;
  std::string describe(context& ctx) const override;
  history_kind kind() const override;

 private:
  std::string name_;
  std::vector<std::string> layers_;
  bison::dynamic_ptr scene_{nullptr};
};

/**
 * @brief Creates a `MaterialAsset`, registers it with the `asset_manager`
 *        under @p path and writes its `.mat` file; undo removes both.
 *        The material edit commands rewrite the file on every change.
 */
class create_material_command : public editor_command {
 public:
  /**
   * @param path         Asset lookup path (what `MaterialComponent` names).
   * @param image        `"<atlas path>#<image name>"` reference, or empty.
   * @param shader_name  Shader asset name, or empty for the default.
   * @param color        RGBA tint (4 floats), or empty for white.
   */
  create_material_command(std::string path, std::string image, std::string shader_name, std::vector<float> color);

  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override;
  std::string describe(context& ctx) const override;
  history_kind kind() const override;

 private:
  std::string path_;
  std::string image_;
  std::string shader_name_;
  std::vector<float> color_;
  bison::dynamic_ptr material_{nullptr};
};

} // namespace bdg::genie
