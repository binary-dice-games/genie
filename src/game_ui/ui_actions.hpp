// MIT License © 2026 Binary Dice Games
/**
 * @file ui_actions.hpp
 * @brief No-code UI behaviour: action lists and the helpers bindings share
 *        (spec/44_game_ui/DESIGN.md section 8.1).
 *
 * An action list (a widget's `"on_click"`, ...) is a `dynamic` whose
 * numeric entries `0..n-1` are `"UiAction"` objects run in order. Each has a
 * `"kind"` and kind-specific fields; targets are object paths relative to
 * the widget (`"../Options"`) or absolute (`"/UI/HUD/PauseMenu"`, starting
 * with the layer name). A failing action logs once (per action object) and
 * the remaining actions still run.
 */
#pragma once

#include "src/bison/bison_object.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>

namespace bdg::genie {

class audio_manager;
class event_manager;
class localization_manager;
class object;
class save_manager;
class scene;
class scene_loader;
class settings_store;

/// @brief What actions may touch; null members disable their action kinds.
struct ui_action_services {
  std::shared_ptr<event_manager> events;
  std::shared_ptr<audio_manager> audio;
  std::shared_ptr<localization_manager> localization;
  std::shared_ptr<settings_store> settings;
  std::shared_ptr<scene_loader> loader;
  std::shared_ptr<save_manager> saves;
  /// `Call` on scripts: `genie.send(object, method, **params)`.
  std::function<void(std::uint32_t object_id, const std::string& method, bison::dynamic_ptr params)> send_message;
  /// `Quit`: ends the game session (ignored while playing in the editor).
  std::function<void()> quit;
  /// `OpenPanel` / `ClosePanel` / `Back` (ui_manager fills these).
  std::function<bool(scene&, object& panel)> open_panel;
  std::function<bool(scene&, object& panel)> close_panel;
  std::function<bool(scene&)> back;
};

/// @brief The widget's new value, for the `$value`/`$index`/`$text` tokens.
struct ui_action_args {
  bison::field value;
  int32_t index = -1;
  std::string text;
};

/**
 * @brief The object @p path names, starting at @p from.
 *
 * Empty or `"."` is @p from; `".."` steps to the parent; other segments
 * name children (same-named siblings: the lowest `"sibling_order"`). A path
 * starting with `/` starts at a layer of @p sc: `"/<layer>/<root>/<child>"`.
 *
 * @return The object, or null when a segment does not resolve.
 */
object* resolve_ui_path(scene& sc, object& from, const std::string& path);

/**
 * @brief The path from @p from that names @p to: relative when they share an
 *        ancestor object, else `"/<layer>/..."`. `"."` when they are the same.
 * @return The path, or nullopt when no path resolves to @p to (e.g. a sibling
 *         with the same name shadows it).
 */
std::optional<std::string> make_ui_path(scene& sc, object& from, object& to);

/**
 * @brief Write @p src into @p dst converted to the type @p dst holds
 *        (`bool`, `int32_t`, `float`, `std::string`, `key_t`; an empty
 *        @p dst takes @p src as is).
 * @return True when @p dst changed.
 * @throws std::runtime_error when the value does not convert.
 */
bool assign_converted(bison::field& dst, const bison::field& src);

/**
 * @brief Run the action list @p list for @p widget.
 * @param warned  Actions that already logged a failure (each logs once).
 * @return The number of actions that failed.
 */
int run_ui_actions(const bison::dynamic& list, scene& sc, object& widget, const ui_action_args& args,
                   const ui_action_services& services, std::unordered_set<const void*>& warned);

/// @brief Register `"UiAction"` (the entries of action lists).
void register_ui_actions();

} // namespace bdg::genie
