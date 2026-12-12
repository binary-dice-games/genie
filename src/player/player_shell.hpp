// MIT License © 2026 Binary Dice Games
/**
 * @file player_shell.hpp
 * @brief genie::player_shell -- the `"GameShell"` of a player-only build
 *        (`GENIE_PLAYER_ONLY`): the game view and nothing else.
 */
#pragma once

#include <ui/forms/form.hpp>
#include <ui/ui_element.hpp>

#include "src/bison/bison_object.hpp"

namespace bdg::genie {

/**
 * @brief One full-window `Viewport` with `"game_view"` set, showing the active
 *        scene. No overlay, panels, menus or shortcuts.
 *
 * The view keeps the ratio of the configured resolution (`video.width` x
 * `video.height`) whatever the window's shape, with black bars around it, and
 * frames the same world area at every size.
 *
 * Takes the place of `game_shell` under the same class name, so
 * `app_client` opens either build the same way. Field `"scene"` (string): the
 * loaded scene to play; `set()` switches scenes.
 */
class player_shell : public wish::form {
 public:
  explicit player_shell(bison::dynamic&& base) : form(std::move(base)) {}

  /// @brief `"__setter"_key` hook: `"scene"` makes that loaded scene active.
  bison::dynamic on_set(const bison::dynamic& patch);

 protected:
  void on_init() override;
  void on_event(bison::key_t, bison::key_t, const bison::dynamic&) override {}
};

/// @brief Registers `player_shell` as `"GameShell"` in the `"genie"` namespace.
void register_player_shell();

} // namespace bdg::genie
