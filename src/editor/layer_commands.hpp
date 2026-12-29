// MIT License © 2026 Binary Dice Games
/**
 * @file layer_commands.hpp
 * @brief Undoable creation of ordinary (object-holding) layers: the editor's
 *        Create > Layer item. Sketch layers have their own commands in
 *        `sketch_commands.hpp`.
 */
#pragma once

#include "src/editor/editor_command.hpp"

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace bdg::genie {

class scene;

/// @brief A name for a new layer of @p sc: @p base, or `base 2`, `base 3`, ...
///        when taken (case-insensitive, across every layer kind).
std::string unique_layer_name(const scene& sc, const std::string& base);

/// @brief Adds an empty ordinary layer to a scene, drawn in front of the
///        existing ones; undo removes it, redo puts the same layer back.
class create_layer_command : public editor_command {
 public:
  create_layer_command(bison::key_t scene_name, std::string name);

  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override { return "Create Layer \"" + name_ + "\""; }
  std::string describe(context& ctx) const override;
  history_kind kind() const override { return history_kind::hierarchy; }

  /// @brief The name used (made unique by `redo()`).
  const std::string& used_name() const { return name_; }
  /// @brief The new layer's collection key (valid after `redo()`): that of its
  ///        name, or another one when a renamed layer still has that key.
  bison::key_t layer_key() const { return bison::key_t{key_name_}; }

 private:
  bison::key_t scene_name_;
  std::string name_;
  std::string key_name_; ///< What the key is made of.
  std::shared_ptr<bison::dynamic> layer_;
};

/// @brief True if a layer other than @p ignore (any kind) already uses @p name
///        (case-insensitive, whitespace-trimmed), or the name is empty.
bool layer_name_taken(const scene& sc, const std::string& name, const bison::key_t* ignore = nullptr);

/// @brief Renames a layer of any kind. Only the display name changes: the
///        layer keeps its collection key, so references (the editor's
///        selection, undo history, the active layer) stay valid. A taken or
///        empty name is refused (the command does nothing). For a sketch layer
///        the scene's `active_sketch` follows.
class rename_layer_command : public editor_command {
 public:
  rename_layer_command(bison::key_t scene_name, bison::key_t layer_key, std::string new_name);
  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override { return "Rename Layer \"" + new_name_ + "\""; }
  history_kind kind() const override { return history_kind::hierarchy; }
  bool is_sketch() const override { return sketch_; }
  bool edits_locked_layer(context& ctx) const override;
  bool try_merge(editor_command& next) override;
  /// @brief False when the name was refused (taken or empty).
  bool applied() const { return applied_; }

 private:
  void set_name(context& ctx, const std::string& from, const std::string& to);
  bison::key_t scene_name_;
  bison::key_t layer_key_;
  std::string new_name_;
  std::string old_name_;
  bool sketch_ = false;
  bool applied_ = false;
};

/// @brief Deletes a layer of any kind with everything in it; undo puts the
///        same layer back (same key, order and active-sketch state).
class remove_layer_command : public editor_command {
 public:
  remove_layer_command(bison::key_t scene_name, bison::key_t layer_key);
  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override { return "Delete Layer \"" + name_ + "\""; }
  std::string describe(context& ctx) const override;
  history_kind kind() const override { return history_kind::remove; }
  bool is_sketch() const override { return sketch_; }
  bool edits_locked_layer(context& ctx) const override;

 private:
  bison::key_t scene_name_;
  bison::key_t layer_key_;
  std::string name_;
  bool sketch_ = false;
  std::shared_ptr<bison::dynamic> layer_;
  std::string previous_active_;
};

/// @brief Sets one field of a scene (the Inspector's scene section); undoable.
class set_scene_field_command : public editor_command {
 public:
  set_scene_field_command(bison::key_t scene_name, bison::key_t field_name, bison::dynamic new_value);
  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override { return "Set Scene Field"; }
  history_kind kind() const override { return history_kind::property; }
  bool try_merge(editor_command& next) override;

 private:
  void apply(context& ctx, const bison::dynamic& value);
  bison::key_t scene_name_;
  bison::key_t field_name_;
  bison::dynamic new_value_;
  bison::dynamic old_value_;
  bool captured_ = false;
};

/// @brief Moves a layer to position @p new_index in the scene's draw order
///        (0 = drawn first / at the back) by renumbering every layer's
///        `"order"`; undo restores the previous numbers.
class reorder_layer_command : public editor_command {
 public:
  reorder_layer_command(bison::key_t scene_name, bison::key_t layer_key, size_t new_index);
  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override { return "Reorder Layer \"" + name_ + "\""; }
  std::string describe(context& ctx) const override;
  history_kind kind() const override { return history_kind::hierarchy; }
  bool edits_locked_layer(context& ctx) const override;
  /// @brief False when the layer was already at that position.
  bool changed() const { return !before_.empty(); }

 private:
  bison::key_t scene_name_;
  bison::key_t layer_key_;
  size_t new_index_;
  std::string name_;
  std::vector<std::pair<bison::key_t, int32_t>> before_;
  std::vector<std::pair<bison::key_t, int32_t>> after_;
};

} // namespace bdg::genie
