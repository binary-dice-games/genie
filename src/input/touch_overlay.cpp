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
  return std::any_of(held_.begin(), held_.end(), [&](const hold& h) { return h.finger == finger; });
}

bool touch_overlay::any_held() const {
  return std::any_of(held_.begin(), held_.end(), [](const hold& h) { return h.finger.has_value(); });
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

  // The mouse button goes up in the frame its finger lifts: still ours then.
  const bool owned_pointer = pointer_ && taken(*pointer_);
  bool pointer_lifted = false;
  if (pointer_ && find(*pointer_) == touches.end()) {
    pointer_.reset();
    pointer_lifted = true;
  }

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
    if (!pointer_)
      pointer_ = t.id; // SDL's rule: the first finger down while none is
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

  known_.clear();
  for (const touch_point& t : touches)
    known_.push_back(t.id);
  owns_pointer_ = (pointer_ && taken(*pointer_)) || (owned_pointer && pointer_lifted);
  touches.erase(
      std::remove_if(touches.begin(), touches.end(), [&](const touch_point& t) { return taken(t.id); }), touches.end());
}

std::optional<touch_action> touch_overlay::action(const std::string& map, const std::string& name) const {
  std::optional<touch_action> out;
  for (size_t i = 0; i < controls_.size(); ++i) {
    const touch_control& c = controls_[i];
    if (!held_[i].finger || (c.action != name && c.action != map + "/" + name))
      continue;
    if (!out)
      out.emplace();
    if (c.stick) {
      const vec2 knob = held_[i].knob;
      if (std::hypot(knob.x, knob.y) >= kStickDeadzone) {
        out->x += knob.x;
        out->y += knob.y;
      }
    } else {
      out->pressed = true;
      out->x += c.value;
    }
  }
  return out;
}

} // namespace bdg::genie
