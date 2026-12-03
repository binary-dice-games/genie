// MIT License © 2026 Binary Dice Games
/**
 * @file animation_commands.hpp
 * @brief Undoable edits of animation assets and the editor's preview session
 *        (spec/37_animation_system/DESIGN.md sections 7 and 7.1).
 */
#pragma once

#include "src/animation/animation_binding.hpp"
#include "src/editor/editor_command.hpp"

#include <map>
#include <string>

namespace bdg::genie {

/**
 * @brief Replaces an animation asset's content with a new definition, then
 *        rewrites its `.animation` source and rebakes the `.anim`; undo
 *        writes the previous definition back. Without a source directory the
 *        `.anim` is written directly.
 */
class edit_animation_command : public editor_command {
 public:
  /**
   * @param path    Asset lookup path of the `.anim`.
   * @param before  Content `undo()` restores.
   * @param after   Content `redo()` applies.
   * @param label   History label.
   */
  edit_animation_command(std::string path, animation_data before, animation_data after, std::string label);

  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override { return label_text_; }
  history_kind kind() const override { return history_kind::property; }
  /// @brief Absorbs a later edit of the same asset (one drag, one step).
  bool try_merge(editor_command& next) override;

 private:
  void apply(context& ctx, const animation_data& data);

  std::string path_;
  animation_data before_;
  animation_data after_;
  std::string label_text_;
};

/**
 * @brief Creates an `AnimationAsset` holding one empty animation, "idle", and
 *        writes its files; undo removes both.
 */
class create_animation_command : public editor_command {
 public:
  explicit create_animation_command(std::string path) : path_(std::move(path)) {}

  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override { return "Create Animation \"" + path_ + "\""; }
  history_kind kind() const override { return history_kind::create; }

 private:
  std::string path_;
  bison::dynamic_ptr asset_{nullptr};
};

/**
 * @brief Shows an animation frame on the scene without editing it: the first
 *        write to a property remembers its value, and restore() puts every
 *        one back. Render-thread only.
 */
class animation_preview {
 public:
  /// @brief Apply @p clip at @p frame to @p root's subtree. A different root
  ///        restores the previous one first.
  void apply(context& ctx, const object_ref& root, const anim_clip& clip, float frame);

  /// @brief Put the remembered values back and forget them.
  void restore(context& ctx);

  /// @brief Remember @p property's current value, if not already held.
  void remember(const object_ref& root, const property_ref& property);

  /// @brief Whether any property currently holds a previewed value.
  bool active() const { return !originals_.empty(); }

 private:
  struct original {
    bison::key_t component;
    bison::key_t object_id;
    bison::key_t field;
    anim_type type;
    anim_value value;
  };

  object_ref root_{};
  std::map<property_id, original> originals_;
};

} // namespace bdg::genie
