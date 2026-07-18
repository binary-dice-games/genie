// MIT License © 2026 Binary Dice Games
/**
 * @file editor_command.hpp
 * @brief The editor's undo/redo command primitives: create/remove an
 *        object, set a field, and call a method -- exactly the three kinds
 *        `bison::dynamic` supports (see `src/editor/DESIGN.md`).
 */
#pragma once

#include "src/editor/scene_path.hpp"

#include "src/bison/bison_object.hpp"

#include <optional>
#include <string>

namespace bdg::genie {

class context;

/**
 * @brief Base type for the editor's undo/redo command queue
 * (`editor_manager`).
 *
 * Exactly three primitive kinds exist, per the editor's design contract:
 * `create_object_command`/`remove_object_command` (create/remove an
 * object), `set_field_command` (set a field), and `call_method_command`
 * (call a method). Every scene mutation the editor makes -- regardless of
 * which UI action triggered it -- goes through one of these four concrete
 * subclasses; there is no generic closure-based command type.
 */
class editor_command {
 public:
  virtual ~editor_command() = default;

  /// @brief Apply this command's forward action.
  virtual void redo(context& ctx) = 0;

  /// @brief Reverse this command's forward action, restoring prior state.
  virtual void undo(context& ctx) = 0;

  /// @brief Short human-readable label (e.g. for a future Edit-menu undo
  ///        entry); not used for equality or dispatch.
  virtual std::string description() const = 0;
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
   */
  create_object_command(bison::key_t scene_name, bison::key_t parent_layer,
                         std::optional<object_ref> parent_object, bison::key_t new_key, std::string name);

  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override;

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
 * @brief Sets a single field on an object to a new value, capturing the
 * prior value for undo.
 */
class set_field_command : public editor_command {
 public:
  /**
   * @param target      Object whose field to set.
   * @param field_name  Field key to set.
   * @param new_value   New value, held as a single-entry wrapper
   *                    (`new_value[field_name] = ...`, set by the caller)
   *                    so it can carry any of `bison::field`'s value types
   *                    generically -- the same "carry one field value
   *                    around as a whole `dynamic`" idiom already used for
   *                    RMI method params/event payloads elsewhere in this
   *                    codebase.
   */
  set_field_command(object_ref target, bison::key_t field_name, bison::dynamic new_value);

  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override;

 private:
  object_ref target_;
  bison::key_t field_name_;
  bison::dynamic new_value_;
  bison::dynamic old_value_;
  bool captured_{false};
};

/**
 * @brief Calls a method on an object, with a caller-supplied inverse call
 * for undo.
 *
 * `bison` has no automatic method inverse, so whoever registers this
 * command is responsible for supplying one. Not exercised by the hierarchy
 * window in this iteration -- included so the "three kinds" model is
 * complete for whatever needs it next (e.g. a future Inspector).
 */
class call_method_command : public editor_command {
 public:
  call_method_command(object_ref target, bison::key_t redo_method, bison::dynamic redo_params,
                       bison::key_t undo_method, bison::dynamic undo_params);

  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override;

 private:
  object_ref target_;
  bison::key_t redo_method_;
  bison::dynamic redo_params_;
  bison::key_t undo_method_;
  bison::dynamic undo_params_;
};

} // namespace bdg::genie
