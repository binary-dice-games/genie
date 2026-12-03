// MIT License © 2026 Binary Dice Games
/**
 * @file game_shell.hpp
 * @brief genie::game_shell -- the player: a full-window in-game view with no
 *        editor panels, registered as "GameShell" in the "genie" namespace.
 */
#pragma once

#include <ui/forms/form.hpp>
#include <ui/ui_element.hpp>

#include "src/bison/bison_object.hpp"

#include <string>
#include <memory>

namespace bdg::genie {

class performance_window;

/**
 * @brief The game-mode counterpart of `editor_shell` (like Unity's or
 *        Godot's player): one `Viewport` with `"game_view"` set, filling the
 *        window, rendering the named scene through its active
 *        `camera_component`. No menus, panels, gizmos or selection; the
 *        scene simulates from the first frame (the context's default
 *        `simulation_state::running`).
 *
 * Field `"scene"` (string): the loaded scene to play; may be changed with
 * `set()` to switch scenes. Field `"perf"` (string): the performance overlay,
 * `"hidden"`, `"compact"` or `"full"`, also cycled by F3 (config `perf.key`);
 * config `perf.allow: false` disables it
 * (spec/38_performance_panel/DESIGN.md section 6). See spec/21_editor_ux/DESIGN.md ("Game view and
 * GameShell").
 */
class game_shell : public wish::form {
 public:
  explicit game_shell(bison::dynamic&& base) : form(std::move(base)) {}

  /// @brief `"__setter"_key` hook: `"scene"` retargets the viewport.
  bison::dynamic on_set(const bison::dynamic& patch);

  enum class perf_view { hidden, compact, full };
  perf_view performance_view() const { return perf_view_; }
  performance_window* performance() const { return performance_.get(); }

 protected:
  void on_init() override;
  void on_event(bison::key_t widget_id, bison::key_t event_name, const bison::dynamic& payload) override;

 private:
  std::string window_path_;
  wish::ui_element_ptr view_;

  void show_performance(perf_view view);

  bison::key_t shortcut_id_{};
  perf_view perf_view_ = perf_view::hidden;
  std::shared_ptr<performance_window> performance_; ///< Created on first show.
  std::string performance_path_;
};

void register_game_shell();

} // namespace bdg::genie
