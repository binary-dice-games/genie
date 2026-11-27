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

namespace bdg::genie {

/**
 * @brief The game-mode counterpart of `editor_shell` (like Unity's or
 *        Godot's player): one `Viewport` with `"game_view"` set, filling the
 *        window, rendering the named scene through its active
 *        `camera_component`. No menus, panels, gizmos or selection; the
 *        scene simulates from the first frame (the context's default
 *        `simulation_state::running`).
 *
 * Field `"scene"` (string): the loaded scene to play; may be changed with
 * `set()` to switch scenes. See spec/21_editor_ux/DESIGN.md ("Game view and
 * GameShell").
 */
class game_shell : public wish::form {
 public:
  explicit game_shell(bison::dynamic&& base) : form(std::move(base)) {}

  /// @brief `"__setter"_key` hook: `"scene"` retargets the viewport.
  bison::dynamic on_set(const bison::dynamic& patch);

 protected:
  void on_init() override;
  void on_event(bison::key_t, bison::key_t, const bison::dynamic&) override {}

 private:
  std::string window_path_;
  wish::ui_element_ptr view_;
};

void register_game_shell();

} // namespace bdg::genie
