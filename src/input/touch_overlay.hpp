// MIT License © 2026 Binary Dice Games
/**
 * @file touch_overlay.hpp
 * @brief On-screen sticks and buttons for touch screens: which finger holds
 *        which control, and what the input actions they stand for get. The
 *        controls come from the project's settings (docs/platforms.md, "Touch
 *        controls") and from the game's UI (docs/game_ui.md, "Touch
 *        controls").
 */
#pragma once

#include "src/bison/bison_object.hpp"
#include "src/input/input_gesture_recognizer.hpp"
#include "src/math/rect.hpp"
#include "src/math/vec2.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace bdg::genie {

/// @brief One stick or button of the overlay.
struct touch_control {
  bool stick = false;
  std::string action;  ///< `"<map>/<action>"`, or a bare action name.
  std::string label;   ///< Text on a button.
  bool right = false;  ///< Placed from the right edge, else the left one.
  bool top = false;    ///< Placed from the top edge, else the bottom one.
  vec2 offset{0.2f, 0.2f}; ///< From that corner to the centre; 1 is the view's short side.
  float size = 0.15f;  ///< Diameter, in the same unit.
  float value = 1.0f;  ///< What a button gives to an axis action.
};

/// @brief The directions a stick answers to.
enum class touch_axes { both, horizontal, vertical };

/**
 * @brief A control of the game's UI, or something of it that lies over
 *        controls, as `ui_manager` places it. All in window pixels.
 */
struct touch_target {
  uint32_t id = 0;            ///< Its object's id: a finger stays on it from frame to frame.
  rect area{};                ///< Where a finger takes it.
  std::string action;         ///< As touch_control::action. Empty: no control, it only covers those below.
  bool stick = false;
  float value = 1.0f;         ///< Buttons: as touch_control::value.
  vec2 center{0.0f, 0.0f};    ///< Sticks: where they rest.
  float travel = 0.0f;        ///< Sticks: the finger's way from the centre to full tilt.
  float deadzone = 0.15f;     ///< Sticks: tilt that counts as none, 0..1.
  bool floating = false;      ///< Sticks: the centre is where the finger goes down.
  touch_axes axes = touch_axes::both;
};

/// @brief How a finger holds a touch_target.
struct touch_hold {
  vec2 center{0.0f, 0.0f}; ///< Sticks: where the stick is now, in window pixels.
  vec2 knob{0.0f, 0.0f};   ///< Sticks: the tilt, up to length 1.
};

/// @brief What the overlay adds to an input action.
struct touch_action {
  bool pressed = false;
  float x = 0.0f; ///< Axis1D value, or Axis2D x.
  float y = 0.0f; ///< Axis2D y; down is positive, as on gamepads.
};

/// @brief A finger that acts as the mouse in place of one on a control.
struct touch_pointer {
  vec2 at{0.0f, 0.0f};  ///< In window pixels.
  bool down = true;     ///< False in the one frame after it lifted.
  bool pressed = false; ///< It went down this frame.
};

/// @brief Where the game is in the window, in window pixels.
struct touch_view {
  vec2 window{0.0f, 0.0f}; ///< The window's size.
  rect area{};             ///< The part of the view that controls may use (its safe area).
};

/**
 * @brief The overlay of one session. Render thread only.
 *
 * Every frame `input_manager` hands update() the fingers on the screen; the
 * overlay keeps those that went down on a control until they lift, wherever
 * they move, and leaves the others to the game. The view then draws the
 * controls and says where it is with set_view(); a frame without one (another
 * scene view, a menu over the game) releases everything. The controls of the
 * game's UI are handed over the same way, with set_targets().
 */
class touch_overlay {
 public:
  /// @brief Reads the settings group `"controls"`. Controls without an
  ///        `"action"` are skipped.
  explicit touch_overlay(const bison::dynamic& settings);

  /// @brief The overlay the configuration asks for, or null when
  ///        `controls.overlay` is off or there are no controls.
  static std::shared_ptr<touch_overlay> from_config();

  const std::vector<touch_control>& controls() const { return controls_; }
  float opacity() const { return opacity_; }

  /// @brief Show or hide one control (its action may not be in use now).
  void set_shown(size_t control, bool shown);
  bool shown(size_t control) const { return held_[control].shown; }

  /// @brief The controls are on screen this frame, in @p view.
  void set_view(const touch_view& view);

  /**
   * @brief The controls of the game's UI on screen this frame.
   * @param targets  Back to front: a finger takes the last one under it.
   * @param window   The window's size in pixels.
   */
  void set_targets(std::vector<touch_target> targets, vec2 window);
  /// @brief How the target with @p id is held, or nothing when it is not.
  std::optional<touch_hold> held_target(uint32_t id) const;

  /**
   * @brief Take this frame's fingers; call once per frame.
   * @param touches  Every finger, in fractions of the window. The overlay's
   *                 own are removed.
   * @param enabled  False releases everything and takes no finger.
   */
  void update(std::vector<touch_point>& touches, bool enabled = true);

  /// @brief What the held controls of @p map's action @p name add up to, or
  ///        nothing when none is held.
  std::optional<touch_action> action(const std::string& map, const std::string& name) const;

  /// @brief Is the finger that the system turns into the mouse one that took a
  ///        control, until and including the frame it lifts? The mouse is then
  ///        not the game's; pointer() may be.
  bool owns_pointer() const { return owns_pointer_; }
  /// @brief The finger to use as the mouse instead: the first one beside the
  ///        controls to go down while owns_pointer(), until it lifts.
  const std::optional<touch_pointer>& pointer() const { return stand_in_; }
  bool any_held() const;

  /// @brief A control's place in window pixels, for drawing.
  struct placed {
    vec2 center{0.0f, 0.0f};
    float radius = 0.0f;
    vec2 knob{0.0f, 0.0f}; ///< Sticks: where the knob is, -1..1 on each axis.
    bool held = false;
  };
  placed place(size_t control) const;

 private:
  struct hold {
    std::optional<uint64_t> finger;
    vec2 knob{0.0f, 0.0f};
    bool shown = true;
  };
  struct target_hold {
    uint64_t finger = 0;
    touch_hold state;
  };
  bool taken(uint64_t finger) const;
  void update_pointer(const std::vector<touch_point>& touches);
  void update_targets(const std::vector<touch_point>& touches, bool active);
  const touch_target* target_at(vec2 point) const;
  void follow(const touch_target& target, vec2 point, touch_hold& hold) const;
  void follow(size_t control, vec2 point);

  std::vector<touch_control> controls_;
  std::vector<hold> held_; ///< One per control.
  float opacity_ = 0.35f;
  float scale_ = 1.0f;
  touch_view view_;
  bool on_screen_ = false;             ///< set_view() since the last update().
  std::vector<touch_target> targets_;
  std::unordered_map<uint32_t, target_hold> target_holds_; ///< By target id.
  vec2 target_window_{0.0f, 0.0f};
  bool targets_on_screen_ = false;     ///< set_targets() since the last update().
  std::vector<uint64_t> known_;        ///< The fingers of the last update().
  std::optional<uint64_t> pointer_;    ///< The finger SDL turns into the mouse.
  bool pointer_muted_ = false;         ///< The mouse is not the game's until `pointer_` lifts.
  bool owns_pointer_ = false;
  uint64_t stand_in_finger_ = 0;
  std::optional<touch_pointer> stand_in_;
};

} // namespace bdg::genie
