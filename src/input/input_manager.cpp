// MIT License © 2026 Binary Dice Games
/// @file input_manager.cpp
/// @brief Registers and implements the per-session input resolution engine.
//
// The sole translation unit that includes <SDL3/SDL.h> for keyboard/mouse/
// gamepad state -- see input_manager.hpp's pimpl note.
#include <SDL3/SDL.h>
#include "src/scripting/script_attributes.hpp"
#include "src/packaging/vfs.hpp"

#include "src/input/input_manager.hpp"

#include "src/input/touch_overlay.hpp"
#include "src/scene/ref_param.hpp"

#include "src/input/input_config.hpp"
#include "src/input/input_controls.hpp"

#include <context/file_service.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cctype>
#include <chrono>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

// A resolved action's state changes by less than this are treated as "no
// change" and don't emit an event -- keeps analog-stick jitter from
// spamming an event every tick(). Applied to the resolved scalar
// (Axis1D) or the resolved vector's squared length delta (Axis2D).
constexpr float kAxisChangeEpsilon = 1e-3f;

/// Added to the number of an injected finger, so that it is no real one's id.
constexpr uint64_t kInjectedFinger = uint64_t{1} << 62;

const std::unordered_map<std::string, SDL_Scancode>& keyboard_scancode_table() {
  static const std::unordered_map<std::string, SDL_Scancode> table = {
      {"a", SDL_SCANCODE_A}, {"b", SDL_SCANCODE_B}, {"c", SDL_SCANCODE_C}, {"d", SDL_SCANCODE_D},
      {"e", SDL_SCANCODE_E}, {"f", SDL_SCANCODE_F}, {"g", SDL_SCANCODE_G}, {"h", SDL_SCANCODE_H},
      {"i", SDL_SCANCODE_I}, {"j", SDL_SCANCODE_J}, {"k", SDL_SCANCODE_K}, {"l", SDL_SCANCODE_L},
      {"m", SDL_SCANCODE_M}, {"n", SDL_SCANCODE_N}, {"o", SDL_SCANCODE_O}, {"p", SDL_SCANCODE_P},
      {"q", SDL_SCANCODE_Q}, {"r", SDL_SCANCODE_R}, {"s", SDL_SCANCODE_S}, {"t", SDL_SCANCODE_T},
      {"u", SDL_SCANCODE_U}, {"v", SDL_SCANCODE_V}, {"w", SDL_SCANCODE_W}, {"x", SDL_SCANCODE_X},
      {"y", SDL_SCANCODE_Y}, {"z", SDL_SCANCODE_Z},
      {"0", SDL_SCANCODE_0}, {"1", SDL_SCANCODE_1}, {"2", SDL_SCANCODE_2}, {"3", SDL_SCANCODE_3},
      {"4", SDL_SCANCODE_4}, {"5", SDL_SCANCODE_5}, {"6", SDL_SCANCODE_6}, {"7", SDL_SCANCODE_7},
      {"8", SDL_SCANCODE_8}, {"9", SDL_SCANCODE_9},
      {"f1", SDL_SCANCODE_F1}, {"f2", SDL_SCANCODE_F2}, {"f3", SDL_SCANCODE_F3}, {"f4", SDL_SCANCODE_F4},
      {"f5", SDL_SCANCODE_F5}, {"f6", SDL_SCANCODE_F6}, {"f7", SDL_SCANCODE_F7}, {"f8", SDL_SCANCODE_F8},
      {"f9", SDL_SCANCODE_F9}, {"f10", SDL_SCANCODE_F10}, {"f11", SDL_SCANCODE_F11}, {"f12", SDL_SCANCODE_F12},
      {"space", SDL_SCANCODE_SPACE}, {"enter", SDL_SCANCODE_RETURN}, {"escape", SDL_SCANCODE_ESCAPE},
      {"tab", SDL_SCANCODE_TAB}, {"backspace", SDL_SCANCODE_BACKSPACE},
      {"up", SDL_SCANCODE_UP}, {"down", SDL_SCANCODE_DOWN}, {"left", SDL_SCANCODE_LEFT},
      {"right", SDL_SCANCODE_RIGHT},
      {"left_shift", SDL_SCANCODE_LSHIFT}, {"right_shift", SDL_SCANCODE_RSHIFT},
      {"left_ctrl", SDL_SCANCODE_LCTRL}, {"right_ctrl", SDL_SCANCODE_RCTRL},
      {"left_alt", SDL_SCANCODE_LALT}, {"right_alt", SDL_SCANCODE_RALT}};
  return table;
}

const std::unordered_map<std::string, SDL_GamepadButton>& gamepad_button_table() {
  static const std::unordered_map<std::string, SDL_GamepadButton> table = {
      {"button_south", SDL_GAMEPAD_BUTTON_SOUTH}, {"button_east", SDL_GAMEPAD_BUTTON_EAST},
      {"button_west", SDL_GAMEPAD_BUTTON_WEST}, {"button_north", SDL_GAMEPAD_BUTTON_NORTH},
      {"button_start", SDL_GAMEPAD_BUTTON_START}, {"button_back", SDL_GAMEPAD_BUTTON_BACK},
      {"dpad_up", SDL_GAMEPAD_BUTTON_DPAD_UP}, {"dpad_down", SDL_GAMEPAD_BUTTON_DPAD_DOWN},
      {"dpad_left", SDL_GAMEPAD_BUTTON_DPAD_LEFT}, {"dpad_right", SDL_GAMEPAD_BUTTON_DPAD_RIGHT},
      {"left_shoulder", SDL_GAMEPAD_BUTTON_LEFT_SHOULDER},
      {"right_shoulder", SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER},
      {"left_stick_button", SDL_GAMEPAD_BUTTON_LEFT_STICK},
      {"right_stick_button", SDL_GAMEPAD_BUTTON_RIGHT_STICK}};
  return table;
}

const std::unordered_map<std::string, SDL_GamepadAxis>& gamepad_axis_table() {
  static const std::unordered_map<std::string, SDL_GamepadAxis> table = {
      {"left_stick_x", SDL_GAMEPAD_AXIS_LEFTX}, {"left_stick_y", SDL_GAMEPAD_AXIS_LEFTY},
      {"right_stick_x", SDL_GAMEPAD_AXIS_RIGHTX}, {"right_stick_y", SDL_GAMEPAD_AXIS_RIGHTY},
      {"left_trigger", SDL_GAMEPAD_AXIS_LEFT_TRIGGER}, {"right_trigger", SDL_GAMEPAD_AXIS_RIGHT_TRIGGER}};
  return table;
}

// A "gesture"-kind action's single binding's "control" field names one of
// input_controls.hpp's fixed gesture types -- resolved back to a plain
// string here (not a general key_t -> string reverse lookup, which bison
// doesn't provide) the same way resolve_action() already compares kind/
// axis_role key_t values against literal "..."_key constants throughout
// this file. Returns an empty string for anything else.
std::string gesture_type_name(key_t control) {
  if (control.id == "tap"_key.id)
    return "tap";
  if (control.id == "long_press"_key.id)
    return "long_press";
  if (control.id == "pan"_key.id)
    return "pan";
  if (control.id == "swipe"_key.id)
    return "swipe";
  if (control.id == "pinch"_key.id)
    return "pinch";
  if (control.id == "rotate"_key.id)
    return "rotate";
  return {};
}

/// Keyboard keys a focused text field consumes (DESIGN 6.10 of
/// spec/44_game_ui): letters, digits, space and the editing keys. Escape,
/// Tab, function keys and modifiers keep working.
bool is_text_key(key_t control) {
  static const std::unordered_set<std::uint32_t> keys = [] {
    std::unordered_set<std::uint32_t> out;
    for (const char* name : {"space", "enter", "backspace", "up", "down", "left", "right"})
      out.insert(key_t{name}.id);
    for (char c = 'a'; c <= 'z'; ++c)
      out.insert(key_t{std::string(1, c)}.id);
    for (char c = '0'; c <= '9'; ++c)
      out.insert(key_t{std::string(1, c)}.id);
    return out;
  }();
  return keys.count(control.id) != 0;
}

/// The device family a control name belongs to (none for unknown names).
std::optional<input_device> device_of(key_t control) {
  static const auto table = [] {
    std::unordered_map<std::uint32_t, input_device> out;
    for (const auto& [name, code] : keyboard_scancode_table())
      out[key_t{name}.id] = input_device::keyboard_mouse;
    for (const char* name : {"mouse_left", "mouse_right", "mouse_middle"})
      out[key_t{name}.id] = input_device::keyboard_mouse;
    for (const auto& [name, code] : gamepad_button_table())
      out[key_t{name}.id] = input_device::gamepad;
    for (const auto& [name, code] : gamepad_axis_table())
      out[key_t{name}.id] = input_device::gamepad;
    for (int i = 0; i < input_controls::kMaxTouchSlots; ++i)
      out[key_t{"touch" + std::to_string(i) + "_down"}.id] = input_device::touch;
    return out;
  }();
  auto it = table.find(control.id);
  return it == table.end() ? std::nullopt : std::optional<input_device>{it->second};
}

/// A device a player can have (input_manager::add_player()).
struct player_device_id {
  input_device family = input_device::keyboard_mouse;
  int gamepad = 0;    ///< From 0.
  std::string scheme; ///< Of the keyboard: only its bindings. Empty: all.
};

std::string gamepad_name(int index) {
  return "gamepad" + std::to_string(index + 1);
}

std::optional<player_device_id> parse_player_device(const std::string& name) {
  constexpr std::string_view keyboard = "keyboard";
  if (name == keyboard)
    return player_device_id{};
  if (name.size() > keyboard.size() + 1 && name.compare(0, keyboard.size(), keyboard) == 0 &&
      name[keyboard.size()] == '/')
    return player_device_id{input_device::keyboard_mouse, 0, name.substr(keyboard.size() + 1)};
  if (name == "touch")
    return player_device_id{input_device::touch, 0, {}};
  for (int i = 0; i < input_controls::kMaxGamepads; ++i)
    if (name == gamepad_name(i))
      return player_device_id{input_device::gamepad, i, {}};
  return std::nullopt;
}

/// The family of the device a player needs to use @p control: the sensors and
/// gestures of a phone go with its touch screen.
input_device player_family_of(key_t control) {
  if (const auto device = device_of(control))
    return *device;
  return control == key_t{"mouse_x"} || control == key_t{"mouse_y"} ? input_device::keyboard_mouse
                                                                    : input_device::touch;
}

std::string gamepad_family_of(SDL_Gamepad* gp) {
  switch (SDL_GetGamepadType(gp)) {
  case SDL_GAMEPAD_TYPE_XBOX360:
  case SDL_GAMEPAD_TYPE_XBOXONE:
    return "xbox";
  case SDL_GAMEPAD_TYPE_PS3:
  case SDL_GAMEPAD_TYPE_PS4:
  case SDL_GAMEPAD_TYPE_PS5:
    return "playstation";
  case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
  case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
  case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
  case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
    return "nintendo";
  default:
    return "generic";
  }
}

/// The name of a keyboard, mouse or gamepad control (empty if unknown).
std::string control_name_of(key_t control) {
  static const auto table = [] {
    std::unordered_map<std::uint32_t, std::string> out;
    for (const auto& [name, code] : keyboard_scancode_table())
      out[key_t{name}.id] = name;
    for (const char* name : {"mouse_left", "mouse_right", "mouse_middle"})
      out[key_t{name}.id] = name;
    for (const auto& [name, code] : gamepad_button_table())
      out[key_t{name}.id] = name;
    for (const auto& [name, code] : gamepad_axis_table())
      out[key_t{name}.id] = name;
    return out;
  }();
  auto it = table.find(control.id);
  return it == table.end() ? std::string{} : it->second;
}

} // namespace

// ── impl ─────────────────────────────────────────────────────────────────

struct input_manager::impl {
  std::unordered_map<std::string, input_action_map_ptr> maps;
  std::unordered_set<std::string> enabled_maps;

  // Unified control-name -> sampled-value maps. A control name lives in
  // exactly one of the two (input_controls.hpp's tables are disjoint by
  // device), so both real sampling and debug_set_*() write into these
  // without needing a device qualifier.
  std::unordered_map<key_t, bool, key_t, key_t> digital;
  std::unordered_map<key_t, float, key_t, key_t> analog;

  struct resolved_state {
    bool pressed = false;
    float value = 0.0f;
    float value_x = 0.0f;
    float value_y = 0.0f;

    // "gesture" kind only (see resolve_action()'s "gesture" branch and
    // resolve_and_emit()'s emission block) -- gesture_changed drives the
    // emit-on-change decision directly (not a value diff, since a repeated
    // identical gesture, e.g. two taps at the same spot, must still emit;
    // see gesture_result::changed's doc comment).
    bool gesture_changed = false;
    key_t gesture_control{};
    key_t gesture_phase{};
    float gesture_x = 0.0f, gesture_y = 0.0f;
    float gesture_delta_x = 0.0f, gesture_delta_y = 0.0f;
    float gesture_value_x = 0.0f, gesture_value_y = 0.0f;
    key_t gesture_direction{};
    float gesture_speed = 0.0f;
    float gesture_scale = 1.0f, gesture_delta_scale = 0.0f;
    float gesture_rotation = 0.0f, gesture_delta_rotation = 0.0f;
  };
  // Keyed by "<map_name>/<action_name>" -- an action's resolved state as
  // of the most recent tick()/debug_tick() call.
  using action_states = std::unordered_map<std::string, resolved_state>;
  action_states last_resolved; // of all devices together
  /// The state of @p action_name for @p player (0: of all devices).
  const resolved_state* find_action(const std::string& action_name, int player) const {
    const action_states* states = &last_resolved;
    if (player != kNoPlayer) {
      const auto it = players.find(player);
      if (it == players.end())
        return nullptr;
      states = &it->second.last;
    }
    for (const auto& map_name : enabled_maps)
      if (const auto it = states->find(map_name + "/" + action_name); it != states->end())
        return &it->second;
    return nullptr;
  }

  // What the events told so far: of the devices of no player (all of them
  // without players), and of each player's device. Diffed against on the next
  // call to decide whether to emit.
  action_states last_unowned;
  struct player_state {
    std::string device;
    player_device_id id;
    action_states last;
  };
  std::map<int, player_state> players; // by number, from 1

  // Who resolve_action() resolves for: a player's number, or one of these.
  static constexpr int kEveryone = -1;
  static constexpr int kNoPlayer = 0;

  // allow_joining(): what each device's join button read on the last tick.
  std::string join_action;
  int join_max = 0;
  bool join_primed = false;
  std::map<std::string, bool> join_held;

  // Player and gamepad events, published on the next tick: they can come from
  // a script's call.
  struct pending_event {
    key_t channel;
    int player = 0;
    std::string device;
  };
  std::vector<pending_event> pending;

  // Gamepads by number (from 0). `digital`/`analog` hold them all together.
  struct gamepad {
    SDL_JoystickID id = 0; ///< 0: no real one.
    SDL_Gamepad* handle = nullptr;
    bool debug = false;    ///< debug_connect_gamepad().
    bool connected = false;
    std::unordered_map<key_t, bool, key_t, key_t> digital;
    std::unordered_map<key_t, float, key_t, key_t> analog;
  };
  std::array<gamepad, input_controls::kMaxGamepads> gamepads;

  bool sdl_available = false;
  SDL_Sensor* accel_sensor = nullptr; // opened lazily once found; see sample_accelerometer().

  // touch0..touch3 slot assignment: slot index -> the OS/browser touch id
  // currently occupying it (nullopt = free). Stable across ticks so a
  // binding to e.g. "touch0_x" tracks one finger for its whole lifetime,
  // regardless of the real touch id's own value (an SDL_FingerID or a
  // browser Touch.identifier, neither of which is a small/stable number).
  std::array<std::optional<uint64_t>, input_controls::kMaxTouchSlots> touch_slot_ids;

  // The full set of active touch points as of the most recent apply_
  // touch_points() call (real SDL, or the debug-injected snapshot) -- gesture_recognizer's input, independent of the
  // touch0..touch3 slot assignment above (gestures don't care which
  // bindable slot a finger landed in).
  std::vector<touch_point> current_touches;

  gesture_recognizer gestures;

  // debug_tick()'s fake clock -- starts at the epoch and only moves via
  // debug_advance_time(), never reads the real steady_clock, so gesture
  // tests stay deterministic (see input_manager.hpp's debug_advance_time()
  // doc comment).
  std::chrono::steady_clock::time_point debug_clock{};

  impl() {
    // SDL_InitSubSystem is ref-counted and safe to call even if the active
    // renderer (or no renderer at all, e.g. a headless test) already
    // initialized these subsystems -- mirrors audio_manager's device-less
    // degradation rather than throwing when no real input hardware/display
    // is available (the precedent in spec/10_audio/DESIGN.md's "Library:
    // miniaudio" section). SDL_INIT_SENSOR is folded into the same combined
    // flag as SDL_INIT_GAMEPAD already was -- if it fails on some CI image
    // while events/gamepad would have succeeded alone, sdl_available degrades
    // everything to the safe no-op path together, the same risk already
    // accepted for gamepad.
    sdl_available = SDL_InitSubSystem(SDL_INIT_EVENTS | SDL_INIT_GAMEPAD | SDL_INIT_SENSOR);
  }

  ~impl() {
    for (const gamepad& pad : gamepads)
      if (pad.handle)
        SDL_CloseGamepad(pad.handle);
    if (accel_sensor)
      SDL_CloseSensor(accel_sensor);
    if (sdl_available)
      SDL_QuitSubSystem(SDL_INIT_EVENTS | SDL_INIT_GAMEPAD | SDL_INIT_SENSOR);
  }

  // set_text_input_active(): keyboard keys that produce or edit text are
  // read as released while a UI text field has focus.
  bool text_input_active = false;
  // set_captured(): all devices read as neutral (mouse position excepted).
  bool captured = false;
  input_device last_device = input_device::keyboard_mouse;
  std::string gamepad_family = "generic";
  // Digital state of the previous resolve (rising edges pick last_device).
  std::unordered_map<key_t, bool, key_t, key_t> prev_digital;

  // set_injector(): synthetic input, laid over the sampled devices.
  std::shared_ptr<const input_injector> injector;
  injected_state injected;

  // set_touch_overlay(): on-screen controls.
  std::shared_ptr<touch_overlay> overlay;
  bool touch_controls_visible = true;

  /// The overlay takes its fingers out of @p touches, and the mouse button
  /// SDL presses for one of them; the next finger is then the mouse.
  void take_overlay_touches(std::vector<touch_point>& touches) {
    if (!overlay)
      return;
    overlay->update(touches, touch_controls_visible && !captured);
    if (overlay->any_held())
      last_device = input_device::touch;
    if (overlay->owns_pointer())
      digital[key_t{"mouse_left"}] = false;
    if (const auto& finger = overlay->pointer()) { // another one is the mouse
      digital[key_t{"mouse_left"}] = finger->down;
      analog[key_t{"mouse_x"}] = finger->at.x;
      analog[key_t{"mouse_y"}] = finger->at.y;
    }
  }

  /// Adds what the on-screen controls hold to what the bindings resolved to.
  void add_overlay_action(
      const std::string& map, const std::string& name, key_t kind, int who, resolved_state& out) const {
    if (!overlay || captured || (who != kEveryone && owner_of(input_device::touch) != who))
      return;
    const std::optional<touch_action> held = overlay->action(map, name);
    if (!held)
      return;
    if (kind.id == "button"_key.id) {
      out.pressed = out.pressed || held->pressed;
    } else if (kind.id == "axis1d"_key.id) {
      out.value = std::clamp(out.value + held->x, -1.0f, 1.0f);
    } else if (kind.id == "axis2d"_key.id) {
      out.value_x = std::clamp(out.value_x + held->x, -1.0f, 1.0f);
      out.value_y = std::clamp(out.value_y + held->y, -1.0f, 1.0f);
    }
  }

  void overlay_injected_devices(bool resampled) {
    if (!injector)
      return;
    if (!resampled) // nothing else lets go of what the last tick held
      for (const auto& [name, value] : injected.controls)
        set_control(name, 0.0f);
    injected = injector->state();
    for (const auto& [name, value] : injected.controls)
      set_control(name, value);
    if (injected.mouse && resampled) {
      int w = 0, h = 0;
      if (SDL_Window* window = any_window(); window && SDL_GetWindowSize(window, &w, &h)) {
        analog[key_t{"mouse_x"}] = (*injected.mouse)[0] * static_cast<float>(w);
        analog[key_t{"mouse_y"}] = (*injected.mouse)[1] * static_cast<float>(h);
      }
    }
  }

  void set_control(const std::string& name, float value) {
    if (const auto [number, control] = parse_injected_control(name);
        device_of(key_t{control}) == input_device::gamepad)
      set_gamepad(number - 1, key_t{control}, value);
    else
      digital[key_t{name}] = value != 0.0f;
  }

  static bool is_gamepad_axis(key_t control) {
    for (const auto& [name, axis] : gamepad_axis_table())
      if (key_t{name} == control)
        return true;
    return false;
  }

  void set_gamepad(int index, key_t control, float value) {
    if (index < 0 || index >= input_controls::kMaxGamepads)
      return;
    gamepad& pad = gamepads[static_cast<size_t>(index)];
    if (is_gamepad_axis(control))
      pad.analog[control] = value;
    else
      pad.digital[control] = value != 0.0f;
    merge_gamepads(control);
  }

  /// Puts @p control of all gamepads together: a button any of them presses,
  /// the axis pushed furthest.
  void merge_gamepads(key_t control) {
    if (is_gamepad_axis(control)) {
      float furthest = 0.0f;
      for (const gamepad& pad : gamepads)
        if (const auto it = pad.analog.find(control);
            it != pad.analog.end() && std::fabs(it->second) > std::fabs(furthest))
          furthest = it->second;
      analog[control] = furthest;
    } else {
      digital[control] = std::any_of(gamepads.begin(), gamepads.end(), [&](const gamepad& pad) {
        const auto it = pad.digital.find(control);
        return it != pad.digital.end() && it->second;
      });
    }
  }

  /// The player whose device @p family is (@p index: of a gamepad, @p scheme:
  /// of a keyboard binding), or kNoPlayer.
  int owner_of(input_device family, int index = 0, const std::string& scheme = {}) const {
    for (const auto& [number, p] : players) {
      if (p.id.family != family)
        continue;
      if (family == input_device::gamepad ? p.id.gamepad == index : p.id.scheme.empty() || p.id.scheme == scheme)
        return number;
    }
    return kNoPlayer;
  }

  static SDL_Window* any_window() {
    int count = 0;
    SDL_Window** windows = SDL_GetWindows(&count);
    SDL_Window* first = windows && count > 0 ? windows[0] : nullptr;
    SDL_free(windows);
    return first;
  }

  // An injected action's value replaces what its bindings resolved to.
  void overlay_injected_action(const std::string& action, key_t kind, int who, resolved_state& out) const {
    if (!injector || captured)
      return;
    std::string path = injected_action_name(action, std::max(who, kNoPlayer));
    if (who == kEveryone && injected.actions.count(path) == 0 && injected.gestures.count(path) == 0)
      for (const auto& [number, p] : players)
        if (const std::string of = injected_action_name(action, number);
            injected.actions.count(of) != 0 || injected.gestures.count(of) != 0) {
          path = of;
          break;
        }
    if (kind.id == "gesture"_key.id) {
      const auto it = injected.gestures.find(path);
      if (it == injected.gestures.end())
        return;
      const injected_gesture& g = it->second;
      const auto value = [&](const char* name, float fallback) {
        const auto v = g.values.find(name);
        return v == g.values.end() ? fallback : v->second;
      };
      out.gesture_changed = true;
      out.gesture_phase = key_t{g.phase};
      if (!g.direction.empty())
        out.gesture_direction = key_t{g.direction};
      out.gesture_x = value("x", 0.0f);
      out.gesture_y = value("y", 0.0f);
      out.gesture_delta_x = value("delta_x", 0.0f);
      out.gesture_delta_y = value("delta_y", 0.0f);
      out.gesture_value_x = value("value_x", 0.0f);
      out.gesture_value_y = value("value_y", 0.0f);
      out.gesture_speed = value("speed", 0.0f);
      out.gesture_scale = value("scale", 1.0f);
      out.gesture_delta_scale = value("delta_scale", 0.0f);
      out.gesture_rotation = value("rotation", 0.0f);
      out.gesture_delta_rotation = value("delta_rotation", 0.0f);
      return;
    }
    const auto it = injected.actions.find(path);
    if (it == injected.actions.end())
      return;
    out.pressed = it->second.pressed;
    out.value = out.value_x = it->second.x;
    out.value_y = it->second.y;
  }

  bool suspended(key_t control) const {
    return text_input_active && is_text_key(control);
  }

  // Runs @p read with the digital and analog states binding @p b has for
  // @p who: all devices together, a gamepad of that player, or none.
  template <typename Read>
  void for_each_source(const input_binding& b, key_t control, int who, Read&& read) const {
    if (who == kEveryone) {
      read(digital, analog);
      return;
    }
    const input_device family = player_family_of(control);
    if (family == input_device::gamepad) {
      for (int i = 0; i < input_controls::kMaxGamepads; ++i)
        if (owner_of(family, i) == who)
          read(gamepads[static_cast<size_t>(i)].digital, gamepads[static_cast<size_t>(i)].analog);
    } else if (owner_of(family, 0, b.get_as<std::string>("scheme"_key, std::string{})) == who) {
      read(digital, analog);
    }
  }

  template <typename Digital, typename Analog>
  static bool is_down(const Digital& buttons, const Analog& axes, key_t control) {
    if (const auto it = buttons.find(control); it != buttons.end() && it->second)
      return true;
    const auto it = axes.find(control);
    return it != axes.end() && it->second >= 0.5f;
  }

  bool is_pressed(const input_binding& b, key_t control, int who) const {
    if (suspended(control))
      return false;
    bool any = false;
    for_each_source(
        b, control, who, [&](const auto& buttons, const auto& axes) { any |= is_down(buttons, axes, control); });
    return any;
  }

  // Combined digital(1/0)-or-analog contribution, scaled -- the building
  // block for Axis1D/Axis2D resolution (see resolve_action()). Of several
  // gamepads, the one pushed furthest.
  float sample_scaled(const input_binding& b, key_t control, float scale, int who) const {
    if (suspended(control))
      return 0.0f;
    float furthest = 0.0f;
    for_each_source(b, control, who, [&](const auto& buttons, const auto& axes) {
      float v = 0.0f;
      if (const auto it = buttons.find(control); it != buttons.end())
        v = it->second ? 1.0f : 0.0f;
      else if (const auto at = axes.find(control); at != axes.end())
        v = at->second;
      if (std::fabs(v) > std::fabs(furthest))
        furthest = v;
    });
    return furthest * scale;
  }

  // Re-samples digital/analog from real SDL state -- everything stays
  // all-false/all-zero if sdl_available is false (no video subsystem).
  void sample_real_sdl() {
    digital.clear();
    analog.clear();

    std::vector<touch_point> touches;
    if (sdl_available) {
      sample_keyboard_mouse_gamepad();
      sample_touch_from_sdl(touches);
      sample_accelerometer_from_sdl();
    }

    if (injector)
      for (const auto& [finger, at] : injector->state().fingers)
        touches.push_back(touch_point{kInjectedFinger + static_cast<uint64_t>(finger), at[0], at[1]});

    take_overlay_touches(touches);
    apply_touch_points(touches);
  }

  void sample_keyboard_mouse_gamepad() {
    int num_keys = 0;
    const bool* keys = SDL_GetKeyboardState(&num_keys);
    if (keys) {
      for (const auto& [name, scancode] : keyboard_scancode_table()) {
        if (static_cast<int>(scancode) < num_keys)
          digital[key_t{name}] = keys[scancode];
      }
    }

    float mx = 0.0f, my = 0.0f;
    SDL_MouseButtonFlags buttons = SDL_GetMouseState(&mx, &my);
    digital[key_t{"mouse_left"}] = (buttons & SDL_BUTTON_LMASK) != 0;
    digital[key_t{"mouse_right"}] = (buttons & SDL_BUTTON_RMASK) != 0;
    digital[key_t{"mouse_middle"}] = (buttons & SDL_BUTTON_MMASK) != 0;
    analog[key_t{"mouse_x"}] = mx;
    analog[key_t{"mouse_y"}] = my;

    update_gamepad_slots();
    bool first = true;
    for (gamepad& pad : gamepads) {
      pad.digital.clear();
      pad.analog.clear();
      if (!pad.handle)
        continue;
      if (std::exchange(first, false))
        gamepad_family = gamepad_family_of(pad.handle);
      for (const auto& [name, button] : gamepad_button_table())
        pad.digital[key_t{name}] = SDL_GetGamepadButton(pad.handle, button);
      for (const auto& [name, axis] : gamepad_axis_table())
        pad.analog[key_t{name}] = static_cast<float>(SDL_GetGamepadAxis(pad.handle, axis)) / 32767.0f;
    }
    for (const auto& [name, button] : gamepad_button_table())
      merge_gamepads(key_t{name});
    for (const auto& [name, axis] : gamepad_axis_table())
      merge_gamepads(key_t{name});
  }

  /// Closes the gamepads that were unplugged and opens new ones, each in the
  /// lowest free slot: one that is plugged in again gets its number back.
  void update_gamepad_slots() {
    int count = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&count);
    const std::vector<SDL_JoystickID> present(ids, ids ? ids + count : ids);
    SDL_free(ids);
    for (gamepad& pad : gamepads)
      if (pad.id != 0 && std::find(present.begin(), present.end(), pad.id) == present.end()) {
        SDL_CloseGamepad(pad.handle);
        pad.id = 0;
        pad.handle = nullptr;
      }
    for (const SDL_JoystickID id : present) {
      const auto has = [&](SDL_JoystickID wanted) {
        return std::find_if(gamepads.begin(), gamepads.end(), [&](const gamepad& pad) { return pad.id == wanted; });
      };
      if (has(id) != gamepads.end())
        continue;
      const auto free_slot = has(0);
      if (free_slot == gamepads.end())
        break;
      if ((free_slot->handle = SDL_OpenGamepad(id)))
        free_slot->id = id;
    }
  }

  // Appends every currently active finger (any touch device) to @p out, in
  // SDL3's own normalized [0, 1] SDL_Finger coordinate space -- a genuine
  // global query (SDL_GetTouchFingers(), fed by whatever poll_events()
  // already pumped this frame), same "sampling, not event forwarding"
  // principle as keyboard/mouse/gamepad above.
  void sample_touch_from_sdl(std::vector<touch_point>& out) {
    int device_count = 0;
    SDL_TouchID* devices = SDL_GetTouchDevices(&device_count);
    if (!devices)
      return;
    for (int d = 0; d < device_count; ++d) {
      int finger_count = 0;
      SDL_Finger** fingers = SDL_GetTouchFingers(devices[d], &finger_count);
      if (!fingers)
        continue;
      for (int f = 0; f < finger_count; ++f)
        out.push_back(touch_point{static_cast<uint64_t>(fingers[f]->id), fingers[f]->x, fingers[f]->y});
      SDL_free(fingers);
    }
    SDL_free(devices);
  }

  // Samples the first SDL_SENSOR_ACCEL device found into analog["accel_x"/
  // "accel_y"/"accel_z"] -- a global query (SDL_GetSensorData() reads the
  // sensor's latest cached sample, updated by the same event pump
  // poll_events() already drives), same principle as touch/keyboard/mouse/
  // gamepad. Opens the sensor once and keeps it open for the input_
  // manager's lifetime (mirrors open_gamepads' "open once, reuse" choice).
  void sample_accelerometer_from_sdl() {
    if (!accel_sensor) {
      int count = 0;
      SDL_SensorID* sensors = SDL_GetSensors(&count);
      if (sensors) {
        for (int i = 0; i < count; ++i) {
          if (SDL_GetSensorTypeForID(sensors[i]) == SDL_SENSOR_ACCEL) {
            accel_sensor = SDL_OpenSensor(sensors[i]);
            break;
          }
        }
        SDL_free(sensors);
      }
    }
    if (!accel_sensor)
      return;
    float data[3] = {0.0f, 0.0f, 0.0f};
    if (SDL_GetSensorData(accel_sensor, data, 3)) {
      analog[key_t{"accel_x"}] = data[0];
      analog[key_t{"accel_y"}] = data[1];
      analog[key_t{"accel_z"}] = data[2];
    }
  }

  // Shared tail for both the real-SDL and debug-injection paths:
  // assigns each touch in @p touches a stable touch0..touch3 slot (first-
  // seen-first-slot; a slot's id is released the tick its touch disappears
  // from @p touches), writes the resulting touchN_down/x/y controls, and
  // stashes @p touches itself for the gesture recognizer
  // (spec/12_input/DESIGN.md's "Multitouch, accelerometer, and gestures"
  // section) -- unfiltered by slot availability, since pinch/rotate only ever
  // need 2 fingers, comfortably under kMaxTouchSlots.
  void apply_touch_points(const std::vector<touch_point>& touches) {
    current_touches = touches;

    std::unordered_set<uint64_t> active_ids;
    for (const auto& t : touches)
      active_ids.insert(t.id);

    for (auto& slot : touch_slot_ids) {
      if (slot && active_ids.find(*slot) == active_ids.end())
        slot.reset();
    }

    for (const auto& t : touches) {
      bool already_assigned = std::any_of(
          touch_slot_ids.begin(), touch_slot_ids.end(), [&](const auto& slot) { return slot && *slot == t.id; });
      if (already_assigned)
        continue;
      for (auto& slot : touch_slot_ids) {
        if (!slot) {
          slot = t.id;
          break;
        }
      }
    }

    for (std::size_t i = 0; i < touch_slot_ids.size(); ++i) {
      std::string prefix = "touch" + std::to_string(i);
      const touch_point* tp = nullptr;
      if (touch_slot_ids[i]) {
        auto it = std::find_if(
            touches.begin(), touches.end(), [&](const touch_point& t) { return t.id == *touch_slot_ids[i]; });
        if (it != touches.end())
          tp = &*it;
      }
      digital[key_t{prefix + "_down"}] = tp != nullptr;
      analog[key_t{prefix + "_x"}] = tp ? tp->x : 0.0f;
      analog[key_t{prefix + "_y"}] = tp ? tp->y : 0.0f;
    }
  }

  /// Resolves @p action for @p who: kEveryone (all devices together),
  /// kNoPlayer (the devices no player has) or a player's number.
  resolved_state resolve_action(const input_action& action, int who) const {
    resolved_state out;
    key_t kind = action.get_as<key_t>("kind"_key, "button"_key);
    float deadzone = action.get_as<float>("deadzone"_key, 0.15f);

    if (kind.id == "button"_key.id) {
      bool any = false;
      action.for_each_binding([&](key_t, input_binding& b) {
        key_t control = b.get_as<key_t>("control"_key, key_t{0U});
        any |= is_pressed(b, control, who);
      });
      out.pressed = any;
      return out;
    }

    if (kind.id == "axis1d"_key.id) {
      float value = 0.0f;
      action.for_each_binding([&](key_t, input_binding& b) {
        key_t control = b.get_as<key_t>("control"_key, key_t{0U});
        key_t role = b.get_as<key_t>("axis_role"_key, "none"_key);
        float scale = b.get_as<float>("scale"_key, 1.0f);
        float raw = sample_scaled(b, control, scale, who);
        if (role.id == "negative"_key.id)
          value -= raw;
        else
          value += raw; // "positive" or "none"
      });
      value = std::clamp(value, -1.0f, 1.0f);
      if (std::fabs(value) < deadzone)
        value = 0.0f;
      out.value = value;
      return out;
    }

    if (kind.id == "gesture"_key.id) {
      // Exactly one binding is expected: device="gesture",
      // control=<gesture type> -- the first one found wins if more than
      // one is present (mirrors resolve_action()'s existing "first
      // binding wins" tolerance elsewhere, e.g. Button's "any" OR over
      // bindings has no real equivalent notion of ordering to violate
      // here since only one binding makes sense for a gesture action).
      if (who != kEveryone && owner_of(input_device::touch) != who)
        return out;
      key_t gesture_control{0U};
      action.for_each_binding([&](key_t, input_binding& b) {
        if (gesture_control.id == 0U)
          gesture_control = b.get_as<key_t>("control"_key, key_t{0U});
      });
      const gesture_result& g = gestures.state(gesture_type_name(gesture_control));
      out.gesture_changed = g.changed;
      out.gesture_control = gesture_control;
      out.gesture_phase = g.phase;
      out.gesture_x = g.x;
      out.gesture_y = g.y;
      out.gesture_delta_x = g.delta_x;
      out.gesture_delta_y = g.delta_y;
      out.gesture_value_x = g.value_x;
      out.gesture_value_y = g.value_y;
      out.gesture_direction = g.direction;
      out.gesture_speed = g.speed;
      out.gesture_scale = g.scale;
      out.gesture_delta_scale = g.delta_scale;
      out.gesture_rotation = g.rotation;
      out.gesture_delta_rotation = g.delta_rotation;
      return out;
    }

    // "axis2d"
    float x = 0.0f, y = 0.0f;
    action.for_each_binding([&](key_t, input_binding& b) {
      key_t control = b.get_as<key_t>("control"_key, key_t{0U});
      key_t role = b.get_as<key_t>("axis_role"_key, "none"_key);
      float scale = b.get_as<float>("scale"_key, 1.0f);
      float raw = sample_scaled(b, control, scale, who);
      if (role.id == "negative_x"_key.id)
        x -= raw;
      else if (role.id == "positive_x"_key.id || role.id == "x"_key.id)
        x += raw;
      else if (role.id == "negative_y"_key.id)
        y -= raw;
      else if (role.id == "positive_y"_key.id || role.id == "y"_key.id)
        y += raw;
    });
    x = std::clamp(x, -1.0f, 1.0f);
    y = std::clamp(y, -1.0f, 1.0f);
    // Deadzone applied to the composite vector's length (matches Unity's
    // 2D-composite deadzone behavior), not per-axis. No diagonal-magnitude
    // normalization in v1 -- a known limitation (spec/12_input/DESIGN.md's
    // "Known limitations" section): a diagonal WASD press resolves to (±1,±1),
    // length ~1.41, not a unit vector.
    if (std::sqrt(x * x + y * y) < deadzone)
      x = y = 0.0f;
    out.value_x = x;
    out.value_y = y;
    return out;
  }

  /// resolve_action() with what the on-screen controls and the injector add.
  resolved_state resolve_all(
      const input_action& action, const std::string& map, const std::string& name, int who) const {
    const key_t kind = action.get_as<key_t>("kind"_key, "button"_key);
    resolved_state out = resolve_action(action, who);
    add_overlay_action(map, name, kind, who, out);
    overlay_injected_action(map + "/" + name, kind, who, out);
    return out;
  }

  /// Runs @p fn(action, map name, action name) for the actions of enabled maps.
  template <typename Fn>
  void for_each_enabled_action(Fn&& fn) const {
    for (const auto& map_name : enabled_maps)
      if (const auto it = maps.find(map_name); it != maps.end())
        it->second->for_each_action([&](key_t, input_action& action) {
          if (const std::string name = action.get_as<std::string>("name"_key, std::string{}); !name.empty())
            fn(action, map_name, name);
        });
  }

  /// What is held now, as the state the next events are told against.
  void rebase(action_states& states, int who) const {
    for_each_enabled_action([&](const input_action& action, const std::string& map, const std::string& name) {
      states[map + "/" + name] = resolve_all(action, map, name, who);
    });
  }

  int add_player(const std::string& device, const player_device_id& id) {
    for (const auto& [number, p] : players) {
      if (p.device == device)
        return number;
      if (id.family == input_device::keyboard_mouse && p.id.family == id.family &&
          (id.scheme.empty() || p.id.scheme.empty()))
        return 0;
    }
    int number = 1;
    while (players.count(number) != 0)
      ++number;
    if (number > input_controls::kMaxGamepads)
      return 0;
    player_state& p = players[number];
    p.device = device;
    p.id = id;
    rebase(p.last, number);
    pending.push_back({"player_joined"_key, number, device});
    return number;
  }

  /// allow_joining(): a player for each device whose join button went down.
  void join_players() {
    if (join_action.empty())
      return;
    std::map<std::string, bool> held;
    for_each_enabled_action([&](const input_action& action, const std::string& map, const std::string& name) {
      if (name != join_action && map + "/" + name != join_action)
        return;
      action.for_each_binding([&](key_t, input_binding& b) {
        const key_t control = b.get_as<key_t>("control"_key, key_t{0U});
        const input_device family = player_family_of(control);
        if (suspended(control))
          return;
        if (family == input_device::gamepad) {
          for (int i = 0; i < input_controls::kMaxGamepads; ++i) {
            const gamepad& pad = gamepads[static_cast<size_t>(i)];
            held[gamepad_name(i)] |= is_down(pad.digital, pad.analog, control);
          }
          return;
        }
        const std::string scheme = b.get_as<std::string>("scheme"_key, std::string{});
        held[family == input_device::touch ? "touch" : scheme.empty() ? "keyboard" : "keyboard/" + scheme] |=
            is_down(digital, analog, control);
      });
      if (overlay && !captured)
        if (const auto touched = overlay->action(map, name))
          held["touch"] |= touched->pressed;
    });
    for (const auto& [device, down] : held) {
      const auto before = join_held.find(device);
      const bool was = before == join_held.end() ? !join_primed : before->second;
      if (!down || was || static_cast<int>(players.size()) >= join_max)
        continue;
      if (const auto id = parse_player_device(device); owner_of(id->family, id->gamepad, id->scheme) == kNoPlayer)
        add_player(device, *id);
    }
    join_held = std::move(held);
    join_primed = true;
  }

  /// Notes which gamepads came and went since the last tick.
  void update_gamepad_connections() {
    for (int i = 0; i < input_controls::kMaxGamepads; ++i) {
      gamepad& pad = gamepads[static_cast<size_t>(i)];
      const bool now = pad.id != 0 || pad.debug || injected.gamepads.count(i + 1) != 0;
      if (now == pad.connected)
        continue;
      pad.connected = now;
      pending.push_back({now ? "gamepad_connected"_key : "gamepad_disconnected"_key, owner_of(input_device::gamepad, i),
          gamepad_name(i)});
    }
  }

  /// Sends an event to each channel of @p action if @p resolved differs from
  /// @p prev, which it then replaces.
  void emit_change(event_manager* events, const input_action& action, const std::string& action_name, int player,
      const resolved_state& resolved, resolved_state& prev, channel_set& touched) const;
};

// ── construction ─────────────────────────────────────────────────────────

input_manager_ptr input_manager::instantiate(event_manager_ptr events, std::filesystem::path resource_dir) {
  return std::make_shared<input_manager>(
      dynamic::instantiate("genie"_key, "__GenieInputManager"_key), std::move(events), std::move(resource_dir));
}

input_manager::input_manager(dynamic&& base, event_manager_ptr events, std::filesystem::path resource_dir)
    : dynamic(std::move(base)),
      events_(std::move(events)),
      resource_dir_(std::move(resource_dir)),
      impl_(std::make_unique<impl>()) {}

input_manager::~input_manager() = default;

// ── action map lifecycle ────────────────────────────────────────────────

std::vector<std::string> input_manager::load_action_maps(const std::string& path) {
  auto resolved = wish::file_service::resolve_path(path, resource_dir_, /*allow_absolute=*/false);
  if (resolved.empty()) {
    if (path.empty())
      throw std::runtime_error("genie::input_manager: path must not be empty");
    throw std::runtime_error("genie::input_manager: path escapes the resource directory: " + path);
  }

  auto data = vfs::read_all(resolved);
  if (!data)
    throw std::runtime_error("genie::input_manager: failed to open file for reading: " + path);

  // A baked .inputmap (spec/40_binary_baked_assets); JSON/YAML are source
  // formats the input_map toolchain bakes.
  std::vector<input_action_map_ptr> parsed;
  try {
    parsed = load_baked_action_maps(reinterpret_cast<const uint8_t*>(data->data()), data->size());
  } catch (const std::exception& e) {
    throw std::runtime_error("genie::input_manager: " + path + ": " + e.what());
  }

  std::vector<std::string> names;
  names.reserve(parsed.size());
  for (auto& map : parsed) {
    std::string name = map->get_as<std::string>("name"_key, std::string{});
    names.push_back(name);
    add_action_map(std::move(map));
  }
  return names;
}

void input_manager::add_action_map(dynamic_ptr map) {
  if (!map)
    return;
  auto typed = std::dynamic_pointer_cast<input_action_map>(map);
  if (!typed)
    return;
  std::string name = typed->get_as<std::string>("name"_key, std::string{});
  if (name.empty())
    return;
  impl_->maps[name] = std::move(typed);
}

void input_manager::enable_action_map(const std::string& name) {
  if (impl_->maps.count(name) > 0)
    impl_->enabled_maps.insert(name);
}

void input_manager::disable_action_map(const std::string& name) {
  impl_->enabled_maps.erase(name);

  // Drop this map's resolved-state baseline so a control still held at
  // disable time reads as a fresh "started" (not "no change") if the map
  // is re-enabled later while still held -- see the header doc comment's
  // "held-button" note. Without this, resolve_and_emit()'s next resolution
  // for this map would diff against the pre-disable resolved_state (which
  // it never got a chance to update while disabled) and see no change.
  std::string prefix = name + "/";
  const auto drop = [&](impl::action_states& states) {
    std::erase_if(states, [&](const auto& s) { return s.first.compare(0, prefix.size(), prefix) == 0; });
  };
  drop(impl_->last_resolved);
  drop(impl_->last_unowned);
  for (auto& [number, p] : impl_->players)
    drop(p.last);
}

bool input_manager::is_action_map_enabled(const std::string& name) const {
  return impl_->enabled_maps.count(name) > 0;
}

// ── polling API ──────────────────────────────────────────────────────────

bool input_manager::action_pressed(const std::string& action_name, int player) const {
  const impl::resolved_state* state = impl_->find_action(action_name, player);
  return state && state->pressed;
}

float input_manager::action_value(const std::string& action_name, int player) const {
  const impl::resolved_state* state = impl_->find_action(action_name, player);
  return state ? state->value : 0.0f;
}

vec2 input_manager::action_value2d(const std::string& action_name, int player) const {
  const impl::resolved_state* state = impl_->find_action(action_name, player);
  return state ? vec2{state->value_x, state->value_y} : vec2{0.0f, 0.0f};
}

// ── players ──────────────────────────────────────────────────────────────

int input_manager::add_player(const std::string& device) {
  const auto id = parse_player_device(device);
  if (!id)
    throw std::runtime_error("genie::input_manager: no device \"" + device +
        "\" (gamepad1 to gamepad8, keyboard, keyboard/<scheme> or touch)");
  return impl_->add_player(device, *id);
}

void input_manager::remove_player(int player) {
  const auto it = impl_->players.find(player);
  if (it == impl_->players.end())
    return;
  impl_->pending.push_back({"player_left"_key, player, it->second.device});
  impl_->players.erase(it);
  impl_->rebase(impl_->last_unowned, impl::kNoPlayer); // what it holds starts nothing
}

void input_manager::clear_players() {
  impl_->players.clear();
  impl_->pending.clear();
  stop_joining();
  impl_->rebase(impl_->last_unowned, impl::kNoPlayer);
}

std::vector<input_player> input_manager::players() const {
  std::vector<input_player> out;
  for (const auto& [number, p] : impl_->players)
    out.push_back({number, p.device});
  return out;
}

std::string input_manager::player_device(int player) const {
  const auto it = impl_->players.find(player);
  return it == impl_->players.end() ? std::string{} : it->second.device;
}

void input_manager::allow_joining(const std::string& action, int max_players) {
  impl_->join_action = action;
  impl_->join_max = max_players;
  impl_->join_primed = false;
  impl_->join_held.clear();
}

void input_manager::stop_joining() {
  impl_->join_action.clear();
}

bool input_manager::gamepad_connected(int gamepad) const {
  return gamepad >= 1 && gamepad <= input_controls::kMaxGamepads &&
      impl_->gamepads[static_cast<size_t>(gamepad - 1)].connected;
}

// ── tick() / debug hooks ─────────────────────────────────────────────────

void input_manager::tick() {
  resolve_and_emit(/*use_real_sdl=*/true);
}

void input_manager::debug_set_key_down(key_t control, bool down) {
  if (device_of(control) == input_device::gamepad)
    impl_->set_gamepad(0, control, down ? 1.0f : 0.0f);
  else
    impl_->digital[control] = down;
}

void input_manager::debug_set_axis_value(key_t control, float value) {
  if (device_of(control) == input_device::gamepad)
    impl_->set_gamepad(0, control, value);
  else
    impl_->analog[control] = value;
}

void input_manager::debug_set_gamepad(int gamepad, const std::string& control, float value) {
  debug_connect_gamepad(gamepad, true);
  impl_->set_gamepad(gamepad - 1, key_t{control}, value);
}

void input_manager::debug_connect_gamepad(int gamepad, bool connected) {
  impl::gamepad& pad = impl_->gamepads.at(static_cast<size_t>(gamepad - 1));
  pad.debug = connected;
  if (connected)
    return;
  for (auto& [control, down] : std::exchange(pad.digital, {}))
    impl_->merge_gamepads(control);
  for (auto& [control, value] : std::exchange(pad.analog, {}))
    impl_->merge_gamepads(control);
}

void input_manager::debug_inject_touch_points(const std::vector<touch_point>& touches) {
  std::vector<touch_point> left = touches;
  impl_->take_overlay_touches(left);
  impl_->apply_touch_points(left);
}

void input_manager::debug_advance_time(std::chrono::milliseconds delta) {
  impl_->debug_clock += delta;
}

void input_manager::set_text_input_active(bool active) {
  impl_->text_input_active = active;
}

bool input_manager::text_input_active() const {
  return impl_->text_input_active;
}

void input_manager::set_captured(bool captured) {
  impl_->captured = captured;
}

bool input_manager::captured() const {
  return impl_->captured;
}

bool input_manager::touch_has_player() const {
  return impl_->owner_of(input_device::touch, 0, {}) != impl::kNoPlayer;
}

input_device input_manager::last_device() const {
  return impl_->last_device;
}

std::string input_manager::gamepad_family() const {
  return impl_->gamepad_family;
}

void input_manager::debug_set_gamepad_family(const std::string& family) {
  impl_->gamepad_family = family;
}

std::vector<input_control_ref> input_manager::action_controls(const std::string& path) const {
  std::vector<input_control_ref> out;
  const auto slash = path.find('/');
  std::string map_name = slash == std::string::npos ? std::string{} : path.substr(0, slash);
  const std::string action_name = slash == std::string::npos ? path : path.substr(slash + 1);
  auto visit = [&](const input_action_map& map) {
    map.for_each_action([&](key_t, input_action& action) {
      if (action.get_as<std::string>("name"_key, std::string{}) != action_name)
        return;
      action.for_each_binding([&](key_t, input_binding& b) {
        const key_t control = b.get_as<key_t>("control"_key, key_t{0U});
        std::string name = control_name_of(control);
        auto device = device_of(control);
        if (!name.empty() && device)
          out.push_back({*device, std::move(name)});
      });
    });
  };
  if (!map_name.empty()) {
    if (auto it = impl_->maps.find(map_name); it != impl_->maps.end())
      visit(*it->second);
  } else {
    for (const auto& name : impl_->enabled_maps)
      if (auto it = impl_->maps.find(name); it != impl_->maps.end())
        visit(*it->second);
  }
  return out;
}

std::vector<input_action_info> input_manager::list_actions() const {
  std::vector<input_action_info> out;
  for (const auto& [map_name, map] : impl_->maps)
    map->for_each_action([&, &map_name = map_name](key_t, input_action& action) {
      input_action_info info;
      info.map = map_name;
      info.name = action.get_as<std::string>("name"_key, std::string{});
      const key_t kind = action.get_as<key_t>("kind"_key, "button"_key);
      for (const char* name : {"button", "axis1d", "axis2d", "gesture"})
        if (key_t{name}.id == kind.id)
          info.kind = name;
      info.enabled = is_action_map_enabled(map_name);
      for (const auto& control : action_controls(map_name + "/" + info.name))
        info.controls.push_back(control.control);
      if (const auto it = impl_->last_resolved.find(map_name + "/" + info.name); it != impl_->last_resolved.end()) {
        info.value.pressed = it->second.pressed;
        info.value.x = info.kind == "axis1d" ? it->second.value : it->second.value_x;
        info.value.y = it->second.value_y;
      }
      out.push_back(std::move(info));
    });
  std::sort(out.begin(), out.end(), [](const input_action_info& a, const input_action_info& b) {
    return std::tie(a.map, a.name) < std::tie(b.map, b.name);
  });
  return out;
}

void input_manager::set_injector(std::shared_ptr<const input_injector> injector) {
  impl_->injector = std::move(injector);
}

void input_manager::set_touch_overlay(std::shared_ptr<touch_overlay> overlay) {
  impl_->overlay = std::move(overlay);
}

const std::shared_ptr<touch_overlay>& input_manager::get_touch_overlay() const {
  return impl_->overlay;
}

touch_overlay& input_manager::require_touch_overlay() {
  if (!impl_->overlay)
    impl_->overlay = std::make_shared<touch_overlay>(dynamic{});
  return *impl_->overlay;
}

void input_manager::set_touch_controls_visible(bool visible) {
  impl_->touch_controls_visible = visible;
}

bool input_manager::touch_controls_visible() const {
  return impl_->touch_controls_visible;
}

bool input_manager::has_enabled_action(const std::string& path) const {
  const auto slash = path.find('/');
  const std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
  for (const auto& map_name : impl_->enabled_maps) {
    if (slash != std::string::npos && path.compare(0, slash, map_name) != 0)
      continue;
    // Resolved on every tick from the one after the map was enabled.
    if (impl_->last_resolved.count(map_name + "/" + name) != 0)
      return true;
  }
  return false;
}

void input_manager::debug_tick() {
  resolve_and_emit(/*use_real_sdl=*/false);
}

void input_manager::resolve_and_emit(bool use_real_sdl) {
  if (use_real_sdl)
    impl_->sample_real_sdl();
  impl_->overlay_injected_devices(use_real_sdl);
  if (impl_->captured) {
    for (auto& [control, down] : impl_->digital)
      down = false;
    for (auto& [control, value] : impl_->analog)
      if (!(control == key_t{"mouse_x"}) && !(control == key_t{"mouse_y"}))
        value = 0.0f;
    for (impl::gamepad& pad : impl_->gamepads) {
      pad.digital.clear();
      pad.analog.clear();
    }
    impl_->current_touches.clear();
  }

  // Real ticks read the wall clock; debug_tick() reads only the fake
  // clock debug_advance_time() moves -- see input_manager.hpp's doc
  // comment on why debug_tick() must never touch the real steady_clock.
  // Harmless to call every tick even when nothing touch-related is in
  // play: an empty current_touches resolves to "no gesture activity".
  // The last used device: the family of any control that went down (or a
  // gamepad stick pushed past half) since the previous resolve.
  for (const auto& [control, down] : impl_->digital) {
    bool& was = impl_->prev_digital[control];
    if (down && !was)
      if (auto device = device_of(control))
        impl_->last_device = *device;
    was = down;
  }
  for (const auto& [control, value] : impl_->analog)
    if (std::fabs(value) >= 0.5f)
      if (auto device = device_of(control); device && *device == input_device::gamepad)
        impl_->last_device = *device;
  if (!impl_->current_touches.empty())
    impl_->last_device = input_device::touch;

  auto now = use_real_sdl ? std::chrono::steady_clock::now() : impl_->debug_clock;
  impl_->gestures.update(impl_->current_touches, now);

  channel_set touched;
  impl_->update_gamepad_connections();
  impl_->join_players();
  for (const impl::pending_event& e : std::exchange(impl_->pending, {})) {
    if (!events_)
      continue;
    auto payload = dynamic_ptr{key_t{0U}, {}};
    payload["player"_key] = static_cast<int32_t>(e.player);
    payload["device"_key] = e.device;
    events_->send(e.channel, key_t{0U}, payload);
    touched.insert(e.channel);
  }

  impl_->for_each_enabled_action([&](const input_action& action, const std::string& map, const std::string& name) {
    const std::string path = map + "/" + name;
    const auto emit = [&](int player, const impl::resolved_state& resolved, impl::resolved_state& prev) {
      impl_->emit_change(events_.get(), action, name, player, resolved, prev, touched);
    };
    const impl::resolved_state everyone = impl_->resolve_all(action, map, name, impl::kEveryone);
    impl_->last_resolved[path] = everyone;
    emit(impl::kNoPlayer, impl_->players.empty() ? everyone : impl_->resolve_all(action, map, name, impl::kNoPlayer),
        impl_->last_unowned[path]);
    for (auto& [number, p] : impl_->players)
      emit(number, impl_->resolve_all(action, map, name, number), p.last[path]);
  });

  if (events_ && !touched.empty())
    events_->dispatch(touched);
}

void input_manager::impl::emit_change(event_manager* events, const input_action& action, const std::string& action_name,
    int player, const resolved_state& resolved, resolved_state& prev, channel_set& touched) const {
  const std::vector<key_t> channels = action.channels();
  if (channels.empty()) {
    prev = resolved;
    return;
  }

  key_t kind = action.get_as<key_t>("kind"_key, "button"_key);
  bool changed = false;
  key_t phase{0U};
  if (kind.id == "button"_key.id) {
    changed = resolved.pressed != prev.pressed;
    phase = resolved.pressed ? "started"_key : "canceled"_key;
  } else if (kind.id == "axis1d"_key.id) {
    changed = std::fabs(resolved.value - prev.value) >= kAxisChangeEpsilon;
    phase = "performed"_key;
  } else if (kind.id == "gesture"_key.id) {
    // Diffs a flag the recognizer set explicitly this tick, not the
    // payload fields -- see resolved_state::gesture_changed's doc
    // comment (an unchanged-value repeat, e.g. two taps at the same
    // spot, must still emit).
    changed = resolved.gesture_changed;
    phase = resolved.gesture_phase;
  } else {
    float dx = resolved.value_x - prev.value_x;
    float dy = resolved.value_y - prev.value_y;
    changed = (dx * dx + dy * dy) >= (kAxisChangeEpsilon * kAxisChangeEpsilon);
    phase = "performed"_key;
  }

  if (changed && events) {
    for (key_t channel : channels) {
      auto payload = dynamic_ptr{key_t{0U}, {}};
      payload["action"_key] = action_name;
      payload["phase"_key] = phase;
      payload["player"_key] = static_cast<int32_t>(player);
      if (kind.id == "button"_key.id) {
        payload["pressed"_key] = resolved.pressed;
      } else if (kind.id == "axis1d"_key.id) {
        payload["value"_key] = resolved.value;
      } else if (kind.id == "gesture"_key.id) {
        // Every field is always present ("flat, not a tagged
        // union") -- only the ones
        // documented for the bound gesture type are meaningful, see
        // gesture_result's doc comment. "gesture" names which type
        // fired, for a channel fed by more than one gesture-bound
        // action.
        payload["gesture"_key] = resolved.gesture_control;
        payload["x"_key] = resolved.gesture_x;
        payload["y"_key] = resolved.gesture_y;
        payload["delta_x"_key] = resolved.gesture_delta_x;
        payload["delta_y"_key] = resolved.gesture_delta_y;
        payload["value_x"_key] = resolved.gesture_value_x;
        payload["value_y"_key] = resolved.gesture_value_y;
        payload["direction"_key] = resolved.gesture_direction;
        payload["speed"_key] = resolved.gesture_speed;
        payload["scale"_key] = resolved.gesture_scale;
        payload["delta_scale"_key] = resolved.gesture_delta_scale;
        payload["rotation"_key] = resolved.gesture_rotation;
        payload["delta_rotation"_key] = resolved.gesture_delta_rotation;
      } else {
        payload["value_x"_key] = resolved.value_x;
        payload["value_y"_key] = resolved.value_y;
      }
      events->send(channel, key_t{0U}, payload);
      touched.insert(channel);
    }
  }

  prev = resolved;
}

// ── registration ─────────────────────────────────────────────────────────

void register_input_manager() {
  // What an action's event holds. Its keys are literals, so without this a
  // script would get their numbers in place of their names.
  for (const char* name : {"action", "phase", "started", "canceled", "performed", "pressed", "value", "value_x",
           "value_y", "gesture", "x", "y", "delta_x", "delta_y", "direction", "speed", "scale", "delta_scale",
           "rotation", "delta_rotation", "tap", "long_press", "pan", "swipe", "pinch", "rotate", "left", "right", "up",
           "down", "player", "device"})
    register_key_name(hash(name), name);
  auto proto = dynamic_ptr{"__GenieInputManager"_rkey, {}};
  proto->addMethod(
      "load_action_maps"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            auto names = static_cast<input_manager&>(self).load_action_maps(p.as<std::string>("path"_key));
            dynamic result{key_t{0U}};
            for (std::size_t i = 0; i < names.size(); ++i)
              result[i] = names[i];
            return result;
          },
          attr<DisplayName>("load_action_maps"),
          attr<Description>(
              "Load one or more input action maps from a JSON/YAML config file (resource-relative path). "
              "Params: \"path\" (string). Returns an array of loaded map names.")});
  proto->addMethod(
      "enable_action_map"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<input_manager&>(self).enable_action_map(p.as<std::string>("name"_key));
            return dynamic{};
          },
          attr<DisplayName>("enable_action_map"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"name:str"}),
          attr<Description>("Start resolving an action map's actions. Params: \"name\" (string).")});
  proto->addMethod(
      "disable_action_map"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<input_manager&>(self).disable_action_map(p.as<std::string>("name"_key));
            return dynamic{};
          },
          attr<DisplayName>("disable_action_map"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"name:str"}),
          attr<Description>("Stop resolving an action map's actions. Params: \"name\" (string).")});
  proto->addMethod(
      "add_action_map"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<input_manager&>(self).add_action_map(
                resolve_ref_param(p, "map"_key));
            return dynamic{};
          },
          attr<DisplayName>("add_action_map"),
          attr<Description>(
              "Register an action map directly, bypassing file loading, replacing any "
              "existing map with the same name. Newly added maps start disabled. Params: "
              "\"map\" (object).")});
  proto->addMethod(
      "is_action_map_enabled"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            result["value"_key] = static_cast<input_manager&>(self).is_action_map_enabled(p.as<std::string>("name"_key));
            return result;
          },
          attr<DisplayName>("is_action_map_enabled"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"name:str"}),
          attr<Description>("Whether an action map is currently enabled. Params: \"name\" (string). "
                            "Returns \"value\" (bool).")});
  proto->addMethod(
      "action_pressed"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            result["value"_key] =
                static_cast<input_manager&>(self).action_pressed(
                p.as<std::string>("action_name"_key), p.get_as<int32_t>("player"_key, 0));
            return result;
          },
          attr<DisplayName>("action_pressed"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"action_name:str", "player:int"}),
          attr<Description>("Resolved pressed state of a \"button\" action, as of the most recent tick(). "
                            "Params: \"action_name\" (string), \"player\" (int, default 0: any device). "
                            "Returns \"value\" (bool).")});
  proto->addMethod(
      "action_value"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            result["value"_key] =
                static_cast<input_manager&>(self).action_value(
                p.as<std::string>("action_name"_key), p.get_as<int32_t>("player"_key, 0));
            return result;
          },
          attr<DisplayName>("action_value"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"action_name:str", "player:int"}),
          attr<Description>("Resolved value of an \"axis1d\" action, as of the most recent tick(). Params: "
                            "\"action_name\" (string), \"player\" (int, default 0: any device). "
                            "Returns \"value\" (float).")});
  proto->addMethod(
      "action_value2d"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            vec2 v = static_cast<input_manager&>(self).action_value2d(
                p.as<std::string>("action_name"_key), p.get_as<int32_t>("player"_key, 0));
            dynamic result;
            result["x"_key] = v.x;
            result["y"_key] = v.y;
            return result;
          },
          attr<DisplayName>("action_value2d"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"action_name:str", "player:int"}),
          attr<Description>("Resolved value of an \"axis2d\" action, as of the most recent tick(). Params: "
                            "\"action_name\" (string), \"player\" (int, default 0: any device). "
                            "Returns \"x\"/\"y\" (float).")});
  proto->addMethod(
      "add_player"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            result["value"_key] = static_cast<int32_t>(
                static_cast<input_manager&>(self).add_player(p.as<std::string>("device"_key)));
            return result;
          },
          attr<DisplayName>("add_player"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"device:str"}),
          attr<Description>("Give a device to a new local player; its events then carry the player's number, and it "
                            "no longer presses for player 0. Params: \"device\" (string): \"gamepad1\" to "
                            "\"gamepad8\", \"keyboard\", \"keyboard/<scheme>\" or \"touch\". Returns \"value\" "
                            "(int), the player's number, 0 when it cannot.")});
  proto->addMethod(
      "remove_player"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<input_manager&>(self).remove_player(p.as<int32_t>("player"_key));
            return dynamic{};
          },
          attr<DisplayName>("remove_player"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"player:int"}),
          attr<Description>("Take a local player out. Params: \"player\" (int).")});
  proto->addMethod(
      "player_device"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            result["value"_key] = static_cast<input_manager&>(self).player_device(p.as<int32_t>("player"_key));
            return result;
          },
          attr<DisplayName>("player_device"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"player:int"}),
          attr<Description>("The device of a local player, empty if there is no such player. Params: \"player\" (int). "
                            "Returns \"value\" (string).")});
  proto->addMethod(
      "allow_joining"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<input_manager&>(self).allow_joining(
                p.as<std::string>("action"_key), p.get_as<int32_t>("max_players"_key, input_controls::kMaxGamepads));
            return dynamic{};
          },
          attr<DisplayName>("allow_joining"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"action:str", "max_players:int"}),
          attr<Description>("Let every device without a player join as one by pressing a button action, which sends "
                            "player_joined. Params: \"action\" (string), \"max_players\" (int, default 8).")});
  proto->addMethod(
      "stop_joining"_rkey,
      method{
          [](dynamic& self, const dynamic&) -> dynamic {
            static_cast<input_manager&>(self).stop_joining();
            return dynamic{};
          },
          attr<DisplayName>("stop_joining"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{}),
          attr<Description>("No more players join; those there stay.")});
  proto->addMethod(
      "gamepad_connected"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            result["value"_key] = static_cast<input_manager&>(self).gamepad_connected(p.as<int32_t>("gamepad"_key));
            return result;
          },
          attr<DisplayName>("gamepad_connected"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"gamepad:int"}),
          attr<Description>("Is a gamepad plugged in? Params: \"gamepad\" (int), from 1. Returns \"value\" (bool).")});
  proto->addMethod(
      "show_touch_controls"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<input_manager&>(self).set_touch_controls_visible(p.as<bool>("visible"_key));
            return {};
          },
          attr<DisplayName>("show_touch_controls"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"visible:bool"}),
          attr<Description>("Show or hide the on-screen touch controls, where the platform has them "
                            "(docs/platforms.md). Params: \"visible\" (bool).")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Input Manager"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Per-session input resolution engine: resolves device input into named actions and "
                        "fans out their resolved-state changes as events."));
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
