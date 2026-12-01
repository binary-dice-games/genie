// MIT License © 2026 Binary Dice Games
/**
 * @file sketch_commands.hpp
 * @brief Undoable commands for sketch content
 *        (spec/32_sketch_layer/DESIGN.md section 6.4).
 *
 * `sketch_edit_command` is one generic snapshot command: it holds, per touched
 * element id, a clone from before and after the edit (null = absent), so
 * adding, removing, modifying, reordering, grouping, recoloring and painting
 * cells are all the same command. Every command here reports `is_sketch()`.
 */
#pragma once

#include "src/editor/editor_command.hpp"
#include "src/scene/sketch_layer.hpp"

#include <memory>
#include <string>
#include <vector>

namespace bdg::genie {

/// @brief Clone of @p e for use in a `sketch_edit_command` (null for null).
///        A plain `shared_ptr`: a default `bison::dynamic_ptr` is not null.
std::shared_ptr<sketch_element> snapshot_sketch_element(const sketch_element* e);

/// @brief One undo step over a set of elements of one sketch layer.
class sketch_edit_command : public editor_command {
 public:
  /// @brief Before/after snapshots of one element id; null = does not exist.
  struct change {
    int32_t id = 0;
    std::shared_ptr<sketch_element> before;
    std::shared_ptr<sketch_element> after;
  };

  /// @param label History label, e.g. `Sketch: draw rectangle`.
  sketch_edit_command(bison::key_t scene_name, bison::key_t layer_key, std::vector<change> changes, std::string label);

  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override { return label_text_; }
  history_kind kind() const override { return history_kind::sketch; }
  bool is_sketch() const override { return true; }
  bool edits_locked_layer(context& ctx) const override;
  /// @brief Merges a later edit of the same elements (a slider drag): keeps this
  ///        command's "before" and takes @p next's "after" and label.
  bool try_merge(editor_command& next) override;

  /// @brief The changes (tests, tools).
  const std::vector<change>& changes() const { return changes_; }

 private:
  void apply(context& ctx, bool forward);
  bison::key_t scene_name_;
  bison::key_t layer_key_;
  std::vector<change> changes_;
  std::string label_text_;
};

/// @brief Creates a sketch layer named @p name (made unique) in a scene; undo
///        removes it. The name actually used is `used_name()` after `redo()`.
class create_sketch_layer_command : public editor_command {
 public:
  create_sketch_layer_command(bison::key_t scene_name, std::string name);
  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override { return "Sketch: new sketch \"" + name_ + "\""; }
  history_kind kind() const override { return history_kind::sketch; }
  bool is_sketch() const override { return true; }
  const std::string& used_name() const { return name_; }
  /// @brief The new layer's collection key (valid after `redo()`).
  bison::key_t layer_key() const { return key_; }

 private:
  bison::key_t scene_name_;
  std::string name_;
  bison::key_t key_{0U};
  std::shared_ptr<bison::dynamic> layer_; // plain shared_ptr: a default dynamic_ptr is not null
  std::string previous_active_;
};

} // namespace bdg::genie
