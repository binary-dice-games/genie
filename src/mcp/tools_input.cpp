// MIT License © 2026 Binary Dice Games
/// @file tools_input.cpp
/// @brief The `send_input`, `send_action` and `list_input_actions` tools: an
///        agent uses the window like a person, or fires the project's input
///        actions directly (spec/22_mcp_server/DESIGN.md section 5.3c).
#include "src/mcp/tool_registry.hpp"

#include "src/input/input_controls.hpp"
#include "src/input/input_injector.hpp"
#include "src/input/input_manager.hpp"
#include "src/mcp/tool_helpers.hpp"
#include "src/server/genie_context.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace bdg::genie::mcp {

namespace {

using step_kind = injected_step::kind;

constexpr int kMaxWaitMs = 30000; ///< Of one call, all its waits together.
constexpr size_t kMaxSteps = 4096;
constexpr auto kFrameTimeout = std::chrono::seconds{10};
/// `held` names a finger on the touch screen with this and its number.
const std::string kFinger = "finger_";

/// @brief A parsed call: steps whose pointer positions are still those the
///        agent gave, because only a drawn frame tells where a view is.
struct input_plan {
  struct entry {
    injected_step step;
    bool world = false; ///< `mouse_move`: @ref injected_step::x and y are a world position.
  };
  std::vector<entry> steps;
  std::string target = "editor";
  uint32_t max_size = 1600;
  int wait_ms = 0;
  bool uses_pointer = false;
  bool uses_world = false;
  std::vector<std::string> held; ///< Controls down at this point of the sequence.

  injected_step& add(step_kind what, std::string name = {}) {
    if (steps.size() >= kMaxSteps)
      throw tool_error("out_of_range", "too many events in one call");
    steps.push_back({});
    steps.back().step.what = what;
    steps.back().step.name = std::move(name);
    return steps.back().step;
  }

  void wait(int64_t ms) {
    if (ms < 0 || wait_ms + ms > kMaxWaitMs)
      throw tool_error("out_of_range", "the waits of one call must add up to 0-30000 ms");
    if (ms == 0)
      return;
    add(step_kind::wait).ms = static_cast<int>(ms);
    wait_ms += static_cast<int>(ms);
  }

  void move(float x, float y, bool world) {
    injected_step& s = add(step_kind::mouse_move);
    s.x = x;
    s.y = y;
    steps.back().world = world;
    uses_pointer = true;
    uses_world |= world;
  }

  /// Puts a key, mouse button or gamepad control at @p value; 0 lets go.
  void set(step_kind what, const std::string& name, float value) {
    injected_step& s = add(what, name);
    s.down = value != 0.0f;
    s.x = value;
    std::erase(held, name);
    if (value != 0.0f)
      held.push_back(name);
  }

  /// Puts finger @p finger on the touch screen, or lifts it (@p down false).
  /// @return The step, whose position the caller sets.
  injected_step& touch(int finger, bool down) {
    const std::string name = kFinger + std::to_string(finger);
    injected_step& s = add(step_kind::touch, name);
    s.ms = finger;
    s.down = down;
    std::erase(held, name);
    if (down)
      held.push_back(name);
    return s;
  }
};

float number(const json& e, const char* field, float fallback) {
  if (!e.contains(field))
    return fallback;
  if (!e[field].is_number())
    throw tool_error("invalid_argument", "'" + std::string(field) + "' must be a number");
  const float v = e[field].get<float>();
  if (!std::isfinite(v))
    throw tool_error("invalid_argument", "'" + std::string(field) + "' must be finite");
  return v;
}

int64_t milliseconds(const json& e, const char* field, int64_t fallback) {
  if (!e.contains(field))
    return fallback;
  if (!e[field].is_number_integer())
    throw tool_error("invalid_argument", "'" + std::string(field) + "' must be whole milliseconds");
  return e[field].get<int64_t>();
}

std::string text_field(const json& e, const char* field, const std::string& fallback = {}) {
  if (!e.contains(field))
    return fallback;
  if (!e[field].is_string())
    throw tool_error("invalid_argument", "'" + std::string(field) + "' must be a string");
  return e[field].get<std::string>();
}

std::string key_name(const json& value) {
  if (!value.is_string() || !is_injectable_key(value.get<std::string>()))
    throw tool_error("invalid_argument", "unknown key " + value.dump(),
        "names are as in input maps: a-z, 0-9, f1-f12, space, enter, escape, tab, backspace, up, down, left, right, "
        "left_shift, left_ctrl, left_alt, delete, home, end, page_up, page_down, ...");
  return value.get<std::string>();
}

std::string button_name(const json& e) {
  const std::string b = text_field(e, "button", "left");
  if (b != "left" && b != "right" && b != "middle")
    throw tool_error("invalid_argument", "'button' must be left, right or middle");
  return "mouse_" + b;
}

/// Moves the pointer to `x`,`y` or `world` if the event has one.
/// @return Did it?
bool move_to(input_plan& plan, const json& e, const char* x = "x", const char* y = "y", const char* world = "world") {
  if (e.contains(world)) {
    const json& w = e[world];
    if (!w.is_array() || w.size() != 2 || !w[0].is_number() || !w[1].is_number())
      throw tool_error("invalid_argument", "'" + std::string(world) + "' must be [x, y]");
    if (plan.target == "editor")
      throw tool_error("invalid_argument", "a world position needs target \"game\" or \"scene\"");
    plan.move(w[0].get<float>(), w[1].get<float>(), true);
    return true;
  }
  if (e.contains(x) != e.contains(y))
    throw tool_error("invalid_argument", "a position needs both '" + std::string(x) + "' and '" + y + "'");
  if (!e.contains(x))
    return false;
  plan.move(number(e, x, 0.0f), number(e, y, 0.0f), false);
  return true;
}

void require_running(const tool_context& tc) {
  if (tc.ctx.simulation_now() != context::simulation_state::running)
    throw tool_error(
        "wrong_state", "input actions only resolve while the game runs", "start it with set_play_state {state: \"play\"}");
}

const char* const kGestureValues[] = {"x", "y", "delta_x", "delta_y", "value_x", "value_y", "speed", "scale",
    "delta_scale", "rotation", "delta_rotation"};

/// An input action: `{action, pressed | value | x, y | gesture fields, hold_ms, hold, release}`.
void add_action(tool_context& tc, input_plan& plan, const json& e) {
  require_running(tc);
  const std::string path = text_field(e, "action");
  const int64_t player = e.value("player", int64_t{0});
  if (player != 0 && tc.ctx.input_manager->player_device(static_cast<int>(player)).empty())
    throw tool_error("not_found", "there is no player " + std::to_string(player),
        "list_input_actions shows the players; one joins with its device, e.g. a gamepad event of send_input");
  const std::string target = injected_action_name(path, static_cast<int>(player));
  const auto actions = tc.ctx.input_manager->list_actions();
  const auto info = std::find_if(
      actions.begin(), actions.end(), [&](const input_action_info& a) { return a.map + "/" + a.name == path; });
  if (info == actions.end())
    throw tool_error("not_found", "no input action \"" + path + "\"",
        "write it as \"<map>/<action>\"; list_input_actions shows those that are loaded");
  if (!info->enabled)
    throw tool_error("wrong_state", "the action map \"" + info->map + "\" is disabled",
        "the game enables it with enable_action_map; bring the game to where it does");

  if (info->kind == "gesture") {
    injected_gesture g;
    g.phase = text_field(e, "phase", g.phase);
    if (g.phase != "started" && g.phase != "performed" && g.phase != "canceled")
      throw tool_error("invalid_argument", "'phase' must be started, performed or canceled");
    g.direction = text_field(e, "direction");
    if (!g.direction.empty() && g.direction != "up" && g.direction != "down" && g.direction != "left" &&
        g.direction != "right")
      throw tool_error("invalid_argument", "'direction' must be up, down, left or right");
    for (const char* name : kGestureValues)
      if (e.contains(name))
        g.values[name] = number(e, name, 0.0f);
    plan.add(step_kind::gesture, target).gesture_value = std::move(g);
    return;
  }
  if (e.value("release", false)) {
    plan.add(step_kind::action_clear, target);
    return;
  }
  injected_action value;
  if (info->kind == "button") {
    value.pressed = e.value("pressed", true);
    value.x = value.pressed ? 1.0f : 0.0f;
  } else if (info->kind == "axis1d") {
    if (!e.contains("value"))
      throw tool_error("invalid_argument", "an axis1d action needs 'value'");
    value.x = number(e, "value", 0.0f);
  } else {
    if (!e.contains("x") && !e.contains("y"))
      throw tool_error("invalid_argument", "an axis2d action needs 'x' and/or 'y'");
    value.x = number(e, "x", 0.0f);
    value.y = number(e, "y", 0.0f);
  }
  plan.add(step_kind::action, target).action = value;
  if (e.value("hold", false))
    return;
  plan.wait(milliseconds(e, "hold_ms", 100));
  plan.add(step_kind::action_clear, target);
}

void add_key(input_plan& plan, const json& e) {
  const std::string key = key_name(e.contains("key") ? e["key"] : json{});
  const std::string how = text_field(e, "action", "press");
  if (how == "down" || how == "up") {
    plan.set(step_kind::key, key, how == "down" ? 1.0f : 0.0f);
    return;
  }
  if (how != "press")
    throw tool_error("invalid_argument", "a key's 'action' must be press, down or up");
  std::vector<std::string> modifiers;
  if (e.contains("modifiers")) {
    if (!e["modifiers"].is_array())
      throw tool_error("invalid_argument", "'modifiers' must be an array of ctrl, shift and alt");
    for (const json& m : e["modifiers"]) {
      if (m != "ctrl" && m != "shift" && m != "alt")
        throw tool_error("invalid_argument", "'modifiers' must be an array of ctrl, shift and alt");
      modifiers.push_back("left_" + m.get<std::string>());
    }
  }
  for (const auto& m : modifiers)
    plan.set(step_kind::key, m, 1.0f);
  plan.set(step_kind::key, key, 1.0f);
  plan.wait(milliseconds(e, "hold_ms", 0));
  plan.set(step_kind::key, key, 0.0f);
  for (auto m = modifiers.rbegin(); m != modifiers.rend(); ++m)
    plan.set(step_kind::key, *m, 0.0f);
}

void add_gamepad(input_plan& plan, const json& e) {
  const int64_t gamepad = e.value("gamepad", int64_t{1});
  if (gamepad < 1 || gamepad > input_controls::kMaxGamepads)
    throw tool_error("out_of_range", "'gamepad' must be between 1 and 8");
  if (e.contains("connected")) {
    injected_step& s = plan.add(step_kind::gamepad);
    s.ms = static_cast<int>(gamepad);
    s.down = e["connected"].get<bool>();
    if (!e.contains("control"))
      return;
  }
  const std::string control = text_field(e, "control");
  if (!input_controls::is_valid_control("gamepad", control))
    throw tool_error("invalid_argument", "unknown gamepad control \"" + control + "\"",
        "button_south, button_east, dpad_up, left_stick_x, right_trigger, ...");
  const std::string name = injected_control_name(static_cast<int>(gamepad), control);
  plan.set(step_kind::control, name, number(e, "value", 1.0f));
  if (e.value("hold", false))
    return;
  plan.wait(milliseconds(e, "hold_ms", 100));
  plan.set(step_kind::control, name, 0.0f);
}

/// A finger on the touch screen: `{type: touch_down | touch_move | touch_up, finger?, x, y | world}`.
void add_touch(input_plan& plan, const json& e, const std::string& type) {
  const int64_t finger = e.value("finger", int64_t{0});
  if (finger < 0 || finger > 9)
    throw tool_error("out_of_range", "'finger' must be between 0 and 9");
  if (type == "touch_up") {
    plan.touch(static_cast<int>(finger), false);
    return;
  }
  if (!move_to(plan, e))
    throw tool_error("invalid_argument", "a " + type + " needs a position");
  const input_plan::entry at = plan.steps.back();
  plan.steps.pop_back();
  injected_step& s = plan.touch(static_cast<int>(finger), true);
  s.x = at.step.x;
  s.y = at.step.y;
  plan.steps.back().world = at.world;
}

void add_event(tool_context& tc, input_plan& plan, const json& e) {
  if (!e.is_object())
    throw tool_error("invalid_argument", "an event must be an object with a 'type'");
  const std::string type = text_field(e, "type");
  if (type == "move") {
    if (!move_to(plan, e))
      throw tool_error("invalid_argument", "a move needs a position");
  } else if (type == "click") {
    const std::string button = button_name(e);
    move_to(plan, e);
    const int64_t count = e.value("count", int64_t{1});
    if (count < 1 || count > 3)
      throw tool_error("out_of_range", "'count' must be between 1 and 3");
    for (int64_t i = 0; i < count; ++i) {
      plan.set(step_kind::mouse_button, button, 1.0f);
      plan.wait(milliseconds(e, "hold_ms", 0));
      plan.set(step_kind::mouse_button, button, 0.0f);
    }
  } else if (type == "mouse_down" || type == "mouse_up") {
    const std::string button = button_name(e);
    move_to(plan, e);
    plan.set(step_kind::mouse_button, button, type == "mouse_down" ? 1.0f : 0.0f);
  } else if (type == "drag") {
    const std::string button = button_name(e);
    if (!move_to(plan, e))
      throw tool_error("invalid_argument", "a drag needs a start position: x and y, or world");
    const input_plan::entry from = plan.steps.back();
    plan.set(step_kind::mouse_button, button, 1.0f);
    if (!move_to(plan, e, "to_x", "to_y", "to_world") || plan.steps.back().world != from.world)
      throw tool_error("invalid_argument", "a drag needs an end: to_x and to_y, or to_world with world");
    const input_plan::entry to = plan.steps.back();
    plan.steps.pop_back();
    const int64_t steps = e.value("steps", int64_t{8});
    if (steps < 1 || steps > 200)
      throw tool_error("out_of_range", "'steps' must be between 1 and 200");
    for (int64_t i = 1; i <= steps; ++i) {
      const float t = static_cast<float>(i) / static_cast<float>(steps);
      plan.move(std::lerp(from.step.x, to.step.x, t), std::lerp(from.step.y, to.step.y, t), from.world);
    }
    plan.set(step_kind::mouse_button, button, 0.0f);
  } else if (type == "touch_down" || type == "touch_move" || type == "touch_up") {
    add_touch(plan, e, type);
  } else if (type == "wheel") {
    move_to(plan, e);
    injected_step& s = plan.add(step_kind::wheel);
    s.x = number(e, "dx", 0.0f);
    s.y = number(e, "dy", 0.0f);
  } else if (type == "key") {
    add_key(plan, e);
  } else if (type == "text") {
    const std::string text = text_field(e, "text");
    if (text.empty() || text.size() > 4096)
      throw tool_error("invalid_argument", "'text' must have 1 to 4096 bytes");
    plan.add(step_kind::text, text);
  } else if (type == "gamepad") {
    add_gamepad(plan, e);
  } else if (type == "action") {
    add_action(tc, plan, e);
  } else if (type == "wait") {
    plan.wait(milliseconds(e, "ms", 100));
  } else if (type == "release_all") {
    plan.add(step_kind::release_all);
    plan.held.clear();
  } else {
    throw tool_error("invalid_argument", "unknown event type \"" + type + "\"",
        "move, click, mouse_down, mouse_up, drag, touch_down, touch_move, touch_up, wheel, key, "
        "text, gamepad, action, wait or release_all");
  }
}

/// Turns the positions the agent gave into fractions of the window.
void place_pointer(input_plan& plan, const screen_capture_hooks& hooks) {
  auto future = hooks.capture();
  hooks.request_render();
  if (future.wait_for(kFrameTimeout) != std::future_status::ready)
    throw tool_error("wrong_state", "the window did not draw a frame", "is it minimized?");
  const frame_capture frame = future.get();
  view_region area{{0.0f, 0.0f, 1.0f, 1.0f}, {}};
  if (plan.target != "editor") {
    const auto& view = plan.target == "scene" ? frame.scene : frame.game;
    if (!view)
      throw tool_error("not_found", "the " + plan.target + " view is not visible",
          "bring its tab forward with show_panel {panel: \"" + plan.target + "\"}");
    area = *view;
  }
  const float w = (area.window[2] - area.window[0]) * static_cast<float>(frame.width);
  const float h = (area.window[3] - area.window[1]) * static_cast<float>(frame.height);
  if (w < 1.0f || h < 1.0f)
    throw tool_error("not_found", "that view has no visible area");
  // The image get_screenshot gives for the same target and max_size.
  const float scale = std::min(1.0f, static_cast<float>(plan.max_size) / std::max(w, h));
  for (auto& [step, world] : plan.steps) {
    if (step.what != step_kind::mouse_move && !(step.what == step_kind::touch && step.down))
      continue;
    float fx = 0.0f, fy = 0.0f; // of the view
    if (world) {
      fx = (step.x - area.world[0]) / (area.world[2] - area.world[0]);
      fy = (step.y - area.world[1]) / (area.world[3] - area.world[1]);
    } else {
      fx = step.x / (w * scale);
      fy = step.y / (h * scale);
    }
    if (!(fx >= 0.0f && fx <= 1.0f && fy >= 0.0f && fy <= 1.0f))
      throw tool_error("out_of_range", "a position is outside the " + plan.target + " image",
          world ? "world_visible of get_screenshot is the part on screen"
                : "positions are pixels of the get_screenshot image with the same target and max_size (here " +
                  std::to_string(std::lround(w * scale)) + "x" + std::to_string(std::lround(h * scale)) + ")");
    step.x = area.window[0] + fx * (area.window[2] - area.window[0]);
    step.y = area.window[1] + fy * (area.window[3] - area.window[1]);
  }
}

json play(input_plan plan, const std::shared_ptr<input_injector>& injector, const screen_capture_hooks& hooks) {
  if (plan.uses_pointer)
    place_pointer(plan, hooks);
  std::vector<injected_step> steps;
  steps.reserve(plan.steps.size());
  for (auto& e : plan.steps)
    steps.push_back(std::move(e.step));
  const size_t count = steps.size();
  auto done = injector->submit(std::move(steps));
  // One step a frame: keep an idle window drawing until the last one.
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds{plan.wait_ms} + kFrameTimeout +
      std::chrono::milliseconds{100 * count};
  while (done.wait_for(std::chrono::milliseconds{5}) != std::future_status::ready) {
    hooks.request_render();
    if (std::chrono::steady_clock::now() > deadline) {
      injector->cancel();
      throw tool_error("wrong_state", "the window stopped drawing before the input was played", "is it minimized?");
    }
  }
  json held = json::array();
  const injected_state state = injector->state();
  for (const auto& [name, value] : state.controls)
    held.push_back(name);
  for (const auto& [name, value] : state.actions)
    held.push_back(name);
  for (const auto& [finger, at] : state.fingers)
    held.push_back(kFinger + std::to_string(finger));
  return {{"frames", count}, {"held", std::move(held)}};
}

/// Hands @p plan over to run once the session is unlocked.
json run(tool_context& tc, input_plan plan) {
  if (!tc.ctx.injected_input || !tc.ctx.screen_capture.capture || !tc.ctx.screen_capture.request_render)
    throw tool_error("not_supported", "this session has no window to send input to");
  tc.after_unlock = [plan = std::move(plan), injector = tc.ctx.injected_input, hooks = tc.ctx.screen_capture] {
    return play(plan, injector, hooks);
  };
  return json::object();
}

json send_input(tool_context& tc, const json& a) {
  input_plan plan;
  plan.target = text_field(a, "target", "editor");
  if (plan.target != "editor" && plan.target != "scene" && plan.target != "game")
    throw tool_error("invalid_argument", "'target' must be editor, scene or game");
  const int64_t max_size = a.value("max_size", int64_t{1600});
  if (max_size < 64 || max_size > 4096)
    throw tool_error("out_of_range", "'max_size' must be between 64 and 4096");
  plan.max_size = static_cast<uint32_t>(max_size);
  if (!a.contains("events") || !a["events"].is_array() || a["events"].empty())
    throw tool_error("invalid_argument", "'events' must be a non-empty array");
  size_t index = 0;
  for (const json& e : a["events"]) {
    try {
      add_event(tc, plan, e);
    } catch (const tool_error& error) {
      throw tool_error(error.code(), "event " + std::to_string(index) + ": " + error.what(), error.hint());
    } catch (const json::exception& error) {
      throw tool_error("invalid_argument", "event " + std::to_string(index) + ": " + error.what());
    }
    ++index;
  }
  if (!a.value("keep_held", false)) {
    const auto held = plan.held;
    for (const auto& name : held) {
      if (name.rfind(kFinger, 0) == 0) {
        plan.touch(std::stoi(name.substr(kFinger.size())), false);
        continue;
      }
      plan.set(name.rfind("mouse_", 0) == 0 ? step_kind::mouse_button
              : is_injectable_key(name)     ? step_kind::key
                                            : step_kind::control,
          name, 0.0f);
    }
  }
  return run(tc, std::move(plan));
}

json send_action(tool_context& tc, const json& a) {
  input_plan plan;
  add_action(tc, plan, a);
  return run(tc, std::move(plan));
}

json list_input_actions(tool_context& tc, const json&) {
  json out = json::array();
  for (const input_action_info& info : tc.ctx.input_manager->list_actions()) {
    json j = {{"action", info.map + "/" + info.name}, {"kind", info.kind}, {"enabled", info.enabled},
        {"controls", info.controls}};
    if (info.kind == "button")
      j["pressed"] = info.value.pressed;
    else if (info.kind == "axis1d")
      j["value"] = info.value.x;
    else if (info.kind == "axis2d")
      j["value"] = json::array({info.value.x, info.value.y});
    out.push_back(std::move(j));
  }
  json players = json::array();
  for (const input_player& p : tc.ctx.input_manager->players())
    players.push_back({{"player", p.number}, {"device", p.device}});
  json gamepads = json::array();
  for (int i = 1; i <= input_controls::kMaxGamepads; ++i)
    if (tc.ctx.input_manager->gamepad_connected(i))
      gamepads.push_back(i);
  return {{"actions", std::move(out)}, {"players", std::move(players)}, {"gamepads", std::move(gamepads)},
      {"running", tc.ctx.simulation_now() == context::simulation_state::running}};
}

json typed(const char* type, const char* description) {
  return {{"type", type}, {"description", description}};
}

json action_properties() {
  json p = {{"action", typed("string", "\"<map>/<action>\", see list_input_actions.")},
      {"player", typed("integer", "Of this local player (see list_input_actions); default 0, of none.")},
      {"pressed", typed("boolean", "Button actions (default true).")},
      {"value", typed("number", "axis1d actions, usually -1 to 1.")},
      {"x", typed("number", "axis2d actions (right is positive); also a gesture's position.")},
      {"y", typed("number", "axis2d actions (down is positive); also a gesture's position.")},
      {"hold_ms", typed("integer", "Hold it this long, then give it back to its bindings (default 100).")},
      {"hold", typed("boolean", "Keep holding after the call, until release.")},
      {"release", typed("boolean", "Let go of an action held by an earlier call.")},
      {"phase", {{"type", "string"}, {"enum", json::array({"started", "performed", "canceled"})}}},
      {"direction", {{"type", "string"}, {"enum", json::array({"up", "down", "left", "right"})}}}};
  for (const char* name : kGestureValues)
    if (!p.contains(name))
      p[name] = typed("number", "Gesture actions.");
  return p;
}

} // namespace

void register_input_tools(tool_registry& reg) {
  {
    tool_def d;
    d.name = "send_input";
    d.description =
        "Use the window like a person: mouse, keyboard, text, gamepad and touch, for the editor's panels or the running "
        "game. Events play in order, one step a frame, and the call returns when the last was drawn. Positions (x, y) "
        "are pixels of the image get_screenshot returns for the same target and max_size; with target game or scene "
        "an event may give world [x, y] instead. Events: {type: move, x, y}; {type: click, x, y, button?, count?}; "
        "{type: drag, x, y, to_x, to_y (or world, to_world), button?, steps?}; {type: mouse_down | mouse_up}; "
        "{type: touch_down | touch_move, finger?: 0-9, x, y} and {type: touch_up, finger?} for the game's touch controls "
        "and touch bindings, several fingers at once; they do not move the pointer, so click presses the game's menus; "
        "{type: wheel, x, y, dy, dx?}, dy > 0 scrolls up; {type: key, key, modifiers?: [ctrl, shift, alt], hold_ms?, "
        "action?: press | down | up}; {type: text, text} types into the focused field; {type: gamepad, control, "
        "value?, hold_ms?, hold?, gamepad?: 1-8, connected?} plugs that gamepad in, connected: false unplugs it; "
        "{type: action, ...as send_action}; {type: wait, ms}; {type: release_all}. Keys "
        "still down at the end are released unless keep_held. Prefer the editing tools for changing scenes: input "
        "is for playing the game and for checking the editor's interface.";
    d.input_schema = {{"type", "object"},
        {"properties",
            {{"events", {{"type", "array"}, {"items", {{"type", "object"}}}}},
                {"target",
                    {{"type", "string"}, {"enum", json::array({"editor", "scene", "game"})},
                        {"description", "What positions are relative to; editor (default) is the whole window."}}},
                {"max_size", typed("integer", "The max_size of the screenshot the positions come from (default 1600).")},
                {"keep_held", typed("boolean", "Leave keys and buttons down for the next call.")}}},
        {"required", json::array({"events"})}};
    d.kind = tool_kind::editor;
    d.waits = true;
    d.fn = send_input;
    reg.add(std::move(d));
  }
  {
    tool_def d;
    d.name = "send_action";
    d.description =
        "Fire one of the project's input actions (those of its .inputmap files) in the running game, whatever "
        "controls are bound to it: the game gets the same events and values as from a device. Buttons: pressed; "
        "axis1d: value; axis2d: x, y; gestures: phase, direction, x, y, ... It is held for hold_ms and then released; "
        "with hold it stays until a call with release. For several actions at once or in an exact order, use action "
        "events of send_input.";
    d.input_schema = {
        {"type", "object"}, {"properties", action_properties()}, {"required", json::array({"action"})}};
    d.kind = tool_kind::editor;
    d.waits = true;
    d.fn = send_action;
    reg.add(std::move(d));
  }
  {
    tool_def d;
    d.name = "list_input_actions";
    d.description =
        "The input actions the session has loaded: \"<map>/<action>\", kind (button, axis1d, axis2d, gesture), the "
        "controls bound to it, whether its map is enabled, and its current value. A game loads its maps when it "
        "runs, so play it first.";
    d.input_schema = {{"type", "object"}, {"properties", json::object()}};
    d.kind = tool_kind::query;
    d.fn = list_input_actions;
    reg.add(std::move(d));
  }
}

} // namespace bdg::genie::mcp
