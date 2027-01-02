// MIT License © 2026 Binary Dice Games
/**
 * @file input_injector.hpp
 * @brief Synthetic input for agents and tests: a queue of steps the window
 *        plays one per frame, as if a person used the mouse, the keyboard, a
 *        gamepad, or as if input actions fired by themselves
 *        (spec/12_input/DESIGN.md, "Injected input").
 */
#pragma once

#include "src/bison/bison_sync.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace bdg::genie {

/// @brief What an injected input action resolves to.
struct injected_action {
  bool pressed = false;           ///< Button actions.
  float x = 0.0f;                 ///< Axis1D value, or Axis2D x.
  float y = 0.0f;                 ///< Axis2D y.
  bool operator==(const injected_action&) const = default;
};

/// @brief A gesture to report as if fingers had made it; see `gesture_result`
///        for what each value means.
struct injected_gesture {
  std::string phase = "performed"; ///< `started`, `performed` or `canceled`.
  std::string direction;           ///< Swipes: `up`, `down`, `left`, `right`.
  std::map<std::string, float> values;
};

/// @brief One step of a sequence. Each step but `wait` and `text` has a frame
///        of its own, so a press is seen before its release.
struct injected_step {
  enum class kind {
    wait,          ///< For @ref ms milliseconds.
    mouse_move,    ///< To (@ref x, @ref y), fractions (0..1) of the window.
    mouse_button,  ///< @ref name `mouse_left`/`mouse_right`/`mouse_middle`, @ref down.
    wheel,         ///< @ref x and @ref y notches.
    key,           ///< @ref name (`is_injectable_key()`), @ref down.
    text,          ///< Types @ref name, UTF-8.
    control,       ///< A gamepad control, plugging it in: @ref name (`injected_control_name()`), @ref x (0 releases).
    gamepad,       ///< Plugs gamepad number @ref ms in (@ref down) or out.
    action,        ///< Holds @ref name (`injected_action_name()`) at @ref action.
    action_clear,  ///< Gives action @ref name back to its bindings.
    gesture,       ///< Reports @ref gesture_value for action @ref name, once.
    touch,         ///< Finger @ref ms (0..9) at (@ref x, @ref y), fractions of the window; @ref down false lifts it.
    release_all    ///< Lets go of everything held.
  };
  kind what = kind::wait;
  std::string name;
  bool down = false;
  float x = 0.0f;
  float y = 0.0f;
  int ms = 0;                     ///< Milliseconds, or the number of a finger or a gamepad.
  injected_action action;
  injected_gesture gesture_value;
};

/// @brief What the injector holds down right now.
struct injected_state {
  std::optional<std::array<float, 2>> mouse;      ///< Fractions of the window.
  std::map<int, std::array<float, 2>> fingers;    ///< On the touch screen, by number: fractions of the window.
  std::set<int> gamepads;                         ///< Plugged in, by number; `release_all` leaves them.
  std::map<std::string, float> controls;          ///< Input-map control name -> value (1 for keys and buttons).
  std::map<std::string, injected_action> actions; ///< `injected_action_name()` -> value.
  std::map<std::string, injected_gesture> gestures; ///< This frame's, by action.
};

/**
 * @brief Queue and state of injected input. One per window, owned by its
 *        renderer; every method may be called from any thread.
 *
 * The render thread calls `next_frame()` once per frame and passes the steps
 * to the UI (`src/imgui/injected_input.hpp`); `input_manager` overlays
 * `state()` on the devices it samples. Both see a step in the same frame.
 */
class input_injector {
 public:
  using clock = std::chrono::steady_clock;

  /**
   * @brief Queue @p steps after those already waiting.
   * @return Ready once a frame has been drawn after the last step (also when
   *         `cancel()` drops the steps).
   */
  std::future<void> submit(std::vector<injected_step> steps);

  /// @brief Drop the queued steps and release everything on the next frame.
  void cancel();

  /// @brief Start a frame: apply the steps due at @p now to `state()` and
  ///        return them. Render thread.
  std::vector<injected_step> next_frame(clock::time_point now = clock::now());

  injected_state state() const;

  /// @brief Are steps waiting, or is something held down?
  bool busy() const;

  /// @brief The person moved the real mouse: stop overriding its position
  ///        (kept while steps or buttons are pending).
  void yield_mouse();

 private:
  struct entry {
    injected_step step;
    std::shared_ptr<std::promise<void>> done; ///< On a submission's end marker only.
  };
  struct data {
    std::deque<entry> queue;
    injected_state state;
    std::optional<clock::time_point> wait_until;
  };
  bison::synchronized<data> data_{data{}};
};

/// @brief The key names `kind::key` takes: those of the input maps, plus
///        editing and punctuation keys (`"delete"`, `"home"`, `"minus"`...).
const std::vector<std::string>& injectable_keys();
bool is_injectable_key(const std::string& name);

/// @brief @p control on gamepad number @p gamepad, the first being 1:
///        `"button_south"`, `"gamepad2/button_south"`.
std::string injected_control_name(int gamepad, const std::string& control);

/// @brief The number of the gamepad and the control of an
///        `injected_control_name()`.
std::pair<int, std::string> parse_injected_control(const std::string& name);

/// @brief Action @p path (`"<map>/<action>"`) of player @p player, 0 for the
///        devices of no player: `"Player/Jump"`, `"Player/Jump#2"`.
std::string injected_action_name(const std::string& path, int player);

} // namespace bdg::genie
