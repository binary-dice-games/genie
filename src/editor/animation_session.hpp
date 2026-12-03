// MIT License © 2026 Binary Dice Games
/**
 * @file animation_session.hpp
 * @brief genie::animation_session -- what the editor is animating: the target
 *        component, the current animation and frame, preview and record mode
 *        (spec/37_animation_system/DESIGN.md sections 7.1 and 7.2).
 */
#pragma once

#include "src/editor/animation_commands.hpp"

#include <chrono>
#include <functional>
#include <memory>
#include <set>
#include <vector>
#include <string>

namespace bdg::genie {

/// @brief Names one key of the current animation.
struct key_ref {
  std::vector<std::string> target;
  std::string component;
  std::string field;
  int32_t frame = 0;
  auto operator<=>(const key_ref&) const = default;
};

/// @brief A property Add Track can key.
struct track_candidate {
  std::string label; ///< "Component.field".
  bison::key_t object_id;
  bison::key_t component; ///< 0: the object.
  bison::key_t field;
};

/**
 * @brief Headless state behind the Animation panel. Render-thread only.
 *
 * From the first set_frame() or recording, the current frame is shown on the
 * scene through an `animation_preview`; stop() puts the original values back.
 */
class animation_session {
 public:
  /// @brief Animate @p root's `AnimationComponent`, selecting its first
  ///        animation. @return false without a component or loaded asset.
  bool set_target(context& ctx, const object_ref& root);

  /// @brief Leave: restore the originals, end recording, forget the target.
  void stop(context& ctx);

  /// @brief Restore the originals until the next refresh() (saving a scene).
  void suspend(context& ctx);

  bool active() const { return root_.object_id.id != 0U; }
  const object_ref& root() const { return root_; }
  const std::string& asset_path() const { return path_; }
  const std::string& clip() const { return clip_; }
  int32_t frame() const { return frame_; }
  bool recording() const { return recording_; }

  /// @brief Preview playback in the editor; refresh() advances the frame.
  void set_playing(context& ctx, bool playing);
  bool playing() const { return playing_; }
  /// @brief Advance preview playback by @p seconds (tests; refresh() uses the
  ///        wall clock).
  void advance(context& ctx, float seconds);

  /// @brief The animatable properties of the primary selection.
  std::vector<track_candidate> track_candidates(context& ctx) const;

  /// @brief The target asset's content, or null.
  std::shared_ptr<const animation_data> data(context& ctx) const;

  bool select_clip(context& ctx, const std::string& name);
  /// @brief Show @p frame, clamped to the animation's duration.
  void set_frame(context& ctx, int32_t frame);
  /// @return false without a target animation.
  bool set_recording(context& ctx, bool recording);

  /**
   * @brief Change the asset as one undo step.
   * @param change  Edits a copy of the content; false means nothing to do.
   * @return Whether a command was executed.
   */
  bool edit(context& ctx, const std::string& label, const std::function<bool(animation_data&)>& change,
      uint64_t merge_id = 0);

  /**
   * @brief Record mode: apply @p cmd on screen and key what it changed
   *        instead of keeping it in the history.
   * @return false (leaving @p cmd untouched) if it edits anything that is not
   *         an animatable property below the target.
   */
  bool record(context& ctx, editor_command& cmd, uint64_t merge_id);

  /// @name Key selection and editing (the timeline)
  /// @{
  const std::set<key_ref>& selected_keys() const { return selected_; }
  void select_keys(std::set<key_ref> keys) { selected_ = std::move(keys); }
  /// @brief Shift the selected keys by @p delta frames (stopping at 0); keys
  ///        landed on are replaced. One undo step.
  bool move_selected(context& ctx, int32_t delta);
  bool delete_selected(context& ctx);
  bool set_selected_interp(context& ctx, anim_interp interp);
  void copy_selected(context& ctx);
  /// @brief Insert the copied keys, the earliest at the current frame.
  bool paste(context& ctx);
  /// @brief Key @p field's present value at the current frame, adding its
  ///        track. @p object_id is the target or one below it.
  bool add_track(context& ctx, bison::key_t object_id, bison::key_t component, bison::key_t field);
  /// @brief Point the group for (@p target, @p component) at @p object_id.
  bool retarget(context& ctx, const std::vector<std::string>& target, const std::string& component,
      bison::key_t object_id);
  /// @}

  /// @brief Per frame: drop a vanished target and re-show the frame after the
  ///        asset changed (an edit, undo or redo).
  void refresh(context& ctx);

 private:
  struct copied_key {
    key_ref ref;
    anim_type type;
    anim_key key;
  };

  void show(context& ctx);

  std::set<key_ref> selected_;
  std::vector<copied_key> clipboard_;

  object_ref root_{};
  std::string path_;
  std::string clip_;
  int32_t frame_ = 0;
  bool recording_ = false;
  bool previewing_ = false;
  bool playing_ = false;
  float play_frame_ = 0.0f;
  std::chrono::steady_clock::time_point play_clock_{};
  int32_t shown_revision_ = -1;
  animation_preview preview_;
};

} // namespace bdg::genie
