// MIT License © 2026 Binary Dice Games
/**
 * @file ui_value_widgets.hpp
 * @brief Game UI value widgets (spec/44_game_ui/DESIGN.md sections 6.3,
 *        6.4, 6.6, 6.7, 6.9): toggles and toggle groups (radio, tabs),
 *        selectors, sliders, scrollbars and progress bars.
 *
 * Like the button, these components hold settings and runtime state;
 * `ui_manager` routes input to them, writes their values (running their
 * `"on_changed"`/`"on_committed"` actions and publishing
 * `ui_value_changed`/`ui_value_committed`) and keeps their visuals
 * (checkmark, label, fill, handle) in step with their values every frame,
 * whoever wrote them (a binding, a script, the Inspector).
 */
#pragma once

#include "src/game_ui/ui_widgets.hpp"
#include "src/math/color.hpp"

#include <optional>
#include <string>
#include <vector>

namespace bdg::genie {

/// @brief `"direction"` of a slider or scrollbar: where the value grows.
enum class ui_fill_direction { left_to_right, right_to_left, bottom_to_top, top_to_bottom };

/// @brief Whether @p d runs along x.
inline bool is_horizontal(ui_fill_direction d) {
  return d == ui_fill_direction::left_to_right || d == ui_fill_direction::right_to_left;
}

/**
 * @brief A checkbox or switch (DESIGN 6.3): `"is_on"`, `"checkmark"`
 *        (object path shown when on), `"on_image"`/`"off_image"` (target
 *        image when on/off), `"group"` (path to a `UiToggleGroupComponent`),
 *        `"page"` (tabs: object shown while on), `"on_changed"`,
 *        `"on_turned_on"`, `"on_turned_off"`.
 */
class ui_toggle_component : public ui_interactable {
 public:
  explicit ui_toggle_component(bison::dynamic&& base) : ui_interactable(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<ui_toggle_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  bool is_on() const { return get_as<bool>(bison::key_t{"is_on"}, false); }

  /// `"is_on"` as of the last UI pass (runtime; a newly-on group member wins).
  std::optional<bool> last_on;
};

/**
 * @brief Radio buttons and tabs (DESIGN 6.3): `"allow_none"`, `"pages"`,
 *        `"value"` (the active toggle's object name, bindable) and
 *        `"on_changed"`. Its members are the toggles whose `"group"` path
 *        names it.
 */
class ui_toggle_group_component : public component {
 public:
  explicit ui_toggle_group_component(bison::dynamic&& base) : component(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<ui_toggle_group_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  bool allow_none() const { return get_as<bool>(bison::key_t{"allow_none"}, false); }
  bool pages() const { return get_as<bool>(bison::key_t{"pages"}, false); }
  std::string value() const { return get_as<std::string>(bison::key_t{"value"}, std::string{}); }

  /// The group value last applied (runtime): an external write differs.
  std::optional<std::string> applied_value;
};

/// @brief One option of a selector.
struct ui_option {
  std::string label; ///< Shown text; may be a `$$KEY`.
  std::string value; ///< Defaults to the index.
};

/**
 * @brief The "< Option >" picker (DESIGN 6.4): `"options"` (entries
 *        0..n-1 with `"label"` and `"value"`), `"options_source"` (`List`,
 *        `Languages`), `"index"` (bindable), `"value"` (the current
 *        option's value, kept in step; bind it to bind by value), `"wrap"`,
 *        `"label"`, `"prev_button"`, `"next_button"`, `"indicator"` and
 *        `"on_changed"` (`$value`, `$index`). Left/right change it while
 *        focused.
 */
class ui_selector_component : public ui_interactable {
 public:
  explicit ui_selector_component(bison::dynamic&& base) : ui_interactable(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<ui_selector_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  int32_t index() const { return get_as<int32_t>(bison::key_t{"index"}, 0); }
  bool wrap() const { return get_as<bool>(bison::key_t{"wrap"}, true); }
  /// @brief The `"options"` list entries (the `List` source).
  std::vector<ui_option> list_options() const;

  /// The `"value"` last applied (runtime): an external write differs.
  std::optional<std::string> applied_value;
  /// The `"index"` at which an external value matching no option was kept
  /// (runtime): changing the index replaces that value.
  std::optional<int32_t> kept_at_index;
};

/**
 * @brief A number in a range (DESIGN 6.6): `"min"`, `"max"`, `"value"`,
 *        `"step"`, `"direction"`, `"fill"`, `"handle"`, `"track_click"`
 *        (`Jump`/`Step`), `"nav_step"` (0 = step, else a tenth of the
 *        range), `"value_label"`, `"value_format"`, `"on_changed"`,
 *        `"on_committed"`.
 */
class ui_slider_component : public ui_interactable {
 public:
  explicit ui_slider_component(bison::dynamic&& base) : ui_interactable(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<ui_slider_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  float min_value() const { return get_as<float>(bison::key_t{"min"}, 0.0f); }
  float max_value() const { return get_as<float>(bison::key_t{"max"}, 1.0f); }
  float value() const { return get_as<float>(bison::key_t{"value"}, 0.0f); }
  float step() const { return get_as<float>(bison::key_t{"step"}, 0.0f); }
  ui_fill_direction direction() const;
  /// @brief The change per navigation press.
  float nav_step() const;
  /// @brief @p v clamped to the range and snapped to the step.
  float constrain(float v) const;

  /// Value when the current drag or navigation began (runtime): committed
  /// once it ends if the value differs.
  std::optional<float> edit_start;
  /// The pointer drags the value (runtime).
  bool dragging = false;
};

/**
 * @brief A handle in a track (DESIGN 6.7): `"value"` (0..1), `"size"`
 *        (handle fraction), `"direction"`, `"steps"` (0 = continuous),
 *        `"handle"`, `"on_changed"`.
 */
class ui_scrollbar_component : public ui_interactable {
 public:
  explicit ui_scrollbar_component(bison::dynamic&& base) : ui_interactable(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<ui_scrollbar_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  float value() const { return get_as<float>(bison::key_t{"value"}, 0.0f); }
  float size() const { return get_as<float>(bison::key_t{"size"}, 0.2f); }
  int32_t steps() const { return get_as<int32_t>(bison::key_t{"steps"}, 0); }
  ui_fill_direction direction() const;
  /// @brief @p v clamped to 0..1 and snapped to the steps.
  float constrain(float v) const;

  /// Pointer offset from the handle start when a drag began (runtime).
  std::optional<float> grab;
};

/// @brief One `"gradient"` key of a progress bar.
struct ui_gradient_key {
  float at = 0.0f;
  color4 color{1.0f, 1.0f, 1.0f, 1.0f};
};

/**
 * @brief Display-only fill (DESIGN 6.9): `"min"`, `"max"`, `"value"`,
 *        `"fill"`, `"delayed_fill"`, `"delay"`, `"catch_up_speed"`,
 *        `"smoothing"`, `"value_label"`, `"value_format"`, `"gradient"`
 *        (entries with `"at"` and `"color"`).
 */
class ui_progress_bar_component : public component {
 public:
  explicit ui_progress_bar_component(bison::dynamic&& base) : component(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<ui_progress_bar_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  float min_value() const { return get_as<float>(bison::key_t{"min"}, 0.0f); }
  float max_value() const { return get_as<float>(bison::key_t{"max"}, 1.0f); }
  float value() const { return get_as<float>(bison::key_t{"value"}, 0.0f); }
  std::vector<ui_gradient_key> gradient() const;

  // ── Runtime animation state (ui_manager) ────────────────────────────────
  std::optional<float> shown;       ///< Displayed fraction (smoothing).
  float from = 0.0f;                ///< Fraction a smoothing run started at.
  float target = 0.0f;              ///< Fraction it runs to.
  float elapsed = 0.0f;             ///< Seconds into the run.
  std::optional<float> trail;       ///< Delayed fill fraction.
  float trail_wait = 0.0f;          ///< Seconds before the trail moves.
};

/// @brief The colour of @p keys at @p t (sorted by `at`; clamped at the
///        ends; white when empty).
color4 ui_gradient_at(const std::vector<ui_gradient_key>& keys, float t);

/**
 * @brief Formats a widget value for its label: `"percent"` gives
 *        `round(100 t)%`; otherwise `{0}` becomes @p value (an integer
 *        when whole, else up to two decimals) and `{1}` @p max.
 */
std::string ui_format_value(const std::string& format, float value, float max, float t);

/// @brief Register the value widget classes (parent `"Component"`).
void register_ui_value_widgets();

} // namespace bdg::genie
