// MIT License © 2026 Binary Dice Games
/**
 * @file ui_manager_touch.cpp
 * @brief genie::ui_manager -- the touch controls of the game UI
 *        (spec/44_game_ui/DESIGN.md section 6.15): when they show, where
 *        they are for the fingers, and what they look like while held.
 */
#include "src/game_ui/ui_manager.hpp"
#include "src/game_ui/ui_manager_detail.hpp"
#include "src/game_ui/ui_touch_controls.hpp"

#include "src/input/input_manager.hpp"
#include "src/platform/platform.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/scene.hpp"

#include <algorithm>
#include <optional>
#include <utility>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;
using namespace ui_detail;

namespace {

/// The box around the four corners of @p r after @p map.
template <typename Map>
rect bounds(const rect& r, Map&& map) {
  rect out{map(r.min), map(r.min)};
  for (const vec2 corner : {vec2{r.max.x, r.min.y}, r.max, vec2{r.min.x, r.max.y}}) {
    const vec2 p = map(corner);
    out.min = {std::min(out.min.x, p.x), std::min(out.min.y, p.y)};
    out.max = {std::max(out.max.x, p.x), std::max(out.max.y, p.y)};
  }
  return out;
}

float short_side(const rect& r) {
  return std::min(r.max.x - r.min.x, r.max.y - r.min.y);
}

} // namespace

void ui_manager::show_touch_controls(scene& sc) {
  if (!running_)
    return;
  const bool asked = !input_ || input_->touch_controls_visible();
  const input_device device = input_ ? input_->last_device() : input_device::keyboard_mouse;
  const bool touch = device == input_device::touch || (platform::current().touch && device != input_device::gamepad) ||
      (input_ && input_->touch_has_player());
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    lyr.for_each_component<ui_touch_controls_component>(
        "UiTouchControlsComponent"_key, [&](object& obj, ui_touch_controls_component& group) {
          const bool covered = top_panel_ != 0 && !is_under(obj, top_panel_);
          set_visible(obj, asked && !covered && (touch || group.always()));
        });
  });
}

void ui_manager::sync_touch_controls(scene& sc, const view_2d& base, const element_list& back_to_front) {
  const bool any = std::any_of(back_to_front.begin(), back_to_front.end(), [](const ui_element_ref& e) {
    return dynamic_cast<ui_touch_control*>(e.widget) != nullptr;
  });
  if (!any || !input_)
    return; // a frame without targets lets go of every finger
  touch_overlay& overlay = input_->require_touch_overlay();
  const vec2 origin = window_ ? window_->min : vec2{0.0f, 0.0f};

  std::vector<touch_target> targets;
  for (const ui_element_ref& e : back_to_front) {
    if (!e.widget && !e.rect->blocks_input())
      continue;
    const view_2d view = layer_view(base, *e.lyr);
    const auto to_window = [&](const object& obj) {
      return [&view, origin, to_layer = obj.world_transform()](vec2 p) {
        return view.to_screen(to_layer.apply(p)) - origin;
      };
    };
    touch_target t;
    t.id = e.obj->id().id;
    t.area = bounds(e.rect->laid_out_rect(), to_window(*e.obj));
    if (const rect* clip = clip_of(sc, *e.obj)) {
      const rect box = bounds(*clip, [&](vec2 p) { return view.to_screen(p) - origin; });
      t.area.min = {std::max(t.area.min.x, box.min.x), std::max(t.area.min.y, box.min.y)};
      t.area.max = {std::min(t.area.max.x, box.max.x), std::min(t.area.max.y, box.max.y)};
    }
    if (t.area.min.x >= t.area.max.x || t.area.min.y >= t.area.max.y)
      continue;

    auto* control = dynamic_cast<ui_touch_control*>(e.widget);
    if (!control) {
      targets.push_back(std::move(t)); // covers the controls behind it
      continue;
    }
    control->usable = input_->has_enabled_action(control->action());
    const bool was_held = std::exchange(control->held, false);
    std::optional<touch_hold> held;
    if (control->usable && control->interactable())
      held = overlay.held_target(t.id);
    control->held = held.has_value();
    if (control->held && !was_held)
      play(*control, "press_sound");

    if (auto* button = dynamic_cast<ui_touch_button_component*>(control))
      t.value = button->value();
    if (auto* stick = dynamic_cast<ui_touch_stick_component*>(control)) {
      object* base_obj = ref_field(sc, *stick, "base"_key);
      auto* base_rect = base_obj ? comp_of<ui_rect_component>(*base_obj, "UiRectComponent"_key) : nullptr;
      if (!base_rect) {
        base_obj = e.obj;
        base_rect = e.rect;
      }
      const rect box = base_rect->laid_out_rect();
      const vec2 middle = (box.min + box.max) * 0.5f;
      const float travel = stick->travel() * short_side(box) * 0.5f; // in the base's units
      t.stick = true;
      t.center = to_window(*base_obj)(middle);
      t.travel = stick->travel() * short_side(bounds(box, to_window(*base_obj))) * 0.5f;
      t.deadzone = stick->dead_zone();
      t.floating = stick->floating() && base_obj != e.obj;
      t.axes = stick->axes();

      // Like scroll contents: the layout pass adds these to the placements.
      const auto shift = [&](object* obj, vec2 by) {
        if (obj && (by.x != 0.0f || by.y != 0.0f))
          layout_offsets_[obj] = by;
        else if (obj)
          layout_offsets_.erase(obj);
      };
      vec2 moved{0.0f, 0.0f};
      if (held && t.floating) {
        const auto to_stick = e.obj->world_transform().inverse();
        const vec2 at = to_stick.apply(view.to_world(held->center + origin));
        vec2 now = to_stick.apply(base_obj->world_transform().apply(middle));
        if (const auto it = layout_offsets_.find(base_obj); it != layout_offsets_.end())
          now = now - it->second;
        moved = at - now;
      }
      if (base_obj != e.obj)
        shift(base_obj, moved);
      shift(ref_field(sc, *stick, "knob"_key), held ? held->knob * travel : vec2{0.0f, 0.0f});
    }
    if (control->usable && control->interactable())
      t.action = control->action();
    targets.push_back(std::move(t));
  }
  if (window_)
    overlay.set_targets(std::move(targets), window_->max - window_->min);
}

} // namespace bdg::genie
