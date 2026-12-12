// MIT License © 2026 Binary Dice Games
/**
 * @file ui_navigation.hpp
 * @brief Gamepad/keyboard navigation of the game UI
 *        (spec/44_game_ui/DESIGN.md section 5.6): the per-frame navigation
 *        input, automatic neighbour picking, direction repeat and the
 *        built-in `UI` action map.
 */
#pragma once

#include "src/input/input_action_map.hpp"
#include "src/math/vec2.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace bdg::genie {

class input_manager;

/// @brief A navigation direction (screen space: up is -y).
enum class ui_nav_dir { up, down, left, right };

/// @brief The unit vector of @p dir (y down).
vec2 ui_nav_vector(ui_nav_dir dir);

/// @brief `"nav_mode"` of an interactable.
enum class ui_nav_mode { automatic, explicit_only, horizontal, vertical, none };

/**
 * @brief One frame of navigation input, as the `UI` action map resolves
 *        it: the held navigate vector and the held buttons. ui_manager
 *        detects presses (edges) and repeats itself.
 */
struct ui_nav_input {
  vec2 navigate{0.0f, 0.0f}; ///< `ui_navigate` (y down), each axis in [-1, 1].
  bool submit = false;       ///< `ui_submit` held.
  bool cancel = false;       ///< `ui_cancel` held.
  bool page_prev = false;    ///< `ui_page_prev` held.
  bool page_next = false;    ///< `ui_page_next` held.
  bool focus_next = false;   ///< `ui_focus_next` (Tab) held.
  vec2 scroll{0.0f, 0.0f};   ///< `ui_scroll` (right stick, y down): scrolls a scroll view.

  bool operator==(const ui_nav_input&) const = default;
};

/// @brief The dominant direction of @p v when it is past 0.5, else none.
std::optional<ui_nav_dir> ui_nav_direction(vec2 v);

/**
 * @brief Turns a held direction into navigation steps: one on the press,
 *        then repeats after 0.4 s every 0.1 s while held.
 */
class ui_nav_repeater {
 public:
  /// @brief Feed this frame's direction; returns the step to take, if any.
  std::optional<ui_nav_dir> update(std::optional<ui_nav_dir> held, float dt);

 private:
  std::optional<ui_nav_dir> held_;
  float until_next_ = 0.0f;
};

/// @brief A widget navigation may move to.
struct ui_nav_candidate {
  std::uint32_t id = 0;
  vec2 centre{0.0f, 0.0f}; ///< Rect centre, in the canvas's space (y down).
};

/**
 * @brief The automatic neighbour of @p from in @p dir: the candidate whose
 *        centre lies in the 90-degree cone around @p dir, with the lowest
 *        distance + 2 x perpendicular offset. @p from itself is skipped.
 * @return Its id, or nullopt when the cone is empty.
 */
std::optional<std::uint32_t> ui_pick_neighbour(vec2 from, ui_nav_dir dir,
                                               const std::vector<ui_nav_candidate>& candidates,
                                               std::uint32_t from_id = 0);

/// @brief The built-in `UI` action map (arrows/WASD, D-pad and left stick
///        navigate; Enter/Space/south submit; Escape/east cancel;
///        shoulders and Q/E page; Tab moves focus forward).
input_action_map_ptr make_builtin_ui_action_map();

/// @brief Adds the built-in `UI` map to @p input and enables it (at session
///        start). A project's own map named `UI`, loaded later, replaces
///        it by name and stays enabled.
void install_builtin_ui_action_map(input_manager& input);

/// @brief This frame's navigation input from @p input's `UI` actions.
ui_nav_input read_ui_nav_input(const input_manager& input);

} // namespace bdg::genie
