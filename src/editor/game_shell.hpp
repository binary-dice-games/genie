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

class debug_window;
class log_window;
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
 * (spec/38_performance_panel/DESIGN.md section 6). Two more floating panels
 * toggle on shortcuts: F4 (config `debug.key`, `debug.allow`) the Debug panel
 * (view modes and overlays, `debug_window`) and F5 (config `log.key`,
 * `log.allow`) the engine Log panel (`log_window`). F12 (config
 * `overlay.key`, `overlay.allow`) opens the overlay: the game is darkened and
 * reads no keyboard, mouse or gamepad input (`input_manager::set_captured`),
 * a menu bar toggles the panels (and "pause while open"), and the panels can
 * be moved and resized. Closing it keeps the active panels visible but
 * inert over the running game. See
 * spec/21_editor_ux/DESIGN.md ("Game view and GameShell").
 */
class game_shell : public wish::form {
 public:
  explicit game_shell(bison::dynamic&& base) : form(std::move(base)) {}

  /// @brief `"__setter"_key` hook: `"scene"` retargets the viewport.
  bison::dynamic on_set(const bison::dynamic& patch);

  enum class perf_view { hidden, compact, full };
  perf_view performance_view() const { return perf_view_; }
  performance_window* performance() const { return performance_.get(); }

  /// @return Whether the Debug / Log panel is currently shown.
  bool debug_visible() const { return debug_visible_; }
  bool log_visible() const { return log_visible_; }

  /// @return Whether the overlay (F12) is open: the game reads no input.
  bool overlay_active() const { return overlay_; }
  /// @return Whether opening the overlay also pauses the simulation.
  bool pause_on_overlay() const { return pause_on_overlay_; }

 protected:
  void on_init() override;
  void on_event(bison::key_t widget_id, bison::key_t event_name, const bison::dynamic& payload) override;

 private:
  wish::ui_element_ptr view_;

  void show_performance(perf_view view);

  bison::key_t shortcut_id_{};
  perf_view perf_view_ = perf_view::hidden;
  std::shared_ptr<performance_window> performance_; ///< Created on first show.
  std::string performance_path_;

  /// Creates a floating panel of @p class_name on first use (or finds it),
  /// positions it and shows/hides it. @return its element path ("" if none).
  template <typename Window>
  void show_panel(std::shared_ptr<Window>& panel, std::string& path,
                  const char* class_name, bool visible, int32_t x, int32_t y);
  /// Adds a Shortcut child of the game window; @return its id (0: none).
  bison::key_t add_shortcut(const std::string& name, const std::string& keys,
                            int32_t order);

  /// Opens/closes the overlay: captures (or releases) the game's input,
  /// dims the game, shows the menu bar and makes the panels interactive.
  void set_overlay(bool open);
  /// Panels float over the game; they only take input while the overlay is open.
  int32_t panel_flags() const;
  void apply_panel_flags();
  /// Syncs the overlay menu's check marks with the panels' state.
  void sync_menu();
  /// The game view's drawn size (a default before the first frame).
  int32_t view_width();
  int32_t view_height();

  bison::key_t overlay_key_id_{};
  bison::key_t menu_perf_id_{}; ///< Performance > Full
  bison::key_t menu_perf_compact_id_{};
  bison::key_t menu_debug_id_{};
  bison::key_t menu_log_id_{};
  bison::key_t menu_pause_id_{};
  bison::key_t menu_close_id_{};
  std::string bar_path_;
  bool overlay_ = false;
  bool pause_on_overlay_ = false;

  bison::key_t debug_key_id_{};
  bison::key_t log_key_id_{};
  bool debug_visible_ = false;
  bool log_visible_ = false;
  std::shared_ptr<debug_window> debug_;
  std::shared_ptr<log_window> log_;
  std::string debug_path_;
  std::string log_path_;
};

void register_game_shell();

} // namespace bdg::genie
