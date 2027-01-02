// MIT License © 2026 Binary Dice Games
/**
 * @file input_manager.hpp
 * @brief genie::input_manager -- per-session input resolution engine,
 *        registered as "__GenieInputManager" in the "genie" bison namespace.
 */
#pragma once

#include "src/events/event_manager.hpp"
#include "src/input/input_controls.hpp"
#include "src/input/input_action_map.hpp"
#include "src/input/input_gesture_recognizer.hpp"
#include "src/input/input_injector.hpp"
#include "src/math/vec2.hpp"

#include "src/bison/bison_object.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace bdg::genie {

/// @brief A device family (`input_manager::last_device()`).
enum class input_device { keyboard_mouse, gamepad, touch };

class touch_overlay;

/// @brief A control bound to an action (`input_manager::action_controls()`).
struct input_control_ref {
  input_device device = input_device::keyboard_mouse;
  std::string control; ///< e.g. `"space"`, `"button_south"`.
};

/// @brief A loaded input action and its current state
///        (`input_manager::list_actions()`).
struct input_action_info {
  std::string map;
  std::string name;
  std::string kind;                  ///< `button`, `axis1d`, `axis2d` or `gesture`.
  bool enabled = false;              ///< Is its map enabled?
  std::vector<std::string> controls; ///< Keyboard, mouse and gamepad controls bound to it.
  injected_action value;             ///< As resolved by the last tick.
};

/// @brief A local player and the device it plays with
///        (`input_manager::add_player()`).
struct input_player {
  int number = 0; ///< From 1.
  std::string device;
};

class input_manager;
using input_manager_ptr = std::shared_ptr<input_manager>;

/**
 * @brief Per-session singleton that resolves device input into named
 * actions and fans out their resolved-state changes as events
 * (spec/12_input/DESIGN.md).
 *
 * Registered as `"__GenieInputManager"` in the `"genie"` bison namespace.
 * One instance is created per session (mirrors `asset_manager`/
 * `scene_manager`/`event_manager`/`editor_manager`/`audio_manager`/
 * `physics_manager`) and reachable as `genie::context::input_manager`.
 * Takes the session's `event_manager` and sandboxed `resource_dir` as
 * constructor dependencies (mirroring `audio_manager::instantiate(assets,
 * resource_dir)`'s shape) -- `load_action_maps()` resolves config file
 * paths against `resource_dir`, and resolved action-state changes are
 * published through `event_manager`.
 *
 * **Any number of action maps may be loaded, and any subset enabled at
 * once** (e.g. a "Player" map and a "Menu" map both enabled). Nothing here
 * enforces exclusivity or even action-name uniqueness across maps -- a
 * polling query (`action_pressed()` etc.) for a name present in more than
 * one enabled map resolves to whichever enabled map is visited first, an
 * accepted v1 ambiguity. The same device control may drive bindings in
 * many different actions, in the same map or different ones.
 *
 * **Pimpl.** No SDL type is ever named in this header -- `impl` is an
 * opaque, forward-declared struct defined only in `input_manager.cpp`, the
 * sole translation unit that includes SDL3's keyboard/mouse/gamepad
 * headers. SDL is already a `genie_server` dependency (transitively via
 * `wish_server`, and directly under `sdl3_gpu_renderer`); this is about
 * keeping it out of every other translation unit's include graph, the
 * same reason `audio_manager`/`physics_manager` hide miniaudio/Box2D.
 *
 * **Sampling, not event forwarding.** Raw device state is read each
 * `tick()` via SDL3's global-query APIs (`SDL_GetKeyboardState()`,
 * `SDL_GetMouseState()`, `SDL_GetGamepad*()`), not by receiving forwarded
 * `SDL_Event`s -- this needs no renderer-level plumbing change, since the
 * active renderer's own `poll_events()` already calls `SDL_PollEvent()`
 * once per frame, which pumps the queue these query functions read from.
 * Up to `input_controls::kMaxGamepads` gamepads are sampled, each with a
 * number it keeps while it is plugged in.
 *
 * **Players.** Until a player is added, every device presses the same
 * actions. `add_player()` and `allow_joining()` give a device to a player:
 * its bindings then resolve apart, and the events say `player`. Queries
 * without a player always answer for all devices together
 * (spec/12_input/DESIGN.md, "Players").
 *
 * **Session-global, not per-scene.** Unlike `physics_manager::tick(scene&)`/
 * `audio_manager::tick(scene&)`, `tick()` here takes no `scene&` -- device
 * input isn't scoped to any one scene. It is still called once per
 * `Viewport` render (the only per-frame hook genie has today, the same
 * "no separate game tick" limitation physics/audio already accept), and
 * **before** `physics_manager::tick()` so a script reacting to input this
 * frame can still influence this frame's physics step.
 *
 * **Idempotent across multiple same-frame `tick()` calls.** Resolution
 * diffs freshly-sampled device state against the *previous `tick()`
 * call's* resolved action state, not a frame-boundary snapshot -- so a
 * second `tick()` call in the same frame (no `SDL_PollEvent()` ran between
 * them, so the sampled state is unchanged) naturally resolves to "nothing
 * changed" and emits nothing.
 *
 * **Touch, gesture and accelerometer** are sampled from SDL3's own
 * touch/sensor global-query APIs, on desktop and in the browser build
 * (spec/20_webassembly/DESIGN.md) alike, into the `touch0`.."touch3"
 * bindable controls, the `accel_x`/`accel_y`/`accel_z` controls and the
 * gesture recognizer (`input_gesture_recognizer.hpp`).
 */
class input_manager : public bison::dynamic {
 public:
  /// @brief Construct a new instance (RMI methods are registered once on
  ///        the prototype by `register_input_manager()`, not here).
  static input_manager_ptr instantiate(event_manager_ptr events, std::filesystem::path resource_dir);

  /// @brief Construct from a bison base object, the session's event
  ///        manager, and its sandboxed resource directory.
  input_manager(bison::dynamic&& base, event_manager_ptr events, std::filesystem::path resource_dir);

  ~input_manager();

  input_manager(const input_manager&) = delete;
  input_manager& operator=(const input_manager&) = delete;

  /**
   * @brief Resolve @p path against `resource_dir`, read it as a baked
   *        `.inputmap` (written by the `input_map` toolchain from a JSON or
   *        YAML source, spec/40_binary_baked_assets), and
   *        `add_action_map()` every map.
   * @param path  Resource-relative path, sandboxed like `asset_manager::load()`.
   * @return The names of the maps that were loaded, in file order.
   * @throws std::runtime_error if @p path escapes the sandbox, can't be
   *         read, or is not a current baked input map ("rebuild the
   *         assets").
   */
  std::vector<std::string> load_action_maps(const std::string& path);

  /// @brief Register @p map directly (bypassing file loading), replacing
  ///        any existing map with the same `"name"`. Newly added maps
  ///        start disabled; an existing map's enabled/disabled state is
  ///        unaffected by being replaced.
  void add_action_map(bison::dynamic_ptr map);

  /// @brief Start resolving @p name's actions on every `tick()`/
  ///        `debug_tick()`. A no-op if @p name is unknown or already
  ///        enabled. Several maps may be enabled at once.
  void enable_action_map(const std::string& name);

  /// @brief Stop resolving @p name's actions. Held-button actions do not
  ///        synthesize a release event -- re-enabling the map while the
  ///        control is still held reports a fresh "started" phase on the
  ///        next tick (see `input_manager.cpp`'s resolution algorithm).
  void disable_action_map(const std::string& name);

  /// @brief Whether @p name is currently enabled. `false` if @p name is
  ///        unknown.
  bool is_action_map_enabled(const std::string& name) const;

  /**
   * @brief Give @p device to a new player, with the lowest free number.
   *        `player_joined` is published on the next tick.
   *
   * From then on what the device presses belongs to that player: events
   * carry its number, and no longer come from "no player" (0). A control
   * held right now starts nothing for the new player. The device of a player
   * may be unplugged; it reads as released until it is back.
   * @param device  `"gamepad1"` to `"gamepad8"`, `"keyboard"` (with the mouse),
   *                `"keyboard/<scheme>"` (only the bindings with that
   *                `"scheme"`) or `"touch"`.
   * @return The player's number, from 1 (the present one if the device has a
   *         player already); 0 when there is no room, or when the whole
   *         keyboard is asked for while a part of it has a player, or the
   *         other way round.
   * @throws std::runtime_error if there is no such device name.
   */
  int add_player(const std::string& device);

  /// @brief Take player @p player out; its device belongs to no player
  ///        again. `player_left` is published on the next tick. Nothing
  ///        happens if there is no such player.
  void remove_player(int player);

  /// @brief Take every player out and stop joining, without events: a game
  ///        starts like that, and the editor does it on Stop.
  void clear_players();

  /// @brief The players, by number.
  std::vector<input_player> players() const;

  /// @brief The device of @p player, empty if there is no such player.
  std::string player_device(int player) const;

  /// @brief True while a player has the device `touch`. Its touch controls
  ///        then stay, whatever device another player uses.
  bool touch_has_player() const;

  /**
   * @brief From now on, a device without a player that presses @p action (a
   *        button action of an enabled map, `"<map>/<action>"` or its bare
   *        name) gets one, as `add_player()` does, until there are
   *        @p max_players. The press itself only joins.
   */
  void allow_joining(const std::string& action, int max_players = input_controls::kMaxGamepads);

  /// @brief Stop `allow_joining()`. The players stay.
  void stop_joining();

  /// @brief Is gamepad number @p gamepad (from 1) plugged in, as of the last
  ///        tick? `gamepad_connected` and `gamepad_disconnected` are
  ///        published when this changes.
  bool gamepad_connected(int gamepad) const;

  /// @brief Resolved pressed state of a `"button"_key` action, as of the
  ///        most recent `tick()`/`debug_tick()` call -- read directly
  ///        rather than via a subscribed event. `false` if @p action_name
  ///        is not found in any currently enabled map.
  /// @param player  Of this player's device only; 0: of any device.
  bool action_pressed(const std::string& action_name, int player = 0) const;

  /// @brief Resolved value of an `"axis1d"_key` action, as of the most
  ///        recent `tick()`/`debug_tick()` call. `0.0f` if @p action_name
  ///        is not found in any currently enabled map.
  /// @param player  As for action_pressed().
  float action_value(const std::string& action_name, int player = 0) const;

  /// @brief Resolved value of an `"axis2d"_key` action, as of the most
  ///        recent `tick()`/`debug_tick()` call. `{0,0}` if @p action_name
  ///        is not found in any currently enabled map.
  /// @param player  As for action_pressed().
  vec2 action_value2d(const std::string& action_name, int player = 0) const;

  /**
   * @brief Sample raw device state (keyboard/mouse/gamepad, via SDL3's
   *        global-query APIs), resolve every enabled map's every action,
   *        and publish + dispatch an event to each channel of every action
   *        whose resolved state changed since the last `tick()`/
   *        `debug_tick()` call -- see the class doc comment.
   */
  void tick();

  /**
   * @brief While @p active, the keyboard keys that type or edit text
   *        (letters, digits, space, Enter, Backspace, arrows) read as
   *        released by every action, so typing "w" in a UI text field does
   *        not walk (spec/44_game_ui/DESIGN.md section 6.10). Escape, Tab,
   *        function keys, modifiers, mouse and gamepad are unaffected.
   */
  void set_text_input_active(bool active);
  bool text_input_active() const;

  /**
   * @brief While @p captured, every keyboard key, mouse button, gamepad
   *        button/axis and touch reads as released/neutral (the mouse
   *        position still tracks), so the game sees no input. Held actions
   *        end on the next tick like a normal release. The player's debug
   *        overlay uses this to own the input while it is open.
   */
  void set_captured(bool captured);
  bool captured() const;

  /// @brief The device family whose control was last pressed (a gamepad
  ///        stick pushed past half counts; touches count as touch).
  ///        Starts as `keyboard_mouse`.
  input_device last_device() const;

  /// @brief The glyph family of the first connected gamepad: `"xbox"`,
  ///        `"playstation"`, `"nintendo"` or `"generic"` (the default).
  std::string gamepad_family() const;

  /**
   * @brief The keyboard, mouse and gamepad controls bound to an action.
   * @param path  `"<map>/<action>"` (any loaded map), or a bare action
   *              name (searched in the enabled maps).
   * @return In binding order; empty when the action is unknown.
   */
  std::vector<input_control_ref> action_controls(const std::string& path) const;

  /// @brief Every action of every loaded map, by map and name.
  std::vector<input_action_info> list_actions() const;

  /**
   * @brief Overlay @p injector's keys, buttons and pointer on the sampled
   *        devices, and its actions on what the bindings resolve to, from the
   *        next tick on. Injected actions pass over deadzones and
   *        set_text_input_active(), but not set_captured().
   */
  void set_injector(std::shared_ptr<const input_injector> injector);

  /**
   * @brief On-screen sticks and buttons (docs/platforms.md): the fingers on
   *        them are not touches, gestures or the mouse for the bindings; what
   *        they hold is added to their actions. Null: none.
   */
  void set_touch_overlay(std::shared_ptr<touch_overlay> overlay);
  const std::shared_ptr<touch_overlay>& get_touch_overlay() const;
  /// @brief The overlay, made without controls of its own if there is none:
  ///        for the touch controls of the game's UI.
  touch_overlay& require_touch_overlay();

  /// @brief Whether the game wants its touch controls shown (scripts hide them
  ///        in menus and cutscenes). True at first.
  void set_touch_controls_visible(bool visible);
  bool touch_controls_visible() const;

  /// @brief Does an enabled map hold @p path, `"<map>/<action>"` or a bare
  ///        action name?
  bool has_enabled_action(const std::string& path) const;

  /// @brief Test-only: set gamepad_family() without a gamepad.
  void debug_set_gamepad_family(const std::string& family);

  /// @brief Test-only: set @p control's digital (key/button) state without
  ///        touching real SDL state. @p control is the same name a
  ///        binding's own `"control"` field uses (e.g. `"w"_key`,
  ///        `"mouse_left"_key`, `"button_south"_key`) -- control names are
  ///        unique across every device family, so no device qualifier is
  ///        needed here.
  void debug_set_key_down(bison::key_t control, bool down);

  /// @brief Test-only: put gamepad @p gamepad (from 1)'s button or axis
  ///        @p control at @p value, and plug it in. The two functions around
  ///        this one reach the first gamepad.
  void debug_set_gamepad(int gamepad, const std::string& control, float value);

  /// @brief Test-only: plug gamepad @p gamepad (from 1) in or out.
  void debug_connect_gamepad(int gamepad, bool connected);

  /// @brief Test-only: set @p control's analog state (a gamepad axis, or
  ///        mouse position) without touching real SDL state.
  void debug_set_axis_value(bison::key_t control, float value);

  /**
   * @brief Test-only: replace the full set of active touch points (for
   *        gesture recognition and the `touch0`.."touch3" bindable
   *        controls) without touching real SDL state
   *        -- a snapshot, not an incremental event, so a test
   *        calls this once per `debug_tick()` with the complete set of
   *        fingers currently "down".
   */
  void debug_inject_touch_points(const std::vector<touch_point>& touches);

  /**
   * @brief Test-only: advances `debug_tick()`'s fake clock by @p delta,
   *        used for tap/long_press/swipe's elapsed-time thresholds.
   *
   * `debug_tick()` never reads the real `std::chrono::steady_clock` --
   * only this fake clock, which starts at its own epoch and only moves
   * when this is called -- so gesture tests stay fully deterministic (no
   * real-wall-clock flakiness), per this repo's testing-style rules.
   */
  void debug_advance_time(std::chrono::milliseconds delta);

  /**
   * @brief Test-only: resolve + emit exactly like `tick()`, but against
   *        only the state injected via `debug_set_key_down()`/
   *        `debug_set_axis_value()`/`debug_inject_touch_points()` and the
   *        fake clock advanced via `debug_advance_time()` -- never touches
   *        SDL. Mirrors `physics_manager::debug_step()`'s "bypass the real
   *        driver" precedent.
   */
  void debug_tick();

 private:
  event_manager_ptr events_;
  std::filesystem::path resource_dir_;

  struct impl;
  std::unique_ptr<impl> impl_;

  /// @brief Shared tail of `tick()`/`debug_tick()`: resolve every enabled
  ///        map's every action against `impl_`'s current sampled state
  ///        (re-sampling from real SDL first iff @p use_real_sdl), then
  ///        emit + dispatch changed actions.
  void resolve_and_emit(bool use_real_sdl);
};

/**
 * @brief Register `"__GenieInputManager"` in the `"genie"` bison namespace.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_input_manager();

} // namespace bdg::genie
