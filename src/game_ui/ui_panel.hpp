// MIT License © 2026 Binary Dice Games
/**
 * @file ui_panel.hpp
 * @brief `UiPanelComponent` (spec/44_game_ui/DESIGN.md section 5.5): a
 *        screen or popup of a menu, opened and closed as a stack per canvas
 *        by `ui_manager`.
 */
#pragma once

#include "src/scene/component.hpp"

#include <string>

namespace bdg::genie {

/// @brief `"transition"` of a panel.
enum class ui_panel_transition { none, fade, scale, slide_left, slide_right, slide_up, slide_down, animation };

/**
 * @brief A menu panel. Fields: `"open_on_start"`, `"modal"`,
 *        `"close_on_back"`, `"hide_below"`, `"default_focus"` (object
 *        path), `"remember_focus"`, `"transition"`, `"transition_time"`,
 *        `"pause_game"`, `"open_sound"`, `"close_sound"`.
 *
 * Holds settings, open()/close() requests (delivered by the next
 * `ui_manager::process_input()`) and the open flag the manager keeps.
 */
class ui_panel_component : public component {
 public:
  explicit ui_panel_component(bison::dynamic&& base) : component(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<ui_panel_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  bool open_on_start() const { return get_as<bool>(bison::key_t{"open_on_start"}, false); }
  bool modal() const { return get_as<bool>(bison::key_t{"modal"}, false); }
  bool close_on_back() const { return get_as<bool>(bison::key_t{"close_on_back"}, true); }
  bool hide_below() const { return get_as<bool>(bison::key_t{"hide_below"}, true); }
  bison::key_t default_focus() const { return get_as<bison::key_t>(bison::key_t{"default_focus"}, bison::key_t{0U}); }
  bool remember_focus() const { return get_as<bool>(bison::key_t{"remember_focus"}, true); }
  ui_panel_transition transition() const;
  float transition_time() const { return get_as<float>(bison::key_t{"transition_time"}, 0.15f); }
  bool pause_game() const { return get_as<bool>(bison::key_t{"pause_game"}, false); }
  std::string open_sound() const { return get_as<std::string>(bison::key_t{"open_sound"}, std::string{}); }
  std::string close_sound() const { return get_as<std::string>(bison::key_t{"close_sound"}, std::string{}); }

  /// @brief Whether the panel is in its canvas's stack (runtime).
  bool is_open() const { return open_; }
  void set_open(bool open) { open_ = open; }

  /// @brief Request opening / closing (scripts); delivered on the next
  ///        `ui_manager::process_input()`.
  void request_open() { request_ = request::open; }
  void request_close() { request_ = request::close; }
  /// @brief Takes the pending request: +1 open, -1 close, 0 none.
  int take_request() {
    const int r = request_ == request::open ? 1 : request_ == request::close ? -1 : 0;
    request_ = request::none;
    return r;
  }

 private:
  enum class request { none, open, close };
  bool open_ = false;
  request request_ = request::none;
};

/// @brief Register `UiPanelComponent` (parent `"Component"`).
void register_ui_panel();

} // namespace bdg::genie
