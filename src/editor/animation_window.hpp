// MIT License © 2026 Binary Dice Games
/**
 * @file animation_window.hpp
 * @brief genie::animation_window -- the editor's Animation panel, registered
 *        as "AnimationWindow" (spec/37_animation_system/DESIGN.md section 7).
 */
#pragma once

#include "src/events/event.hpp"

#include <ui/forms/form.hpp>
#include <ui/ui_element.hpp>

#include "src/bison/bison_object.hpp"

#include <string>
#include <unordered_map>
#include <vector>

namespace bdg::genie {

class context;

/**
 * An icon toolbar (record, transport, frame, animation list and its
 * operations, length, loop) over a `Timeline` that fills the panel and does
 * the track and key editing. Both are views of `context::animation_session`.
 * The target is the `AnimationComponent` of the selection or of its nearest
 * ancestor, kept while recording.
 */
class animation_window : public wish::form {
 public:
  explicit animation_window(bison::dynamic&& base);
  ~animation_window() override;

 protected:
  void on_init() override;
  void on_event(bison::key_t widget_id, bison::key_t event_name, const bison::dynamic& payload) override;

 private:
  void refresh(context& gs);
  void follow_selection(context& gs);
  void open_rename(const std::string& clip);
  /// @return True if the event belonged to the rename modal.
  bool on_rename_event(context& gs, bison::key_t widget_id, bison::key_t event_name, const bison::dynamic& payload);
  wish::ui_element_ptr element(const std::string& path) const;

  std::unordered_map<std::string, wish::ui_element_ptr> elements_;
  std::unordered_map<bison::hash_t, std::string> widgets_; ///< Id -> layout path.
  std::vector<std::string> clip_names_;
  bison::key_t window_id_{};
  std::string rename_root_; ///< Empty while the rename modal is closed.
  std::string rename_from_, rename_to_;
  std::unordered_map<std::string, bison::key_t> rename_ids_; ///< Modal path -> id.
  subscription_id history_sub_{0};
  subscription_id select_sub_{0};
};

/// @brief Registers `"AnimationWindow"` in the `"genie"` bison namespace.
void register_animation_window();

} // namespace bdg::genie
