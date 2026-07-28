// MIT License © 2026 Binary Dice Games
/// @file input_manager.cpp
/// @brief Registers and implements the per-session input resolution engine.
//
// The sole translation unit that includes <SDL3/SDL.h> for keyboard/mouse/
// gamepad state -- see input_manager.hpp's pimpl note.
#include <SDL3/SDL.h>

#include "src/input/input_manager.hpp"

#include "src/input/input_config.hpp"

#include <context/file_service.hpp>

#include <algorithm>
#include <cmath>
#include <cctype>
#include <fstream>
#include <iterator>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

// A resolved action's state changes by less than this are treated as "no
// change" and don't emit an event -- keeps analog-stick jitter from
// spamming an event every tick(). Applied to the resolved scalar
// (Axis1D) or the resolved vector's squared length delta (Axis2D).
constexpr float kAxisChangeEpsilon = 1e-3f;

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

std::string lowercase(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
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
  };
  // Keyed by "<map_name>/<action_name>" -- an action's resolved state as
  // of the most recent tick()/debug_tick() call, diffed against on the
  // next call to decide whether to emit.
  std::unordered_map<std::string, resolved_state> last_resolved;

  bool sdl_available = false;
  std::unordered_map<SDL_JoystickID, SDL_Gamepad*> open_gamepads;

  impl() {
    // SDL_InitSubSystem is ref-counted and safe to call even if the active
    // renderer (or no renderer at all, e.g. a headless test) already
    // initialized these subsystems -- mirrors audio_manager's device-less
    // degradation rather than throwing when no real input hardware/display
    // is available (DESIGN.md §13.1's precedent).
    sdl_available = SDL_InitSubSystem(SDL_INIT_EVENTS | SDL_INIT_GAMEPAD);
  }

  ~impl() {
    for (auto& [id, gp] : open_gamepads) {
      (void)id;
      if (gp)
        SDL_CloseGamepad(gp);
    }
    if (sdl_available)
      SDL_QuitSubSystem(SDL_INIT_EVENTS | SDL_INIT_GAMEPAD);
  }

  bool is_digital_active(key_t control) const {
    auto it = digital.find(control);
    return it != digital.end() && it->second;
  }

  float analog_raw(key_t control) const {
    auto it = analog.find(control);
    return it != analog.end() ? it->second : 0.0f;
  }

  // Combined digital(1/0)-or-analog contribution, scaled -- the building
  // block for Axis1D/Axis2D resolution (see resolve_action()).
  float sample_scaled(key_t control, float scale) const {
    if (auto it = digital.find(control); it != digital.end())
      return (it->second ? 1.0f : 0.0f) * scale;
    if (auto it = analog.find(control); it != analog.end())
      return it->second * scale;
    return 0.0f;
  }

  // Re-samples digital/analog from real SDL state. A no-op (state stays
  // all-false/all-zero) if sdl_available is false, e.g. under --renderer
  // web -- see the class doc comment's "web is a safe no-op."
  void sample_real_sdl() {
    digital.clear();
    analog.clear();
    if (!sdl_available)
      return;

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

    // Only the first connected gamepad is sampled in v1 -- no per-device
    // source_id/local-multiplayer scoping (DESIGN.md §15's open items).
    int gp_count = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&gp_count);
    SDL_Gamepad* gp = nullptr;
    if (ids && gp_count > 0) {
      SDL_JoystickID id = ids[0];
      if (auto it = open_gamepads.find(id); it != open_gamepads.end()) {
        gp = it->second;
      } else {
        gp = SDL_OpenGamepad(id);
        if (gp)
          open_gamepads[id] = gp;
      }
    }
    if (ids)
      SDL_free(ids);

    for (const auto& [name, button] : gamepad_button_table())
      digital[key_t{name}] = gp ? SDL_GetGamepadButton(gp, button) : false;
    for (const auto& [name, axis] : gamepad_axis_table())
      analog[key_t{name}] = gp ? static_cast<float>(SDL_GetGamepadAxis(gp, axis)) / 32767.0f : 0.0f;
  }

  resolved_state resolve_action(const input_action& action) const {
    resolved_state out;
    key_t kind = action.get_as<key_t>("kind"_key, "button"_key);
    float deadzone = action.get_as<float>("deadzone"_key, 0.15f);

    if (kind.id == "button"_key.id) {
      bool any = false;
      action.for_each_binding([&](key_t, input_binding& b) {
        key_t control = b.get_as<key_t>("control"_key, key_t{0U});
        if (is_digital_active(control) || analog_raw(control) >= 0.5f)
          any = true;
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
        float raw = sample_scaled(control, scale);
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

    // "axis2d"
    float x = 0.0f, y = 0.0f;
    action.for_each_binding([&](key_t, input_binding& b) {
      key_t control = b.get_as<key_t>("control"_key, key_t{0U});
      key_t role = b.get_as<key_t>("axis_role"_key, "none"_key);
      float scale = b.get_as<float>("scale"_key, 1.0f);
      float raw = sample_scaled(control, scale);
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
    // normalization in v1 -- an open item (DESIGN.md §15.7): a diagonal
    // WASD press resolves to (±1,±1), length ~1.41, not a unit vector.
    if (std::sqrt(x * x + y * y) < deadzone)
      x = y = 0.0f;
    out.value_x = x;
    out.value_y = y;
    return out;
  }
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

  std::ifstream in(resolved, std::ios::binary);
  if (!in.is_open())
    throw std::runtime_error("genie::input_manager: failed to open file for reading: " + path);
  std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

  std::string ext = lowercase(resolved.extension().string());

  std::vector<input_action_map_ptr> parsed;
  if (ext == ".json")
    parsed = parse_action_maps_json(text);
  else if (ext == ".yaml" || ext == ".yml")
    parsed = parse_action_maps_yaml(text);
  else
    throw std::runtime_error(
        "genie::input_manager: unrecognized config extension (expected .json/.yaml/.yml): " + path);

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
  for (auto it = impl_->last_resolved.begin(); it != impl_->last_resolved.end();) {
    if (it->first.compare(0, prefix.size(), prefix) == 0)
      it = impl_->last_resolved.erase(it);
    else
      ++it;
  }
}

bool input_manager::is_action_map_enabled(const std::string& name) const {
  return impl_->enabled_maps.count(name) > 0;
}

// ── polling API ──────────────────────────────────────────────────────────

bool input_manager::action_pressed(const std::string& action_name) const {
  for (const auto& map_name : impl_->enabled_maps) {
    if (auto it = impl_->last_resolved.find(map_name + "/" + action_name); it != impl_->last_resolved.end())
      return it->second.pressed;
  }
  return false;
}

float input_manager::action_value(const std::string& action_name) const {
  for (const auto& map_name : impl_->enabled_maps) {
    if (auto it = impl_->last_resolved.find(map_name + "/" + action_name); it != impl_->last_resolved.end())
      return it->second.value;
  }
  return 0.0f;
}

vec2 input_manager::action_value2d(const std::string& action_name) const {
  for (const auto& map_name : impl_->enabled_maps) {
    if (auto it = impl_->last_resolved.find(map_name + "/" + action_name); it != impl_->last_resolved.end())
      return vec2{it->second.value_x, it->second.value_y};
  }
  return vec2{0.0f, 0.0f};
}

// ── tick() / debug hooks ─────────────────────────────────────────────────

void input_manager::tick() {
  resolve_and_emit(/*use_real_sdl=*/true);
}

void input_manager::debug_set_key_down(key_t control, bool down) {
  impl_->digital[control] = down;
}

void input_manager::debug_set_axis_value(key_t control, float value) {
  impl_->analog[control] = value;
}

void input_manager::debug_tick() {
  resolve_and_emit(/*use_real_sdl=*/false);
}

void input_manager::resolve_and_emit(bool use_real_sdl) {
  if (use_real_sdl)
    impl_->sample_real_sdl();

  channel_set touched;

  for (const auto& map_name : impl_->enabled_maps) {
    auto map_it = impl_->maps.find(map_name);
    if (map_it == impl_->maps.end())
      continue;

    map_it->second->for_each_action([&](key_t, input_action& action) {
      std::string action_name = action.get_as<std::string>("name"_key, std::string{});
      if (action_name.empty())
        return;

      impl::resolved_state resolved = impl_->resolve_action(action);
      impl::resolved_state& prev = impl_->last_resolved[map_name + "/" + action_name];

      std::vector<key_t> channels = action.channels();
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
      } else {
        float dx = resolved.value_x - prev.value_x;
        float dy = resolved.value_y - prev.value_y;
        changed = (dx * dx + dy * dy) >= (kAxisChangeEpsilon * kAxisChangeEpsilon);
        phase = "performed"_key;
      }

      if (changed && events_) {
        for (key_t channel : channels) {
          auto payload = dynamic_ptr{key_t{0U}, {}};
          payload["action"_key] = action_name;
          payload["phase"_key] = phase;
          if (kind.id == "button"_key.id) {
            payload["pressed"_key] = resolved.pressed;
          } else if (kind.id == "axis1d"_key.id) {
            payload["value"_key] = resolved.value;
          } else {
            payload["value_x"_key] = resolved.value_x;
            payload["value_y"_key] = resolved.value_y;
          }
          events_->send(channel, key_t{0U}, payload);
          touched.insert(channel);
        }
      }

      prev = resolved;
    });
  }

  if (events_ && !touched.empty())
    events_->dispatch(touched);
}

// ── registration ─────────────────────────────────────────────────────────

void register_input_manager() {
  auto proto = dynamic_ptr{"__GenieInputManager"_key, {}};
  proto->addMethod(
      "load_action_maps"_key,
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
      "enable_action_map"_key,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<input_manager&>(self).enable_action_map(p.as<std::string>("name"_key));
            return dynamic{};
          },
          attr<DisplayName>("enable_action_map"),
          attr<Description>("Start resolving an action map's actions. Params: \"name\" (string).")});
  proto->addMethod(
      "disable_action_map"_key,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<input_manager&>(self).disable_action_map(p.as<std::string>("name"_key));
            return dynamic{};
          },
          attr<DisplayName>("disable_action_map"),
          attr<Description>("Stop resolving an action map's actions. Params: \"name\" (string).")});
  proto->addMethod(
      "add_action_map"_key,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<input_manager&>(self).add_action_map(p.as<dynamic_ptr>("map"_key));
            return dynamic{};
          },
          attr<DisplayName>("add_action_map"),
          attr<Description>("Register an action map directly, bypassing file loading, replacing any "
                            "existing map with the same name. Newly added maps start disabled. Params: "
                            "\"map\" (object).")});
  proto->addMethod(
      "is_action_map_enabled"_key,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            result["value"_key] = static_cast<input_manager&>(self).is_action_map_enabled(p.as<std::string>("name"_key));
            return result;
          },
          attr<DisplayName>("is_action_map_enabled"),
          attr<Description>("Whether an action map is currently enabled. Params: \"name\" (string). "
                            "Returns \"value\" (bool).")});
  proto->addMethod(
      "action_pressed"_key,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            result["value"_key] =
                static_cast<input_manager&>(self).action_pressed(p.as<std::string>("action_name"_key));
            return result;
          },
          attr<DisplayName>("action_pressed"),
          attr<Description>("Resolved pressed state of a \"button\" action, as of the most recent tick(). "
                            "Params: \"action_name\" (string). Returns \"value\" (bool).")});
  proto->addMethod(
      "action_value"_key,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            result["value"_key] =
                static_cast<input_manager&>(self).action_value(p.as<std::string>("action_name"_key));
            return result;
          },
          attr<DisplayName>("action_value"),
          attr<Description>("Resolved value of an \"axis1d\" action, as of the most recent tick(). Params: "
                            "\"action_name\" (string). Returns \"value\" (float).")});
  proto->addMethod(
      "action_value2d"_key,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            vec2 v = static_cast<input_manager&>(self).action_value2d(p.as<std::string>("action_name"_key));
            dynamic result;
            result["x"_key] = v.x;
            result["y"_key] = v.y;
            return result;
          },
          attr<DisplayName>("action_value2d"),
          attr<Description>("Resolved value of an \"axis2d\" action, as of the most recent tick(). Params: "
                            "\"action_name\" (string). Returns \"x\"/\"y\" (float).")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Input Manager"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Per-session input resolution engine: resolves device input into named actions and "
                        "fans out their resolved-state changes as events."));
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
