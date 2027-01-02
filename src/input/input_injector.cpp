// MIT License © 2026 Binary Dice Games
/// @file input_injector.cpp
/// @brief See input_injector.hpp.
#include "src/input/input_injector.hpp"

#include "src/input/input_controls.hpp"


#include <algorithm>
#include <string_view>

namespace bdg::genie {

namespace {

/// Applies one step to what is held.
void apply(injected_state& s, const injected_step& step) {
  using kind = injected_step::kind;
  const auto hold = [&](float value) {
    if (value != 0.0f)
      s.controls[step.name] = value;
    else
      s.controls.erase(step.name);
  };
  switch (step.what) {
  case kind::mouse_move:
    s.mouse = {step.x, step.y};
    break;
  case kind::mouse_button:
  case kind::key:
    hold(step.down ? 1.0f : 0.0f);
    break;
  case kind::control:
    s.gamepads.insert(parse_injected_control(step.name).first);
    hold(step.x);
    break;
  case kind::gamepad:
    if (step.down) {
      s.gamepads.insert(step.ms);
    } else {
      s.gamepads.erase(step.ms);
      std::erase_if(s.controls, [&](const auto& held) {
        return input_controls::is_valid_control("gamepad", parse_injected_control(held.first).second) &&
            parse_injected_control(held.first).first == step.ms;
      });
    }
    break;
  case kind::action:
    s.actions[step.name] = step.action;
    break;
  case kind::action_clear:
    s.actions.erase(step.name);
    break;
  case kind::gesture:
    s.gestures[step.name] = step.gesture_value;
    break;
  case kind::touch:
    if (step.down)
      s.fingers[step.ms] = {step.x, step.y};
    else
      s.fingers.erase(step.ms);
    break;
  case kind::release_all: {
    std::set<int> gamepads = std::move(s.gamepads);
    s = {};
    s.gamepads = std::move(gamepads);
    break;
  }
  case kind::wait:
  case kind::wheel:
  case kind::text:
    break;
  }
}

} // namespace

std::future<void> input_injector::submit(std::vector<injected_step> steps) {
  auto done = std::make_shared<std::promise<void>>();
  auto future = done->get_future();
  data_.withWLock([&](data& d) {
    for (auto& s : steps)
      d.queue.push_back({std::move(s), nullptr});
    d.queue.push_back({{}, std::move(done)});
  });
  return future;
}

void input_injector::cancel() {
  data_.withWLock([](data& d) {
    for (auto& e : d.queue)
      if (e.done)
        e.done->set_value();
    d.queue.clear();
    d.wait_until.reset();
    injected_step release;
    release.what = injected_step::kind::release_all;
    d.queue.push_back({release, nullptr});
  });
}

std::vector<injected_step> input_injector::next_frame(clock::time_point now) {
  std::vector<injected_step> out;
  data_.withWLock([&](data& d) {
    d.state.gestures.clear();
    while (!d.queue.empty()) {
      entry& e = d.queue.front();
      if (e.done) { // everything before it was in an earlier frame
        e.done->set_value();
        d.queue.pop_front();
        continue;
      }
      if (e.step.what == injected_step::kind::wait) {
        if (!d.wait_until)
          d.wait_until = now + std::chrono::milliseconds{e.step.ms};
        if (now < *d.wait_until)
          return;
        d.wait_until.reset();
        d.queue.pop_front();
        continue;
      }
      apply(d.state, e.step);
      out.push_back(std::move(e.step));
      d.queue.pop_front();
      return;
    }
  });
  return out;
}

injected_state input_injector::state() const {
  return data_.withRLock([](const data& d) { return d.state; });
}

bool input_injector::busy() const {
  return data_.withRLock([](const data& d) {
    return !d.queue.empty() || !d.state.controls.empty() || !d.state.actions.empty() ||
        !d.state.fingers.empty();
  });
}

void input_injector::yield_mouse() {
  data_.withWLock([](data& d) {
    if (d.queue.empty() && d.state.controls.empty())
      d.state.mouse.reset();
  });
}

const std::vector<std::string>& injectable_keys() {
  static const std::vector<std::string> names = [] {
    std::vector<std::string> out;
    for (char c = 'a'; c <= 'z'; ++c)
      out.emplace_back(1, c);
    for (char c = '0'; c <= '9'; ++c)
      out.emplace_back(1, c);
    for (int i = 1; i <= 12; ++i)
      out.push_back("f" + std::to_string(i));
    for (const char* name : {"space", "enter", "escape", "tab", "backspace", "up", "down", "left", "right",
             "left_shift", "right_shift", "left_ctrl", "right_ctrl", "left_alt", "right_alt",
             // Not bindable in input maps, but the editor and text fields use them.
             "delete", "insert", "home", "end", "page_up", "page_down", "minus", "equal", "comma", "period", "slash",
             "backslash", "semicolon", "apostrophe", "left_bracket", "right_bracket", "grave"})
      out.emplace_back(name);
    return out;
  }();
  return names;
}

bool is_injectable_key(const std::string& name) {
  const auto& names = injectable_keys();
  return std::find(names.begin(), names.end(), name) != names.end();
}

std::string injected_control_name(int gamepad, const std::string& control) {
  return gamepad == 1 ? control : "gamepad" + std::to_string(gamepad) + "/" + control;
}

std::pair<int, std::string> parse_injected_control(const std::string& name) {
  // One digit: kMaxGamepads is below 10.
  constexpr std::string_view prefix = "gamepad";
  if (name.size() > prefix.size() + 2 && name.compare(0, prefix.size(), prefix) == 0 &&
      name[prefix.size() + 1] == '/')
    return {name[prefix.size()] - '0', name.substr(prefix.size() + 2)};
  return {1, name};
}

std::string injected_action_name(const std::string& path, int player) {
  return player == 0 ? path : path + "#" + std::to_string(player);
}

} // namespace bdg::genie
