// MIT License © 2026 Binary Dice Games
/// @file touch_overlay.cpp
#include "src/input/touch_overlay.hpp"

#include "src/config/config.hpp"

#include <algorithm>
#include <cmath>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

constexpr float kStickDeadzone = 0.15f;
/// Fingers are not precise: a control takes them a little outside its edge.
constexpr float kReach = 1.2f;
/// The same for the UI's controls, as a part of their short side.
constexpr float kTargetReach = 0.1f;

/// A number, written with a decimal point or without.
float number(const dynamic& d, key_t key, float dflt) {
  const field* f = d.findField(key);
  if (!f)
    return dflt;
  if (const auto* i = f->get<int32_t>())
    return static_cast<float>(*i);
  const float v = d.get_as<float>(key, dflt);
  return std::isfinite(v) ? v : dflt;
}

void read_controls(const dynamic& settings, key_t group, bool stick, std::vector<touch_control>& out) {
  const auto* entries = settings.findField<dynamic_ptr>(group);
  if (!entries || !*entries)
    return;
  (*entries)->forEach([&](key_t, const field& f) {
    const auto* entry = f.get<dynamic_ptr>();
    if (!entry || !*entry)
      return; // null removes a control that the project's settings define
    const dynamic& d = **entry;
    touch_control c;
    c.stick = stick;
    c.action = d.get_as<std::string>("action"_key, std::string{});
    if (c.action.empty())
      return;
    c.label = d.get_as<std::string>("label"_key, std::string{});
    const std::string corner =
        d.get_as<std::string>("corner"_key, stick ? std::string{"bottom_left"} : std::string{"bottom_right"});
    c.right = corner == "bottom_right" || corner == "top_right";
    c.top = corner == "top_left" || corner == "top_right";
    c.size = std::clamp(number(d, "size"_key, stick ? 0.34f : 0.17f), 0.02f, 1.0f);
    c.offset = {number(d, "x"_key, stick ? 0.27f : 0.17f), number(d, "y"_key, stick ? 0.27f : 0.17f)};
    c.value = number(d, "value"_key, 1.0f);
    out.push_back(std::move(c));
  });
}

} // namespace

touch_overlay::touch_overlay(const dynamic& settings) {
  read_controls(settings, "sticks"_key, true, controls_);
  read_controls(settings, "buttons"_key, false, controls_);
  held_.resize(controls_.size());
  opacity_ = std::clamp(number(settings, "opacity"_key, opacity_), 0.0f, 1.0f);
  scale_ = std::clamp(number(settings, "scale"_key, scale_), 0.25f, 4.0f);
}

std::shared_ptr<touch_overlay> touch_overlay::from_config() {
  if (!config::get_as<bool>("controls.overlay", false))
    return nullptr;
  auto out = std::make_shared<touch_overlay>(**config::root().findField<dynamic_ptr>("controls"_key));
  return out->controls().empty() ? nullptr : out;
}

void touch_overlay::set_shown(size_t control, bool shown) {
  held_[control].shown = shown;
}

void touch_overlay::set_view(const touch_view& view) {
  view_ = view;
  on_screen_ = view.window.x > 0.0f && view.window.y > 0.0f;
}

touch_overlay::placed touch_overlay::place(size_t control) const {
  const touch_control& c = controls_[control];
  const vec2 lo = view_.area.min, hi = view_.area.max;
  const float unit = std::min(hi.x - lo.x, hi.y - lo.y) * scale_;
  placed out;
  out.radius = c.size * unit * 0.5f;
  out.center = {c.right ? hi.x - c.offset.x * unit : lo.x + c.offset.x * unit,
      c.top ? lo.y + c.offset.y * unit : hi.y - c.offset.y * unit};
  out.knob = held_[control].knob;
  out.held = held_[control].finger.has_value();
  return out;
}

bool touch_overlay::taken(uint64_t finger) const {
  return std::any_of(held_.begin(), held_.end(), [&](const hold& h) { return h.finger == finger; }) ||
      std::any_of(target_holds_.begin(), target_holds_.end(), [&](const auto& h) { return h.second.finger == finger; });
}

bool touch_overlay::any_held() const {
  return !target_holds_.empty() ||
      std::any_of(held_.begin(), held_.end(), [](const hold& h) { return h.finger.has_value(); });
}

// ── The game UI's controls ──────────────────────────────────────────────────

void touch_overlay::set_targets(std::vector<touch_target> targets, vec2 window) {
  targets_ = std::move(targets);
  target_window_ = window;
  targets_on_screen_ = window.x > 0.0f && window.y > 0.0f;
}

std::optional<touch_hold> touch_overlay::held_target(uint32_t id) const {
  const auto it = target_holds_.find(id);
  return it == target_holds_.end() ? std::nullopt : std::optional<touch_hold>{it->second.state};
}

void touch_overlay::follow(const touch_target& target, vec2 point, touch_hold& hold) const {
  if (!target.stick || target.travel <= 0.0f)
    return;
  if (!target.floating)
    hold.center = target.center;
  vec2 knob = (point - hold.center) / target.travel;
  if (target.axes == touch_axes::horizontal)
    knob.y = 0.0f;
  else if (target.axes == touch_axes::vertical)
    knob.x = 0.0f;
  const float length = std::hypot(knob.x, knob.y);
  hold.knob = length > 1.0f ? knob / length : knob;
}

/// The control a finger that goes down at @p point takes: the front one under
/// it, else the closest one just beside it.
const touch_target* touch_overlay::target_at(vec2 point) const {
  for (auto it = targets_.rbegin(); it != targets_.rend(); ++it)
    if (it->area.contains(point))
      return it->action.empty() ? nullptr : &*it;
  const touch_target* best = nullptr;
  float best_distance = 0.0f;
  for (const touch_target& t : targets_) {
    const float dx = std::max({t.area.min.x - point.x, 0.0f, point.x - t.area.max.x});
    const float dy = std::max({t.area.min.y - point.y, 0.0f, point.y - t.area.max.y});
    const float distance = std::hypot(dx, dy);
    const float reach = kTargetReach * std::min(t.area.max.x - t.area.min.x, t.area.max.y - t.area.min.y);
    if (!t.action.empty() && distance <= reach && (!best || distance < best_distance)) {
      best = &t;
      best_distance = distance;
    }
  }
  return best;
}

void touch_overlay::update_targets(const std::vector<touch_point>& touches, bool active) {
  if (!active) {
    target_holds_.clear();
    return;
  }
  const auto pixels = [&](const touch_point& t) { return vec2{t.x * target_window_.x, t.y * target_window_.y}; };
  std::erase_if(target_holds_, [&](auto& entry) {
    auto& [id, h] = entry;
    const auto finger = std::find_if(touches.begin(), touches.end(), [&](const auto& t) { return t.id == h.finger; });
    const auto target = std::find_if(
        targets_.begin(), targets_.end(), [&](const auto& t) { return t.id == id && !t.action.empty(); });
    if (finger == touches.end() || target == targets_.end())
      return true;
    follow(*target, pixels(*finger), h.state);
    return false;
  });
  for (const touch_point& t : touches) {
    if (std::find(known_.begin(), known_.end(), t.id) != known_.end() || taken(t.id))
      continue;
    const vec2 point = pixels(t);
    const touch_target* target = target_at(point);
    if (!target || target_holds_.count(target->id) != 0)
      continue;
    target_hold h{t.id, {target->floating ? point : target->center, {0.0f, 0.0f}}};
    follow(*target, point, h.state);
    target_holds_.emplace(target->id, h);
  }
}

void touch_overlay::follow(size_t control, vec2 point) {
  if (!controls_[control].stick)
    return;
  const placed at = place(control);
  if (at.radius <= 0.0f)
    return;
  vec2 knob{(point.x - at.center.x) / at.radius, (point.y - at.center.y) / at.radius};
  const float length = std::hypot(knob.x, knob.y);
  if (length > 1.0f)
    knob = {knob.x / length, knob.y / length};
  held_[control].knob = knob;
}

void touch_overlay::update(std::vector<touch_point>& touches, bool enabled) {
  const bool active = enabled && on_screen_;
  on_screen_ = false;
  const auto find = [&](uint64_t id) {
    return std::find_if(touches.begin(), touches.end(), [&](const touch_point& t) { return t.id == id; });
  };
  const auto pixels = [&](const touch_point& t) { return vec2{t.x * view_.window.x, t.y * view_.window.y}; };

  for (size_t i = 0; i < held_.size(); ++i) {
    hold& h = held_[i];
    if (!h.finger)
      continue;
    const auto it = find(*h.finger);
    if (it == touches.end() || !active || !h.shown) {
      h.finger.reset();
      h.knob = {0.0f, 0.0f};
    } else {
      follow(i, pixels(*it));
    }
  }

  for (const touch_point& t : touches) {
    if (std::find(known_.begin(), known_.end(), t.id) != known_.end())
      continue; // only a finger that goes down on a control takes it
    if (!active)
      continue;
    const vec2 point = pixels(t);
    std::optional<size_t> best;
    float best_distance = kReach;
    for (size_t i = 0; i < controls_.size(); ++i) {
      const placed at = place(i);
      if (!held_[i].shown || held_[i].finger || at.radius <= 0.0f)
        continue;
      const float distance = std::hypot(point.x - at.center.x, point.y - at.center.y) / at.radius;
      if (distance <= best_distance) {
        best = i;
        best_distance = distance;
      }
    }
    if (best) {
      held_[*best].finger = t.id;
      follow(*best, point);
    }
  }

  update_targets(touches, enabled && targets_on_screen_);
  targets_on_screen_ = false;

  update_pointer(touches);
  known_.clear();
  for (const touch_point& t : touches)
    known_.push_back(t.id);
  touches.erase(
      std::remove_if(touches.begin(), touches.end(), [&](const touch_point& t) { return taken(t.id); }), touches.end());
}

/// Which finger is the mouse, after the controls took theirs.
void touch_overlay::update_pointer(const std::vector<touch_point>& touches) {
  const auto find = [&](uint64_t id) {
    return std::find_if(touches.begin(), touches.end(), [&](const touch_point& t) { return t.id == id; });
  };
  const auto fresh = [&](const touch_point& t) {
    return std::find(known_.begin(), known_.end(), t.id) == known_.end();
  };
  const vec2 window = target_window_.x > 0.0f ? target_window_ : view_.window;
  const auto pixels = [&](const touch_point& t) { return vec2{t.x * window.x, t.y * window.y}; };

  // The mouse button goes up in the frame its finger lifts: still ours then.
  bool owned = false;
  if (pointer_ && find(*pointer_) == touches.end()) {
    owned = pointer_muted_;
    pointer_.reset();
    pointer_muted_ = false;
  }

  const bool lifted = stand_in_ && !stand_in_->down; // told last frame
  if (lifted)
    stand_in_.reset();
  if (stand_in_) {
    const auto it = find(stand_in_finger_);
    stand_in_->pressed = false;
    if (it == touches.end())
      stand_in_->down = false;
    else
      stand_in_->at = pixels(*it);
  }

  if (!pointer_) // SDL's rule: the first finger down while none is
    if (const auto it = std::find_if(touches.begin(), touches.end(), fresh); it != touches.end()) {
      pointer_ = it->id;
      pointer_muted_ = stand_in_.has_value(); // there is one mouse at a time
    }
  // For good: a control that goes away must not turn its finger into a click.
  if (pointer_ && taken(*pointer_))
    pointer_muted_ = true;
  owns_pointer_ = owned || pointer_muted_;

  if (pointer_muted_ && !stand_in_)
    for (const touch_point& t : touches)
      if (t.id != *pointer_ && fresh(t) && !taken(t.id)) {
        stand_in_finger_ = t.id;
        stand_in_ = touch_pointer{pixels(t), true, true};
        break;
      }
}

std::optional<touch_action> touch_overlay::action(const std::string& map, const std::string& name) const {
  std::optional<touch_action> out;
  const auto hold = [&](const std::string& path) {
    if (path != name && path != map + "/" + name)
      return false;
    if (!out)
      out.emplace();
    return true;
  };
  const auto add_stick = [&](vec2 knob, float deadzone) {
    if (std::hypot(knob.x, knob.y) >= deadzone) {
      out->x += knob.x;
      out->y += knob.y;
    }
  };
  const auto add_button = [&](float value) {
    out->pressed = true;
    out->x += value;
  };
  for (size_t i = 0; i < controls_.size(); ++i) {
    const touch_control& c = controls_[i];
    if (!held_[i].finger || !hold(c.action))
      continue;
    if (c.stick)
      add_stick(held_[i].knob, kStickDeadzone);
    else
      add_button(c.value);
  }
  for (const touch_target& t : targets_) {
    const auto held = target_holds_.find(t.id);
    if (held == target_holds_.end() || t.action.empty() || !hold(t.action))
      continue;
    if (t.stick)
      add_stick(held->second.state.knob, t.deadzone);
    else
      add_button(t.value);
  }
  return out;
}

} // namespace bdg::genie
