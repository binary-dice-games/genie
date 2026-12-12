// MIT License © 2026 Binary Dice Games
/**
 * @file ui_complex_widgets.hpp
 * @brief Game UI widgets with their own runtime machinery
 *        (spec/44_game_ui/DESIGN.md sections 6.5, 6.8, 6.10, 6.12, 6.13):
 *        scroll views, dropdowns, text inputs, input prompts and tooltips.
 *
 * As with the other widgets, the components hold settings and runtime
 * state; `ui_manager` drives them: it scrolls scroll views (drag, wheel,
 * right stick, inertia, elasticity, snapping, follow-focus), opens a
 * dropdown's list as a modal panel, edits the focused text input from the
 * frame's typed text and editing keys, shows the glyph of an action's
 * binding, and shows the canvas tooltip for the hovered or focused widget.
 */
#pragma once

#include "src/game_ui/ui_scroll.hpp"
#include "src/game_ui/ui_text_edit.hpp"
#include "src/game_ui/ui_value_widgets.hpp"
#include "src/game_ui/ui_widgets.hpp"
#include "src/math/color.hpp"
#include "src/math/rect.hpp"
#include "src/math/vec2.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace bdg::genie {

/// @brief `"scrollbar_visibility"` of a scroll view.
enum class ui_scrollbar_visibility { permanent, auto_hide, auto_hide_and_expand_viewport };

/**
 * @brief Content larger than its viewport (DESIGN 6.8): `"viewport"`
 *        (path, empty: this object; it should carry a `UiMaskComponent`),
 *        `"content"` (path, empty: the viewport's first rect child; it
 *        must be a direct child of the viewport), `"horizontal"`,
 *        `"vertical"`, `"movement"` (`Unrestricted`, `Elastic`,
 *        `Clamped`), `"elasticity"`, `"inertia"`, `"deceleration_rate"`,
 *        `"scroll_sensitivity"`, `"horizontal_scrollbar"`,
 *        `"vertical_scrollbar"`, `"scrollbar_visibility"`, `"snap"`
 *        (`None`, `Children`), `"follow_focus"`, `"normalized_position"`
 *        (x: 0 = left; y: 1 = top) and `"on_scrolled"`.
 */
class ui_scroll_view_component : public component {
 public:
  explicit ui_scroll_view_component(bison::dynamic&& base) : component(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<ui_scroll_view_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  bool horizontal() const { return get_as<bool>(bison::key_t{"horizontal"}, false); }
  bool vertical() const { return get_as<bool>(bison::key_t{"vertical"}, true); }
  /// @brief Whether axis 0 (x) or 1 (y) scrolls.
  bool allows(int axis) const { return axis == 0 ? horizontal() : vertical(); }
  ui::scroll_movement movement() const;
  float elasticity() const { return get_as<float>(bison::key_t{"elasticity"}, 0.1f); }
  bool inertia() const { return get_as<bool>(bison::key_t{"inertia"}, true); }
  float deceleration_rate() const { return get_as<float>(bison::key_t{"deceleration_rate"}, 0.135f); }
  float sensitivity() const { return get_as<float>(bison::key_t{"scroll_sensitivity"}, 30.0f); }
  ui_scrollbar_visibility scrollbar_visibility() const;
  bool snap_children() const;
  bool follow_focus() const { return get_as<bool>(bison::key_t{"follow_focus"}, true); }
  /// @brief `"normalized_position"` (default (0, 1): left, top).
  vec2 normalized_position() const;

  /// @brief Scroll so the object @p object_id (a descendant of the
  ///        content) is fully visible, animated; applied on the next
  ///        `ui_manager::process_input()`.
  void scroll_to(std::uint32_t object_id) { scroll_to_request = object_id; }
  /// @brief Scroll to normalized position @p position (animated or not).
  void scroll_to_normalized(vec2 position, bool animate) {
    normalized_request = position;
    animate_request = animate;
  }

  // ── Runtime (ui_manager) ────────────────────────────────────────────────
  vec2 offset{0.0f, 0.0f};   ///< Content offset from its laid-out place.
  vec2 velocity{0.0f, 0.0f}; ///< Inertia, units/s.
  bool dragging = false;
  /// An animated scroll's target offset (scroll_to, follow focus, snap).
  std::optional<vec2> target;
  bool settle = false; ///< Snap once the drag and inertia end.
  /// `"normalized_position"` as last written (an outside write differs).
  std::optional<vec2> applied_normalized;
  /// Scrollbar values as last written (a user drag differs).
  std::optional<float> bar_written[2];
  std::uint32_t scroll_to_request = 0;
  std::optional<vec2> normalized_request;
  bool animate_request = false;
};

/**
 * @brief A selector that opens a list (DESIGN 6.5): the selector's
 *        `"options"`, `"options_source"`, `"index"`, `"value"`, `"label"`
 *        and `"on_changed"`, plus `"template"` (path of a hidden list with
 *        a `UiScrollViewComponent`; empty: the first such child) and
 *        `"max_visible"`.
 *
 * Opening clones the content's first child (the item template: a toggle
 * or a button with a label) once per option, sizes the list for
 * `"max_visible"` items, opens it as a modal panel (a `UiPanelComponent`
 * is added when the template has none) and focuses the current item.
 * Choosing an item or `ui_cancel` closes it; the clones are removed.
 */
class ui_dropdown_component : public ui_selector_component {
 public:
  explicit ui_dropdown_component(bison::dynamic&& base) : ui_selector_component(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<ui_dropdown_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  int32_t max_visible() const { return get_as<int32_t>(bison::key_t{"max_visible"}, 6); }

  /// @brief Open the list on the next `ui_manager::process_input()`.
  void open() { open_requested = true; }

  // ── Runtime (ui_manager) ────────────────────────────────────────────────
  bool open_requested = false;
  std::uint32_t list = 0;              ///< The open list object (0: closed).
  std::vector<std::uint32_t> items;    ///< The item clones, by option.
  std::optional<std::vector<float>> list_offsets; ///< The list rect's own offsets.
};

/**
 * @brief Text entry (DESIGN 6.10): `"text"` (bindable), `"placeholder"`
 *        (`$$KEY` allowed; shown at half alpha when empty), `"max_length"`
 *        (code points, 0: unlimited), `"content_type"` (`Standard`,
 *        `Integer`, `Decimal`, `Alphanumeric`, `Name`, `Password`),
 *        `"mask_char"`, `"multiline"`, `"label"` (the interactable field:
 *        the text display), `"caret"` / `"selection"` (paths of quads the
 *        manager places; empty: created under the label at run time),
 *        `"caret_color"`, `"selection_color"`, `"on_changed"` and
 *        `"on_submit"`.
 */
class ui_text_input_component : public ui_interactable {
 public:
  explicit ui_text_input_component(bison::dynamic&& base) : ui_interactable(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<ui_text_input_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  std::string text() const { return get_as<std::string>(bison::key_t{"text"}, std::string{}); }
  std::string placeholder() const { return get_as<std::string>(bison::key_t{"placeholder"}, std::string{}); }
  int32_t max_length() const { return get_as<int32_t>(bison::key_t{"max_length"}, 0); }
  ui::text_content_type content_type() const;
  std::string mask_char() const;
  bool multiline() const { return get_as<bool>(bison::key_t{"multiline"}, false); }
  color4 caret_color() const;
  color4 selection_color() const;

  // ── Runtime (ui_manager) ────────────────────────────────────────────────
  ui::text_edit edit;                       ///< Caret and selection.
  std::string composition;                  ///< IME text being composed.
  std::optional<std::string> applied_text;  ///< `"text"` as last shown.
  float blink = 0.0f;                       ///< Caret blink clock.
  bool selecting = false;                   ///< A pointer drag selects.
  std::optional<color4> label_color;        ///< The label's own colour.
  /// Caret positions (label-local, top of the line) for every code point
  /// index of the shown text, and the line height (from the last layout).
  std::vector<vec2> caret_positions;
  float line_height = 0.0f;
  std::string measured;                     ///< The text the positions are for.
  rect measured_rect{};                     ///< The label box they are for.
};

/**
 * @brief Shows the glyph of the control bound to an action (DESIGN 6.12):
 *        `"action"` (`"<map>/<action>"`) and `"glyphs"` (an atlas path:
 *        the mesh shows `"<glyphs>#<family>-<control>"`, families
 *        `keyboard`, `xbox`, `playstation`, `nintendo`, `generic`). A
 *        `TextComponent` on the object (or no glyph atlas) shows the
 *        control as text instead, e.g. `"[Space]"`.
 */
class ui_input_prompt_component : public component {
 public:
  explicit ui_input_prompt_component(bison::dynamic&& base) : component(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<ui_input_prompt_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  std::string action() const { return get_as<std::string>(bison::key_t{"action"}, std::string{}); }
  std::string glyphs() const { return get_as<std::string>(bison::key_t{"glyphs"}, std::string{}); }
};

/**
 * @brief The canvas tooltip (DESIGN 6.13), on the tooltip object itself (a
 *        hidden panel with a label, a direct child of the canvas):
 *        `"delay"`, `"offset"` (from the pointer, or below the focused
 *        widget) and `"label"` (path; empty: the first text child). Shown
 *        for any interactable whose `"tooltip"` is set, kept inside the
 *        canvas.
 */
class ui_tooltip_component : public component {
 public:
  explicit ui_tooltip_component(bison::dynamic&& base) : component(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<ui_tooltip_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  float delay() const { return get_as<float>(bison::key_t{"delay"}, 0.5f); }
  vec2 offset() const;

  // ── Runtime (ui_manager) ────────────────────────────────────────────────
  std::uint32_t subject = 0; ///< The widget the timer runs for.
  float timer = 0.0f;
  bool shown = false;
};

/// @brief The text shown for @p control of @p device_family (`keyboard`,
///        `xbox`, `playstation`, `nintendo`, `generic`): `"[Space]"`,
///        `"[A]"`, `"[Cross]"`...
std::string ui_prompt_text(const std::string& device_family, const std::string& control);

/// @brief Register the scroll view, dropdown, text input, input prompt and
///        tooltip components.
void register_ui_complex_widgets();

} // namespace bdg::genie
