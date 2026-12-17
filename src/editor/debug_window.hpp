// MIT License © 2026 Binary Dice Games
/**
 * @file debug_window.hpp
 * @brief genie::debug_window -- the player's Debug panel, registered as
 *        "DebugWindow" in the "genie" bison namespace.
 */
#pragma once

#include <ui/forms/form.hpp>
#include <ui/ui_element.hpp>

#include "src/bison/bison_object.hpp"

#include <string>

namespace bdg::genie {

/**
 * A small floating panel for the player (`game_shell`): a combo that picks the
 * render view (Lit, Wireframe, Albedo, Normals, Lighting Only, Shadow Buffer, Occlusion)
 * and checkboxes for the grid, navigation and collision overlays.
 *
 * It writes the same transient `editor_manager` state as the editor's View
 * menu and, on creation, enables `editor_manager::game_debug_tools()` so the
 * Game view honors it. Closing the panel (`set_active(false)`) resets the
 * view and overlays and turns the opt-in off again.
 */
class debug_window : public wish::form {
 public:
  explicit debug_window(bison::dynamic&& base);
  ~debug_window() override;

  /// @brief Enables/disables the debug tools. Disabling restores the Lit view
  ///        and hides every overlay.
  void set_active(bool active);

 protected:
  void on_init() override;
  void on_event(bison::key_t widget_id, bison::key_t event_name,
                const bison::dynamic& payload) override;

 private:
  bison::key_t view_id_{};
  bison::key_t grid_id_{};
  bison::key_t nav_id_{};
  bison::key_t collision_id_{};
  bool active_ = false;
};

/// @brief Registers `"DebugWindow"` in the `"genie"` bison namespace.
void register_debug_window();

} // namespace bdg::genie
