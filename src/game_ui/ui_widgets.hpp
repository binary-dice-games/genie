// MIT License © 2026 Binary Dice Games
/**
 * @file ui_widgets.hpp
 * @brief Game UI widgets (spec/44_game_ui/DESIGN.md section 6): the shared
 *        interactable fields and state (`ui_interactable`, 6.1) and
 *        `UiButtonComponent` (6.2).
 *
 * Widgets hold settings and their runtime state; `ui_manager` routes input
 * to them, runs their state machines and applies their transitions.
 */
#pragma once

#include "src/game_ui/ui_navigation.hpp"
#include "src/math/color.hpp"
#include "src/scene/component.hpp"

#include <optional>
#include <string>

namespace bdg::genie {

/// @brief An interactable's visual state (DESIGN 6.1).
enum class ui_state { normal, hover, pressed, selected, disabled };

/// @brief `"Normal"`, `"Hover"`, `"Pressed"`, `"Selected"`, `"Disabled"`.
const char* ui_state_name(ui_state state);

/// @brief `"transition"`: how the target shows the state.
enum class ui_transition { none, color_tint, sprite_swap, animation };

/**
 * @brief Base of every widget: the interactable fields of DESIGN 6.1
 *        (`"interactable"`, `"transition"`, `"<state>_image"`,
 *        `"<state>_color"`, `"fade_time"`, `"hover_sound"`,
 *        `"press_sound"`, `"disabled_sound"`, `"tooltip"`, `"nav_mode"`, `"nav_up"`..
 *        `"nav_right"`) and the runtime
 *        state `ui_manager` drives. The transition shows on the target
 *        object's `SpriteComponent` (and the label with `"label_colors"`).
 */
class ui_interactable : public component {
 public:
  explicit ui_interactable(bison::dynamic&& base) : component(std::move(base)) {}

  /// @brief `"interactable"` (default `true`).
  bool interactable() const;
  ui_transition transition() const;
  /// @brief `"target"`: the object path whose look follows the state
  ///        (empty: the widget's own object).
  bison::key_t target_ref() const { return get_as<bison::key_t>(bison::key_t{"target"}, bison::key_t{0U}); }
  /// @brief `"label"`: the label's object path (empty: the first child
  ///        with a `TextComponent`).
  bison::key_t label_ref() const { return get_as<bison::key_t>(bison::key_t{"label"}, bison::key_t{0U}); }
  /// @brief `"label_colors"`: `ColorTint` also tints the label.
  bool label_colors() const { return get_as<bool>(bison::key_t{"label_colors"}, false); }
  /// @brief Whether state changes play animations on the target
  ///        (`Animation` transition or `"state_animations"`).
  bool state_animations() const {
    return transition() == ui_transition::animation || get_as<bool>(bison::key_t{"state_animations"}, false);
  }
  /// @brief The image for @p state; an empty state falls back to
  ///        `"normal_image"` (empty when that is empty too).
  std::string state_image(ui_state state) const;
  /// @brief The tint for @p state (`ColorTint`).
  color4 state_color(ui_state state) const;
  float fade_time() const;
  /// @brief `"hover_sound"`, `"press_sound"` or `"disabled_sound"`.
  std::string sound(const char* field_name) const;
  /// @brief `"nav_mode"` (DESIGN 5.6).
  ui_nav_mode nav_mode() const;
  /// @brief The explicit `"nav_up"`/`"nav_down"`/`"nav_left"`/`"nav_right"`
  ///        object path for @p dir (empty when not set).
  bison::key_t nav_target(ui_nav_dir dir) const;

  /// @brief The current state (runtime, set by `ui_manager`).
  ui_state state() const { return state_; }
  void set_state(ui_state state) { state_ = state; }

  // ── Transition bookkeeping (runtime, used by ui_manager) ────────────────
  /// The target mesh's own image and colour, remembered before the first
  /// transition changes them, so empty states restore them.
  std::optional<std::string> base_image;
  std::optional<color4> base_color;
  /// The tint shown now (fades toward the state's colour).
  std::optional<color4> shown_tint;
  /// The label's own colour and the tint shown on it (`"label_colors"`).
  std::optional<color4> label_base_color;
  std::optional<color4> label_tint;
  /// The state whose animation last played (`state_animations()`).
  std::optional<ui_state> animated_state;

 private:
  ui_state state_ = ui_state::normal;
};

/// @brief `UiButtonComponent::"click_on"`.
enum class ui_click_on { release, press };

/**
 * @brief A clickable image with or without a label (DESIGN 6.2): fields
 *        `"click_on"` (`Release`/`Press`), `"repeat"` (held: clicks after
 *        0.4 s, then every 0.1 s) and `"hold_time"` (> 0: must be held that
 *        long to click), plus the interactable fields.
 *
 * A click publishes `ui_click` (source = the button object; scripts get
 * `on_ui_click(event)`). click() requests one from code; it is delivered by
 * the next `ui_manager::process_input()`.
 */
class ui_button_component : public ui_interactable {
 public:
  explicit ui_button_component(bison::dynamic&& base) : ui_interactable(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<ui_button_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  ui_click_on click_on() const;
  bool repeat() const;
  float hold_time() const;

  /// @brief Hold-to-confirm progress in [0, 1] while held (0 otherwise).
  float progress() const { return progress_; }
  void set_progress(float progress) { progress_ = progress; }

  /// @brief Request a click (scripts, tests); delivered on the next
  ///        `ui_manager::process_input()`.
  void click() { click_requested_ = true; }
  /// @brief Takes the pending click() request.
  bool take_click_request() {
    const bool requested = click_requested_;
    click_requested_ = false;
    return requested;
  }

 private:
  float progress_ = 0.0f;
  bool click_requested_ = false;
};

/// @brief Add the interactable fields (DESIGN 6.1) to a widget prototype.
void add_ui_interactable_fields(bison::dynamic& proto);

/// @brief Register `UiButtonComponent`, `UiPanelComponent` and the value
///        widgets (parent `"Component"`).
void register_ui_widgets();

} // namespace bdg::genie
