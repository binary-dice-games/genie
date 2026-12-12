// MIT License © 2026 Binary Dice Games
/**
 * @file ui_navigation.cpp
 * @brief Game UI navigation helpers (spec/44_game_ui/DESIGN.md section 5.6).
 */
#include "src/game_ui/ui_navigation.hpp"

#include "src/baked/baked_input_map.hpp"
#include "src/input/input_config.hpp"
#include "src/input/input_manager.hpp"

#include <cmath>
#include <limits>

namespace bdg::genie {

namespace {

constexpr float kRepeatDelay = 0.4f;
constexpr float kRepeatRate = 0.1f;
constexpr float kNavThreshold = 0.5f;

} // namespace

vec2 ui_nav_vector(ui_nav_dir dir) {
  switch (dir) {
  case ui_nav_dir::up:
    return {0.0f, -1.0f};
  case ui_nav_dir::down:
    return {0.0f, 1.0f};
  case ui_nav_dir::left:
    return {-1.0f, 0.0f};
  case ui_nav_dir::right:
    break;
  }
  return {1.0f, 0.0f};
}

std::optional<ui_nav_dir> ui_nav_direction(vec2 v) {
  const float ax = std::fabs(v.x);
  const float ay = std::fabs(v.y);
  if (ax < kNavThreshold && ay < kNavThreshold)
    return std::nullopt;
  if (ax >= ay)
    return v.x > 0.0f ? ui_nav_dir::right : ui_nav_dir::left;
  return v.y > 0.0f ? ui_nav_dir::down : ui_nav_dir::up;
}

std::optional<ui_nav_dir> ui_nav_repeater::update(std::optional<ui_nav_dir> held, float dt) {
  if (!held) {
    held_.reset();
    return std::nullopt;
  }
  if (held_ != held) {
    held_ = held;
    until_next_ = kRepeatDelay;
    return held;
  }
  until_next_ -= dt;
  if (until_next_ > 0.0f)
    return std::nullopt;
  until_next_ += kRepeatRate;
  if (until_next_ <= 0.0f) // a long frame: one step, not a burst
    until_next_ = kRepeatRate;
  return held;
}

std::optional<std::uint32_t> ui_pick_neighbour(vec2 from, ui_nav_dir dir,
                                               const std::vector<ui_nav_candidate>& candidates,
                                               std::uint32_t from_id) {
  const vec2 u = ui_nav_vector(dir);
  std::optional<std::uint32_t> best;
  float best_score = std::numeric_limits<float>::max();
  for (const ui_nav_candidate& c : candidates) {
    if (from_id != 0 && c.id == from_id)
      continue;
    const vec2 d{c.centre.x - from.x, c.centre.y - from.y};
    const float along = d.x * u.x + d.y * u.y;
    const float perp = std::fabs(d.x * u.y - d.y * u.x);
    if (along <= 1e-4f || perp > along) // outside the 90-degree cone
      continue;
    const float score = std::sqrt(d.x * d.x + d.y * d.y) + 2.0f * perp;
    if (score < best_score) {
      best_score = score;
      best = c.id;
    }
  }
  return best;
}

input_action_map_ptr make_builtin_ui_action_map() {
  using baked::input_action_record;
  using baked::input_binding_record;
  baked::input_map_record map;
  map.name = "UI";
  auto button = [&](const char* name, std::vector<input_binding_record> bindings) {
    input_action_record a;
    a.name = name;
    a.bindings = std::move(bindings);
    map.actions.push_back(std::move(a));
  };
  auto key = [](const char* control, const char* role = "none") {
    return input_binding_record{"keyboard", control, role, 1.0f};
  };
  auto pad = [](const char* control, const char* role = "none") {
    return input_binding_record{"gamepad", control, role, 1.0f};
  };
  input_action_record navigate;
  navigate.name = "ui_navigate";
  navigate.kind = "axis2d";
  navigate.deadzone = 0.25f;
  navigate.bindings = {key("up", "negative_y"), key("down", "positive_y"), key("left", "negative_x"),
      key("right", "positive_x"), key("w", "negative_y"), key("s", "positive_y"), key("a", "negative_x"),
      key("d", "positive_x"), pad("dpad_up", "negative_y"), pad("dpad_down", "positive_y"),
      pad("dpad_left", "negative_x"), pad("dpad_right", "positive_x"), pad("left_stick_x", "x"),
      pad("left_stick_y", "y")};
  map.actions.push_back(std::move(navigate));
  input_action_record scroll;
  scroll.name = "ui_scroll";
  scroll.kind = "axis2d";
  scroll.deadzone = 0.25f;
  scroll.bindings = {pad("right_stick_x", "x"), pad("right_stick_y", "y")};
  map.actions.push_back(std::move(scroll));
  button("ui_submit", {key("enter"), key("space"), pad("button_south")});
  button("ui_cancel", {key("escape"), pad("button_east")});
  button("ui_page_prev", {key("q"), pad("left_shoulder")});
  button("ui_page_next", {key("e"), pad("right_shoulder")});
  button("ui_focus_next", {key("tab")});
  return build_action_map(map);
}

void install_builtin_ui_action_map(input_manager& input) {
  input.add_action_map(make_builtin_ui_action_map());
  input.enable_action_map("UI");
}

ui_nav_input read_ui_nav_input(const input_manager& input) {
  ui_nav_input nav;
  nav.navigate = input.action_value2d("ui_navigate");
  nav.submit = input.action_pressed("ui_submit");
  nav.cancel = input.action_pressed("ui_cancel");
  nav.page_prev = input.action_pressed("ui_page_prev");
  nav.page_next = input.action_pressed("ui_page_next");
  nav.focus_next = input.action_pressed("ui_focus_next");
  nav.scroll = input.action_value2d("ui_scroll");
  return nav;
}

} // namespace bdg::genie
