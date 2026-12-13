// MIT License © 2026 Binary Dice Games
/**
 * @file ui_manager_widgets.cpp
 * @brief ui_manager: scroll views, dropdowns, text inputs, input prompts
 *        and tooltips (spec/44_game_ui/DESIGN.md sections 5.7, 6.5, 6.8,
 *        6.10, 6.12, 6.13).
 */
#include "src/game_ui/ui_complex_widgets.hpp"
#include "src/game_ui/ui_manager.hpp"
#include "src/game_ui/ui_manager_detail.hpp"

#include "src/input/input_manager.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/rmi/shared/ids.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/text_component.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;
using namespace ui_detail;

namespace {

/// `ui.drag_threshold` (DESIGN 5.7): canvas units a press moves before a
/// scroll view takes it from the widget under it.
constexpr float kDragThreshold = 10.0f;
/// Time constant of animated scrolls (scroll_to, follow focus, snap).
constexpr float kScrollAnimTime = 0.08f;
/// Right-stick scroll speed at full tilt, in wheel notches per second.
constexpr float kStickNotchesPerSecond = 20.0f;
/// Caret blink half-period.
constexpr float kBlink = 0.5f;
constexpr float kCaretWidth = 2.0f;

float axis(vec2 v, int a) {
  return a == 0 ? v.x : v.y;
}

float& axis_ref(vec2& v, int a) {
  return a == 0 ? v.x : v.y;
}

rect rect_local(object& obj) {
  auto* rc = comp_of<ui_rect_component>(obj, "UiRectComponent"_key);
  return rc ? rc->laid_out_rect() : rect{};
}

/// @p obj's rect as an axis-aligned box in @p space's local coordinates.
rect box_in(object& obj, object& space) {
  const rect r = rect_local(obj);
  const transform2d to_space = transform2d::compose(space.world_transform().inverse(), obj.world_transform());
  rect out{{1e30f, 1e30f}, {-1e30f, -1e30f}};
  for (const vec2 c : {r.min, r.max, vec2{r.min.x, r.max.y}, vec2{r.max.x, r.min.y}}) {
    const vec2 p = to_space.apply(c);
    out.min = {std::min(out.min.x, p.x), std::min(out.min.y, p.y)};
    out.max = {std::max(out.max.x, p.x), std::max(out.max.y, p.y)};
  }
  return out;
}

layer* owning_layer(const object& obj) {
  auto ud = std::dynamic_pointer_cast<object_parent>(obj.getUserdata());
  return ud ? ud->owning_layer : nullptr;
}

/// The child of @p parent named @p name, if any.
object* child_named(object& parent, const std::string& name) {
  for (object* c : ordered_children(parent))
    if (c->get_as<std::string>("name"_key, std::string{}) == name)
      return c;
  return nullptr;
}

/// Gives @p obj and its descendants fresh ids (dropdown item clones).
void fresh_ids(object& obj) {
  obj["id"_key] = rmi::shared::generate_id();
  if (auto* cf = obj.findField<dynamic_ptr>("children"_key); cf && *cf)
    (*cf)->forEachChild<object>([](key_t, object& child) { fresh_ids(child); });
}

/// Removes @p child (a runtime-created object) from @p parent.
void remove_child(object& parent, object& child) {
  key_t found{0U};
  if (auto* cf = parent.findField<dynamic_ptr>("children"_key); cf && *cf)
    (*cf)->forEachChild<object>([&](key_t k, object& c) {
      if (&c == &child)
        found = k;
    });
  if (!found.id)
    return;
  if (layer* lyr = owning_layer(child))
    lyr->remove_subtree(child);
  remove_collection_entry(parent, "children"_key, found);
}

/// A solid quad under @p parent, created at run time when missing (the
/// text input caret and selection).
object& ensure_quad(object& parent, const std::string& name) {
  if (object* existing = child_named(parent, name))
    return *existing;
  auto obj = object::create(name);
  obj->set_component("PoseComponent"_key,
      dynamic_ptr{dynamic::instantiate<pose_component>("genie"_key, "PoseComponent"_key)});
  obj->set_component("SpriteComponent"_key,
      dynamic_ptr{dynamic::instantiate<sprite_component>("genie"_key, "SpriteComponent"_key)});
  (*obj)["sibling_order"_key] = int32_t{1000000};
  (*obj)["visible"_key] = false;
  object& ref = *obj;
  parent.add_child(obj->id(), dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  return ref;
}

void place_quad(object& quad, vec2 top_left, vec2 size, const color4& color) {
  if (auto* pose = comp_of<pose_component>(quad, "PoseComponent"_key)) {
    const vec2 now = read_vec2_or(pose->findField("position"_key), {0.0f, 0.0f});
    if (std::fabs(now.x - top_left.x) > 1e-4f || std::fabs(now.y - top_left.y) > 1e-4f)
      pose->set_position(top_left.x, top_left.y);
  }
  if (auto* mesh = comp_of<sprite_component>(quad, "SpriteComponent"_key)) {
    mesh->set_box(size.x, size.y, {0.0f, 0.0f});
    const color4 c = mesh->color();
    if (std::fabs(c.r - color.r) + std::fabs(c.g - color.g) + std::fabs(c.b - color.b) + std::fabs(c.a - color.a) >
        1e-4f)
      (*mesh)["color"_key] = std::vector<float>{color.r, color.g, color.b, color.a};
  }
}

object* label_of(scene& sc, object& obj, const ui_interactable& w) {
  object* label = ref(sc, obj, w.label_path());
  return label ? label : first_text_child(obj);
}

/// The text a text input shows (masked; the IME composition at the caret).
std::string shown_text(const ui_text_input_component& input, bool editing) {
  std::string text = input.text();
  if (editing && !input.composition.empty()) {
    const int at = std::clamp(input.edit.caret, 0, ui::utf8_length(text));
    text = ui::utf8_substr(text, 0, at) + input.composition + ui::utf8_substr(text, at, ui::utf8_length(text));
  }
  return ui::display_text(text, input.content_type(), input.mask_char());
}

/// The scroll geometry of one view: its viewport, content and ranges.
struct scroll_geometry {
  object* viewport = nullptr;
  object* content = nullptr;
  rect view;                ///< Viewport-local.
  rect content_box;         ///< The content's placement before the offset (viewport-local).
  ui::scroll_range range[2];
};

} // namespace

// ── Scroll views (DESIGN 6.8) ───────────────────────────────────────────────

namespace {

object* viewport_of(scene& sc, object& obj, const ui_scroll_view_component& sv) {
  object* v = ref_field(sc, obj, sv, "viewport"_key);
  return v ? v : &obj;
}

object* content_of(scene& sc, object& obj, object& viewport, const ui_scroll_view_component& sv) {
  if (object* c = ref_field(sc, obj, sv, "content"_key))
    return c;
  for (object* c : ordered_children(viewport))
    if (c->find_component("UiRectComponent"_key))
      return c;
  return nullptr;
}

/// The geometry of @p obj's scroll view, or none until its content has
/// been laid out with an offset slot (the first frame).
std::optional<scroll_geometry> geometry_of(scene& sc, object& obj, const ui_scroll_view_component& sv,
                                           std::unordered_map<const object*, vec2>& offsets,
                                           const std::unordered_map<const object*, rect>& bases) {
  scroll_geometry g;
  g.viewport = viewport_of(sc, obj, sv);
  g.content = content_of(sc, obj, *g.viewport, sv);
  if (!g.content || parent_of(*g.content) != g.viewport)
    return std::nullopt;
  offsets.try_emplace(g.content, vec2{0.0f, 0.0f}); // the layout records its placement
  auto it = bases.find(g.content);
  if (it == bases.end())
    return std::nullopt;
  g.view = rect_local(*g.viewport);
  g.content_box = it->second;
  for (int a = 0; a < 2; ++a)
    g.range[a] = ui::scroll_range_of(axis(g.view.min, a), axis(g.view.max, a), axis(g.content_box.min, a),
                                     axis(g.content_box.max, a));
  return g;
}

/// Normalized position (x: 0 = left; y: 1 = top) of @p offset.
vec2 normalized(const scroll_geometry& g, vec2 offset) {
  return {1.0f - ui::normalized_of(offset.x, g.range[0]), ui::normalized_of(offset.y, g.range[1])};
}

vec2 offset_for(const scroll_geometry& g, vec2 n) {
  return {ui::offset_of(1.0f - n.x, g.range[0]), ui::offset_of(n.y, g.range[1])};
}

/// @p offset limited to what @p sv's movement allows on axis @p a.
float limit(const ui_scroll_view_component& sv, const scroll_geometry& g, int a, float offset) {
  return sv.movement() == ui::scroll_movement::unrestricted ? offset : g.range[a].clamp(offset);
}

} // namespace

void ui_manager::scroll_input(scene& sc, const view_2d& base, const ui_pointer& pointer, bool pressed,
                              const element_list& all, const ui_nav_input& nav, float dt) {
  scene_panels& ps = *panels_[&sc];
  // The top-most scroll view whose viewport contains the pointer.
  auto view_at = [&](vec2 screen) -> std::pair<object*, layer*> {
    for (auto it = all.rbegin(); it != all.rend(); ++it) {
      auto* sv = comp_of<ui_scroll_view_component>(*it->obj, "UiScrollViewComponent"_key);
      if (!sv)
        continue;
      object* viewport = viewport_of(sc, *it->obj, *sv);
      const vec2 point = layer_view(base, *it->lyr).to_world(screen);
      if (const rect* clip = clip_of(sc, *viewport); clip && !clip->contains(point))
        continue;
      if (rect_local(*viewport).contains(viewport->world_transform().inverse().apply(point)))
        return {it->obj, it->lyr};
    }
    return {nullptr, nullptr};
  };

  if (pressed && pointer.inside) {
    auto [obj, lyr] = view_at(pointer.screen);
    scroll_drag_ = {};
    if (obj) {
      auto* sv = comp_of<ui_scroll_view_component>(*obj, "UiScrollViewComponent"_key);
      object* viewport = viewport_of(sc, *obj, *sv);
      const vec2 local = viewport->world_transform().inverse().apply(layer_view(base, *lyr).to_world(pointer.screen));
      scroll_drag_ = {obj->id().id, lyr, local, local, sv->offset, false};
      sv->velocity = {0.0f, 0.0f};
      sv->target.reset();
    }
  }

  if (scroll_drag_.view) {
    object* obj = ps.find(scroll_drag_.view);
    auto* sv = obj ? comp_of<ui_scroll_view_component>(*obj, "UiScrollViewComponent"_key) : nullptr;
    auto g = sv ? geometry_of(sc, *obj, *sv, layout_offsets_, offset_bases_) : std::nullopt;
    if (!g) {
      scroll_drag_ = {};
    } else if (pointer.down) {
      const vec2 local =
          g->viewport->world_transform().inverse().apply(layer_view(base, *scroll_drag_.lyr).to_world(pointer.screen));
      vec2 delta = local - scroll_drag_.start;
      if (!scroll_drag_.active) {
        float moved = 0.0f;
        for (int a = 0; a < 2; ++a)
          if (sv->allows(a))
            moved = std::max(moved, std::fabs(axis(delta, a)));
        if (moved > kDragThreshold) {
          // A slider, scrollbar or text input keeps its own drag.
          ui_interactable* held = nullptr;
          for (const auto& e : all)
            if (captured_.id && e.obj->id().id == captured_.id)
              held = e.widget;
          if (dynamic_cast<ui_slider_component*>(held) || dynamic_cast<ui_scrollbar_component*>(held) ||
              dynamic_cast<ui_text_input_component*>(held)) {
            scroll_drag_ = {};
          } else {
            if (auto* button = dynamic_cast<ui_button_component*>(held))
              button->set_progress(0.0f);
            captured_ = key_t{0U}; // the press is a scroll now: no click
            scroll_drag_.active = true;
            scroll_drag_.start = local;
            scroll_drag_.start_offset = sv->offset;
            sv->dragging = true;
            delta = {0.0f, 0.0f};
          }
        }
      }
      if (scroll_drag_.active) {
        for (int a = 0; a < 2; ++a) {
          if (!sv->allows(a))
            continue;
          float raw = axis(scroll_drag_.start_offset, a) + axis(delta, a);
          if (sv->movement() == ui::scroll_movement::elastic) {
            const float over = g->range[a].overshoot(raw);
            if (over != 0.0f)
              raw = g->range[a].clamp(raw) + ui::rubber_delta(over, axis(g->view.max, a) - axis(g->view.min, a));
          } else if (sv->movement() == ui::scroll_movement::clamped) {
            raw = g->range[a].clamp(raw);
          }
          const float prev = axis(sv->offset, a);
          axis_ref(sv->offset, a) = raw;
          if (dt > 0.0f) {
            const float instant = (raw - prev) / dt;
            const float k = std::min(1.0f, dt * 10.0f);
            axis_ref(sv->velocity, a) += (instant - axis(sv->velocity, a)) * k;
          }
        }
        scroll_drag_.last = local;
      }
    } else {
      if (scroll_drag_.active) {
        sv->dragging = false;
        sv->settle = sv->snap_children();
        if (!sv->inertia())
          sv->velocity = {0.0f, 0.0f};
      }
      scroll_drag_ = {};
    }
  }

  // Mouse wheel: the scroll view under the pointer.
  auto nudge = [&](object& obj, ui_scroll_view_component& sv, vec2 notches) {
    auto g = geometry_of(sc, obj, sv, layout_offsets_, offset_bases_);
    if (!g)
      return;
    const float step = sv.sensitivity();
    if (sv.vertical())
      sv.offset.y = limit(sv, *g, 1, sv.offset.y + notches.y * step);
    if (sv.horizontal())
      sv.offset.x = limit(sv, *g, 0, sv.offset.x + (sv.vertical() ? -notches.x : notches.y - notches.x) * step);
    sv.velocity = {0.0f, 0.0f};
    sv.target.reset();
    sv.settle = sv.snap_children();
  };
  if (pointer.inside && !scroll_drag_.active && (pointer.wheel.x != 0.0f || pointer.wheel.y != 0.0f))
    if (auto [obj, lyr] = view_at(pointer.screen); obj)
      nudge(*obj, *comp_of<ui_scroll_view_component>(*obj, "UiScrollViewComponent"_key), pointer.wheel);

  // Right stick: the scroll view around the focus, else under the pointer.
  if (std::fabs(nav.scroll.x) > 0.0f || std::fabs(nav.scroll.y) > 0.0f) {
    object* target = nullptr;
    if (object* f = focused_ ? ps.find(focused_) : nullptr)
      for (object* up = parent_of(*f); up && !target; up = parent_of(*up))
        if (up->find_component("UiScrollViewComponent"_key))
          target = up;
    if (!target && pointer.inside)
      target = view_at(pointer.screen).first;
    if (target) {
      const float k = kStickNotchesPerSecond * dt; // stick down/right shows what is below/right
      nudge(*target, *comp_of<ui_scroll_view_component>(*target, "UiScrollViewComponent"_key),
            {nav.scroll.x * k, -nav.scroll.y * k});
    }
  }
}

void ui_manager::reveal(scene& sc, object& item, bool focus) {
  for (object* up = parent_of(item); up; up = parent_of(*up)) {
    auto* sv = comp_of<ui_scroll_view_component>(*up, "UiScrollViewComponent"_key);
    if (!sv)
      continue;
    if (focus && !sv->follow_focus())
      return;
    auto g = geometry_of(sc, *up, *sv, layout_offsets_, offset_bases_);
    if (!g)
      return;
    // The item in the content's space, then where it sits at offset 0.
    const rect in_content = box_in(item, *g->content);
    const vec2 shift = g->content_box.min - rect_local(*g->content).min;
    vec2 target = sv->target ? *sv->target : sv->offset;
    for (int a = 0; a < 2; ++a) {
      if (!sv->allows(a))
        continue;
      const float lo = axis(in_content.min, a) + axis(shift, a) + axis(target, a);
      const float hi = axis(in_content.max, a) + axis(shift, a) + axis(target, a);
      axis_ref(target, a) =
          limit(*sv, *g, a, axis(target, a) + ui::reveal_delta(axis(g->view.min, a), axis(g->view.max, a), lo, hi));
    }
    sv->target = target;
    sv->velocity = {0.0f, 0.0f};
    return; // the nearest scroll view only
  }
}

void ui_manager::sync_scroll_views(scene& sc, float dt) {
  scene_panels& ps = *panels_[&sc];

  // Follow focus (gamepad and keyboard menus).
  if (focused_ != last_focused_) {
    last_focused_ = focused_;
    if (object* f = focused_ && focus_visible_ ? ps.find(focused_) : nullptr)
      reveal(sc, *f, true);
  }

  for (object* obj : ps.ordered) {
    auto* sv = comp_of<ui_scroll_view_component>(*obj, "UiScrollViewComponent"_key);
    if (!sv || !visible_in_tree(*obj))
      continue;
    auto g = geometry_of(sc, *obj, *sv, layout_offsets_, offset_bases_);
    if (!g)
      continue;

    // Outside writes and requests.
    const vec2 field_n = sv->normalized_position();
    const bool first = !sv->applied_normalized;
    if (first || std::fabs(field_n.x - sv->applied_normalized->x) > 1e-4f ||
        std::fabs(field_n.y - sv->applied_normalized->y) > 1e-4f) {
      sv->offset = offset_for(*g, field_n);
      sv->velocity = {0.0f, 0.0f};
      sv->target.reset();
    }
    if (sv->normalized_request) {
      const vec2 off = offset_for(*g, *sv->normalized_request);
      if (sv->animate_request)
        sv->target = off;
      else
        sv->offset = off;
      sv->normalized_request.reset();
    }
    if (sv->scroll_to_request) {
      if (object* item = ps.find(sv->scroll_to_request))
        reveal(sc, *item, false);
      sv->scroll_to_request = 0;
    }
    object* bars[2] = {ref_field(sc, *obj, *sv, "horizontal_scrollbar"_key),
                       ref_field(sc, *obj, *sv, "vertical_scrollbar"_key)};
    for (int a = 0; a < 2; ++a) {
      auto* bar = bars[a] ? comp_of<ui_scrollbar_component>(*bars[a], "UiScrollbarComponent"_key) : nullptr;
      if (bar && sv->bar_written[a] && std::fabs(bar->value() - *sv->bar_written[a]) > 1e-4f) {
        const float v = bar->value(); // dragged by the player
        axis_ref(sv->offset, a) = a == 0 ? ui::offset_of(1.0f - v, g->range[0]) : ui::offset_of(v, g->range[1]);
        axis_ref(sv->velocity, a) = 0.0f;
        sv->target.reset();
      }
    }

    // Motion while not dragged: animated target, inertia, elasticity,
    // snapping.
    if (!sv->dragging) {
      if (sv->target) {
        const float k = 1.0f - std::exp(-dt / kScrollAnimTime);
        sv->offset = sv->offset + (*sv->target - sv->offset) * k;
        if (std::fabs(sv->offset.x - sv->target->x) < 0.5f && std::fabs(sv->offset.y - sv->target->y) < 0.5f) {
          sv->offset = *sv->target;
          sv->target.reset();
        }
      } else {
        for (int a = 0; a < 2; ++a) {
          if (!sv->allows(a))
            continue;
          float off = axis(sv->offset, a);
          float vel = sv->inertia() ? axis(sv->velocity, a) : 0.0f;
          ui::inertia_step(off, vel, sv->deceleration_rate(), dt);
          if (sv->movement() == ui::scroll_movement::elastic && g->range[a].overshoot(off) != 0.0f) {
            off = ui::elastic_step(off, g->range[a], sv->elasticity(), dt);
            vel = 0.0f;
          } else if (sv->movement() == ui::scroll_movement::clamped && g->range[a].overshoot(off) != 0.0f) {
            off = g->range[a].clamp(off);
            vel = 0.0f;
          }
          axis_ref(sv->offset, a) = off;
          axis_ref(sv->velocity, a) = vel;
        }
        if (sv->settle && std::fabs(sv->velocity.x) < 50.0f && std::fabs(sv->velocity.y) < 50.0f) {
          // Snap: the child whose start is nearest the viewport's start.
          sv->settle = false;
          const vec2 shift = g->content_box.min - rect_local(*g->content).min;
          std::optional<vec2> best;
          float best_d = 0.0f;
          for (object* child : ordered_children(*g->content)) {
            if (!child->visible() || !child->find_component("UiRectComponent"_key))
              continue;
            const rect r = box_in(*child, *g->content);
            vec2 t = sv->offset;
            float d = 0.0f;
            for (int a = 0; a < 2; ++a) {
              if (!sv->allows(a))
                continue;
              axis_ref(t, a) = limit(*sv, *g, a, axis(g->view.min, a) - axis(r.min, a) - axis(shift, a));
              d += std::fabs(axis(t, a) - axis(sv->offset, a));
            }
            if (!best || d < best_d) {
              best = t;
              best_d = d;
            }
          }
          if (best) {
            sv->target = best;
            sv->velocity = {0.0f, 0.0f};
          }
        }
      }
    }
    for (int a = 0; a < 2; ++a)
      if (!sv->allows(a))
        axis_ref(sv->offset, a) = g->range[a].clamp(0.0f);

    vec2& applied = layout_offsets_[g->content];
    applied = sv->offset;

    // Normalized position, scrollbars, on_scrolled.
    const vec2 n = normalized(*g, sv->offset);
    if (std::fabs(n.x - field_n.x) > 1e-4f || std::fabs(n.y - field_n.y) > 1e-4f)
      (*sv)["normalized_position"_key] = std::vector<float>{n.x, n.y};
    if (!first && (std::fabs(n.x - sv->applied_normalized->x) > 1e-4f ||
                   std::fabs(n.y - sv->applied_normalized->y) > 1e-4f)) {
      ui_action_args args;
      args.value = field{sv->vertical() ? n.y : n.x};
      run_actions(sc, *obj, *sv, "on_scrolled"_key, args);
    }
    sv->applied_normalized = n;
    for (int a = 0; a < 2; ++a) {
      auto* bar = bars[a] ? comp_of<ui_scrollbar_component>(*bars[a], "UiScrollbarComponent"_key) : nullptr;
      if (!bar)
        continue;
      const float view_len = axis(g->view.max, a) - axis(g->view.min, a);
      const float content_len = axis(g->content_box.max, a) - axis(g->content_box.min, a);
      const float size = content_len > 0.0f ? std::clamp(view_len / content_len, 0.0f, 1.0f) : 1.0f;
      const float value = a == 0 ? n.x : n.y;
      if (std::fabs(bar->size() - size) > 1e-4f)
        (*bar)["size"_key] = size;
      if (std::fabs(bar->value() - value) > 1e-4f)
        (*bar)["value"_key] = value;
      sv->bar_written[a] = value;
      if (sv->scrollbar_visibility() != ui_scrollbar_visibility::permanent)
        set_visible(*bars[a], content_len > view_len + 0.5f);
    }
  }
}

// ── Dropdowns (DESIGN 6.5) ──────────────────────────────────────────────────

void ui_manager::open_dropdown(scene& sc, object& obj, ui_dropdown_component& dd) {
  if (dd.list)
    return;
  object* list = ref_field(sc, obj, dd, "template"_key);
  if (!list)
    for (object* c : ordered_children(obj))
      if (c->find_component("UiScrollViewComponent"_key)) {
        list = c;
        break;
      }
  auto* sv = list ? comp_of<ui_scroll_view_component>(*list, "UiScrollViewComponent"_key) : nullptr;
  if (!sv)
    return;
  object* viewport = viewport_of(sc, *list, *sv);
  object* content = content_of(sc, *list, *viewport, *sv);
  if (!content)
    return;
  object* item = nullptr;
  for (object* c : ordered_children(*content))
    if (c->find_component("UiRectComponent"_key)) {
      item = c;
      break;
    }
  if (!item)
    return;

  // One clone of the item template per option.
  const auto options = options_of(dd);
  const int n = static_cast<int>(options.size());
  const int index = std::clamp(dd.index(), 0, std::max(0, n - 1));
  set_visible(*item, false);
  const int32_t order = item->get_as<int32_t>("sibling_order"_key, 0);
  dd.items.clear();
  for (int i = 0; i < n; ++i) {
    dynamic_ptr copy = item->clone_ptr();
    auto& clone = static_cast<object&>(*copy);
    fresh_ids(clone);
    clone["name"_key] = item->get_as<std::string>("name"_key, std::string{"Item"}) + "_" + std::to_string(i);
    clone["visible"_key] = true;
    clone["sibling_order"_key] = static_cast<int32_t>(order + 1 + i);
    const ui_option& option = options[static_cast<std::size_t>(i)];
    ui_interactable* w = widget_of(clone);
    object* label = w ? ref(sc, clone, w->label_path()) : nullptr;
    if (!label)
      label = clone.find_component("TextComponent"_key) ? &clone : first_text_child(clone);
    if (label)
      set_label(*label, option.label, option.label, option.value);
    if (auto* toggle = comp_of<ui_toggle_component>(clone, "UiToggleComponent"_key))
      (*toggle)["is_on"_key] = i == index;
    dd.items.push_back(clone.id().id);
    content->add_child(clone.id(), copy);
  }

  // Size the list for max_visible items (a fixed-height list rect).
  if (auto* lrc = comp_of<ui_rect_component>(*list, "UiRectComponent"_key); lrc && viewport == list) {
    const ui::rect_spec spec = lrc->spec();
    auto* irc = comp_of<ui_rect_component>(*item, "UiRectComponent"_key);
    if (irc && spec.anchor_min.y == spec.anchor_max.y && n > 0) {
      const float item_h = irc->spec().offset_max.y - irc->spec().offset_min.y;
      float spacing = 0.0f, pad = 0.0f;
      if (auto* lay = comp_of<ui_layout_component>(*content, "UiLayoutComponent"_key)) {
        spacing = lay->spec().spacing.y;
        pad = lay->spec().padding[1] + lay->spec().padding[3];
      }
      const int shown = std::min(n, std::max(1, dd.max_visible()));
      const float height = static_cast<float>(shown) * item_h + static_cast<float>(shown - 1) * spacing + pad;
      dd.list_offsets = std::vector<float>{spec.offset_min.x, spec.offset_min.y, spec.offset_max.x, spec.offset_max.y};
      lrc->set_offsets(spec.offset_min, {spec.offset_max.x, spec.offset_min.y + height});
    }
  }

  // Open it as a modal popup.
  if (!panel_of(*list)) {
    auto panel = dynamic::instantiate<ui_panel_component>("genie"_key, "UiPanelComponent"_key);
    (*panel)["modal"_key] = true;
    (*panel)["close_on_back"_key] = true;
    (*panel)["hide_below"_key] = false;
    list->set_component("UiPanelComponent"_key, dynamic_ptr{panel});
  }
  sc.reindex_objects();
  sync_panels(sc);
  dd.list = list->id().id;
  sv->applied_normalized.reset();
  open_panel(sc, *list);
  if (!dd.items.empty()) {
    const std::uint32_t current = dd.items[static_cast<std::size_t>(index)];
    want_focus_ = current;
    sv->scroll_to_request = current;
  }
}

void ui_manager::close_dropdown(scene& sc, object&, ui_dropdown_component& dd) {
  scene_panels& ps = *panels_[&sc];
  if (object* list = dd.list ? ps.find(dd.list) : nullptr)
    close_panel(sc, *list);
}

bool ui_manager::pick_dropdown_item(scene& sc, object& item) {
  scene_panels& ps = *panels_[&sc];
  const std::uint32_t id = item.id().id;
  for (object* obj : ps.ordered) {
    auto* dd = comp_of<ui_dropdown_component>(*obj, "UiDropdownComponent"_key);
    if (!dd || !dd->list)
      continue;
    const auto it = std::find(dd->items.begin(), dd->items.end(), id);
    if (it == dd->items.end())
      continue;
    const int index = static_cast<int>(it - dd->items.begin());
    const auto options = options_of(*dd);
    if ((index != dd->index() || dd->kept_at_index) && index < static_cast<int>(options.size())) {
      const ui_option& option = options[static_cast<std::size_t>(index)];
      dd->kept_at_index.reset(); // an unlisted value gives way to the pick
      (*dd)["index"_key] = static_cast<int32_t>(index);
      (*dd)["value"_key] = option.value;
      dd->applied_value = option.value;
      ui_action_args args;
      args.value = field{option.value};
      args.index = index;
      value_changed(sc, *obj, *dd, args, false);
    }
    close_dropdown(sc, *obj, *dd);
    return true;
  }
  return false;
}

void ui_manager::sync_dropdowns(scene& sc) {
  scene_panels& ps = *panels_[&sc];
  std::vector<std::pair<object*, ui_dropdown_component*>> dropdowns;
  for (object* obj : ps.ordered)
    if (auto* dd = comp_of<ui_dropdown_component>(*obj, "UiDropdownComponent"_key))
      dropdowns.emplace_back(obj, dd);
  for (auto& [obj, dd] : dropdowns) {
    if (std::exchange(dd->open_requested, false) && dd->interactable())
      open_dropdown(sc, *obj, *dd);
    if (!dd->list)
      continue;
    bool open = false;
    for (const auto& [canvas, stack] : ps.stacks)
      open = open || std::find(stack.begin(), stack.end(), dd->list) != stack.end();
    if (open || ps.anims.count(dd->list))
      continue;
    // Closed (chosen, cancelled, back): remove the clones.
    object* list = ps.find(dd->list);
    for (std::uint32_t id : dd->items)
      if (object* clone = ps.find(id))
        if (object* parent = parent_of(*clone))
          remove_child(*parent, *clone);
    if (list && dd->list_offsets)
      if (auto* lrc = comp_of<ui_rect_component>(*list, "UiRectComponent"_key)) {
        const auto& o = *dd->list_offsets;
        lrc->set_offsets({o[0], o[1]}, {o[2], o[3]});
      }
    dd->items.clear();
    dd->list = 0;
    dd->list_offsets.reset();
    sc.reindex_objects();
    sync_panels(sc);
    want_focus_ = obj->id().id;
  }
}

// ── Text inputs (DESIGN 6.10) ───────────────────────────────────────────────

void ui_manager::set_clipboard(std::function<std::string()> get, std::function<void(const std::string&)> set) {
  clipboard_get_ = std::move(get);
  clipboard_set_ = std::move(set);
}

void ui_manager::set_input_manager(std::shared_ptr<input_manager> input) {
  input_ = std::move(input);
}

void ui_manager::begin_edit(scene& sc, object& obj) {
  auto* input = comp_of<ui_text_input_component>(obj, "UiTextInputComponent"_key);
  if (!input)
    return;
  if (focused_ != obj.id().id)
    set_focus(sc, &obj, focus_visible_);
  if (editing_ == obj.id().id)
    return;
  editing_ = obj.id().id;
  input->edit.text = input->text();
  input->edit.select_all(); // keyboard/gamepad: replace; a click places the caret next
  input->applied_text = input->edit.text;
  input->composition.clear();
  input->blink = 0.0f;
}

void ui_manager::end_edit(scene& sc) {
  if (!editing_)
    return;
  if (auto it = panels_.find(&sc); it != panels_.end())
    if (object* obj = it->second->find(editing_))
      if (auto* input = comp_of<ui_text_input_component>(*obj, "UiTextInputComponent"_key)) {
        input->composition.clear();
        input->selecting = false;
      }
  editing_ = 0;
  text_area_.reset();
}

void ui_manager::text_pointer(scene& sc, object& obj, ui_text_input_component& input, vec2 point, bool pressed) {
  if (pressed) {
    begin_edit(sc, obj);
    input.selecting = true;
  }
  if (!input.selecting || editing_ != obj.id().id)
    return;
  object* label = label_of(sc, obj, input);
  if (!label || input.caret_positions.empty())
    return;
  const vec2 local = label->world_transform().inverse().apply(point);
  const float lh = input.line_height;
  int best = 0;
  float best_score = 1e30f;
  for (std::size_t i = 0; i < input.caret_positions.size(); ++i) {
    const vec2 p = input.caret_positions[i];
    const float dy = local.y < p.y ? p.y - local.y : (local.y > p.y + lh ? local.y - (p.y + lh) : 0.0f);
    const float score = dy * 1000.0f + std::fabs(local.x - p.x);
    if (score < best_score) {
      best_score = score;
      best = static_cast<int>(i);
    }
  }
  input.edit.set_caret(best, !pressed);
  input.blink = 0.0f;
}

void ui_manager::text_changed(scene& sc, object& obj, ui_text_input_component& input) {
  input["text"_key] = input.edit.text;
  input.applied_text = input.edit.text;
  ui_action_args args;
  args.value = field{input.edit.text};
  args.text = input.edit.text;
  value_changed(sc, obj, input, args, false);
}

void ui_manager::edit_text(scene& sc, const ui_text_entry& entry, float dt) {
  scene_panels& ps = *panels_[&sc];
  object* obj = editing_ ? ps.find(editing_) : nullptr;
  auto* input = obj ? comp_of<ui_text_input_component>(*obj, "UiTextInputComponent"_key) : nullptr;
  if (!input || !input->interactable() || !visible_in_tree(*obj)) {
    end_edit(sc);
    return;
  }
  if (!input->applied_text || *input->applied_text != input->text()) { // written from outside
    input->edit.text = input->text();
    input->edit.clamp();
    input->applied_text = input->edit.text;
  }
  input->composition = entry.composition;
  input->blink += dt;
  ui::text_edit& e = input->edit;
  const auto type = input->content_type();
  const int max_length = input->max_length();
  const bool multiline = input->multiline();
  bool changed = false;
  bool submit = false;
  for (const ui_edit_key key : entry.keys) {
    input->blink = 0.0f;
    switch (key) {
    case ui_edit_key::left:
      e.move(-1, entry.shift);
      break;
    case ui_edit_key::right:
      e.move(1, entry.shift);
      break;
    case ui_edit_key::up:
    case ui_edit_key::down:
      if (multiline)
        e.move_line(key == ui_edit_key::up ? -1 : 1, entry.shift);
      break;
    case ui_edit_key::home:
      e.line_start(entry.shift);
      break;
    case ui_edit_key::end:
      e.line_end(entry.shift);
      break;
    case ui_edit_key::backspace:
      changed = e.erase_back() || changed;
      break;
    case ui_edit_key::del:
      changed = e.erase_forward() || changed;
      break;
    case ui_edit_key::enter:
      if (multiline && !entry.ctrl)
        changed = e.insert("\n", type, max_length, true) || changed;
      else
        submit = true;
      break;
    case ui_edit_key::select_all:
      e.select_all();
      break;
    case ui_edit_key::copy:
    case ui_edit_key::cut:
      if (e.has_selection() && type != ui::text_content_type::password) {
        if (clipboard_set_)
          clipboard_set_(e.selected());
        if (key == ui_edit_key::cut)
          changed = e.erase_selection() || changed;
      }
      break;
    case ui_edit_key::paste:
      if (clipboard_get_)
        changed = e.insert(clipboard_get_(), type, max_length, multiline) || changed;
      break;
    }
  }
  if (!entry.typed.empty()) {
    input->blink = 0.0f;
    changed = e.insert(entry.typed, type, max_length, multiline) || changed;
  }
  if (changed)
    text_changed(sc, *obj, *input);
  if (submit) {
    ui_action_args args;
    args.value = field{e.text};
    args.text = e.text;
    run_actions(sc, *obj, *input, "on_submit"_key, args);
    auto params = std::make_shared<dynamic>();
    (*params)["text"_rkey] = e.text;
    publish("ui_submit"_key, obj->id().id, dynamic_ptr{params});
    if (!multiline)
      end_edit(sc);
  }
}

void ui_manager::measure_text_inputs(scene& sc, const ui_string_measurer& measure) {
  auto it = panels_.find(&sc);
  if (it == panels_.end() || !editing_)
    return;
  object* obj = it->second->find(editing_);
  auto* input = obj ? comp_of<ui_text_input_component>(*obj, "UiTextInputComponent"_key) : nullptr;
  object* label = input ? label_of(sc, *obj, *input) : nullptr;
  auto* text = label ? comp_of<text_component>(*label, "TextComponent"_key) : nullptr;
  if (!text || !measure)
    return;
  const std::string shown = shown_text(*input, true);
  const rect box = text->local_rect();
  if (!input->caret_positions.empty() && input->measured == shown && input->measured_rect.min.x == box.min.x &&
      input->measured_rect.min.y == box.min.y && input->measured_rect.max.x == box.max.x &&
      input->measured_rect.max.y == box.max.y)
    return;
  const auto lh_size = measure(*text, "Ag");
  if (!lh_size)
    return;
  const float lh = lh_size->y;
  std::vector<std::string> lines{std::string{}};
  for (char c : shown) {
    if (c == '\n')
      lines.emplace_back();
    else
      lines.back() += c;
  }
  const key_t align = text->get_as<key_t>("align"_key, "Left"_key);
  const float ax = align.id == "Center"_key.id ? 0.5f : align.id == "Right"_key.id ? 1.0f : 0.0f;
  const key_t valign = text->get_as<key_t>("vertical_align"_key, "Top"_key);
  const float ay = valign.id == "Middle"_key.id ? 0.5f : valign.id == "Bottom"_key.id ? 1.0f : 0.0f;
  const float block = lh * static_cast<float>(lines.size());
  const float y0 = box.min.y + (box.max.y - box.min.y - block) * ay;
  std::vector<vec2> positions;
  for (std::size_t l = 0; l < lines.size(); ++l) {
    const std::string& line = lines[l];
    const auto width = line.empty() ? std::optional<vec2>{vec2{0.0f, 0.0f}} : measure(*text, line);
    const float x0 = box.min.x + (box.max.x - box.min.x - (width ? width->x : 0.0f)) * ax;
    const float y = y0 + lh * static_cast<float>(l);
    const int n = ui::utf8_length(line);
    for (int i = 0; i <= n; ++i) {
      float w = 0.0f;
      if (i > 0)
        if (auto m = measure(*text, ui::utf8_substr(line, 0, i)))
          w = m->x;
      positions.push_back({x0 + w, y});
    }
  }
  input->caret_positions = std::move(positions);
  input->line_height = lh;
  input->measured = shown;
  input->measured_rect = box;
}

void ui_manager::sync_text_inputs(scene& sc, const view_2d& base) {
  scene_panels& ps = *panels_[&sc];
  text_area_.reset();
  for (object* obj : ps.ordered) {
    auto* input = comp_of<ui_text_input_component>(*obj, "UiTextInputComponent"_key);
    if (!input)
      continue;
    const bool editing = editing_ == obj->id().id;
    if (!editing)
      input->applied_text = input->text();
    object* label = label_of(sc, *obj, *input);
    auto* text = label ? comp_of<text_component>(*label, "TextComponent"_key) : nullptr;
    if (!text)
      continue;
    if (!input->label_color)
      input->label_color = text->color();
    const std::string shown = shown_text(*input, editing);
    const bool placeholder = shown.empty();
    const std::string want = placeholder ? input->placeholder() : shown;
    if (!placeholder && want.rfind("$$", 0) == 0) { // typed text is never a key
      if (text->get_as<std::string>("text"_key, std::string{}) != "{0}")
        (*text)["text"_key] = std::string{"{0}"};
      text->set_runtime_args({want});
    } else {
      if (text->get_as<std::string>("text"_key, std::string{}) != want)
        (*text)["text"_key] = want;
      text->clear_runtime_args();
    }
    color4 c = *input->label_color;
    if (placeholder)
      c.a *= 0.5f;
    const color4 now = text->color();
    if (std::fabs(now.a - c.a) > 1e-4f || std::fabs(now.r - c.r) > 1e-4f)
      (*text)["color"_key] = std::vector<float>{c.r, c.g, c.b, c.a};

    // Caret and selection quads.
    object* caret = ref_field(sc, *obj, *input, "caret"_key);
    object* selection = ref_field(sc, *obj, *input, "selection"_key);
    if (!editing) {
      if (!caret)
        caret = child_named(*label, "__caret");
      if (!selection)
        selection = child_named(*label, "__selection");
      if (caret)
        set_visible(*caret, false);
      if (selection)
        set_visible(*selection, false);
      continue;
    }
    if (!caret)
      caret = &ensure_quad(*label, "__caret");
    if (!selection)
      selection = &ensure_quad(*label, "__selection");
    const rect box = text->local_rect();
    const float lh = input->line_height > 0.0f ? input->line_height : box.max.y - box.min.y;
    const bool measured = input->measured == shown && !input->caret_positions.empty();
    const int caret_at = std::clamp(input->edit.caret + ui::utf8_length(input->composition), 0, ui::utf8_length(shown));
    auto pos_of = [&](int index) {
      if (!measured)
        return box.min;
      return input->caret_positions[static_cast<std::size_t>(
          std::clamp(index, 0, static_cast<int>(input->caret_positions.size()) - 1))];
    };
    const vec2 cp = pos_of(caret_at);
    const bool blink_on = std::fmod(input->blink, 2.0f * kBlink) < kBlink;
    place_quad(*caret, cp, {kCaretWidth, lh}, input->caret_color());
    set_visible(*caret, blink_on && !input->edit.has_selection());
    if (input->edit.has_selection()) {
      const vec2 a = pos_of(input->edit.selection_begin());
      const vec2 b = pos_of(input->edit.selection_end());
      if (std::fabs(a.y - b.y) < 1e-3f)
        place_quad(*selection, a, {b.x - a.x, lh}, input->selection_color());
      else // across lines: the selected lines' whole width
        place_quad(*selection, {box.min.x, a.y}, {box.max.x - box.min.x, b.y + lh - a.y}, input->selection_color());
      set_visible(*selection, true);
    } else {
      set_visible(*selection, false);
    }
    // Where the IME candidate window goes (screen units).
    if (layer* lyr = owning_layer(*label)) {
      const view_2d view = layer_view(base, *lyr);
      const transform2d to_world = label->world_transform();
      const vec2 s0 = view.to_screen(to_world.apply(cp));
      const vec2 s1 = view.to_screen(to_world.apply({cp.x + kCaretWidth, cp.y + lh}));
      text_area_ = rect{{std::min(s0.x, s1.x), std::min(s0.y, s1.y)}, {std::max(s0.x, s1.x), std::max(s0.y, s1.y)}};
    }
  }
}

// ── Input prompts (DESIGN 6.12) ─────────────────────────────────────────────

void ui_manager::sync_prompts(scene& sc) {
  scene_panels& ps = *panels_[&sc];
  // The family and control shown for an action: the binding of the last
  // used device (keyboard for touch), else the first binding.
  auto prompt_for = [&](const std::string& action) -> std::pair<std::string, std::string> {
    if (!input_)
      return {};
    const auto controls = input_->action_controls(action);
    if (controls.empty())
      return {};
    const bool pad = input_->last_device() == input_device::gamepad;
    const input_device want = pad ? input_device::gamepad : input_device::keyboard_mouse;
    const input_control_ref* pick = &controls.front();
    for (const auto& c : controls)
      if (c.device == want) {
        pick = &c;
        break;
      }
    return {pick->device == input_device::gamepad ? input_->gamepad_family() : std::string{"keyboard"},
            pick->control};
  };
  static const std::string kPrompt = "@prompt:";
  for (object* obj : ps.ordered) {
    if (auto* prompt = comp_of<ui_input_prompt_component>(*obj, "UiInputPromptComponent"_key)) {
      const auto [family, control] = prompt_for(prompt->action());
      const std::string glyphs = prompt->glyphs();
      auto* text = comp_of<text_component>(*obj, "TextComponent"_key);
      if (auto* mesh = comp_of<sprite_component>(*obj, "SpriteComponent"_key); mesh && !glyphs.empty() && !control.empty()) {
        const std::string image = glyphs + "#" + family + "-" + control;
        if (mesh->image() != image)
          mesh->set_image(image);
      }
      if (text) {
        const std::string label = ui_prompt_text(family, control);
        if (text->get_as<std::string>("text"_key, std::string{}) != label)
          (*text)["text"_key] = label;
      }
    }
    // Inline prompts: a text argument "@prompt:<map>/<action>".
    if (auto* text = comp_of<text_component>(*obj, "TextComponent"_key)) {
      const std::string args_text = text->get_as<std::string>("text_args"_key, std::string{});
      if (args_text.find(kPrompt) == std::string::npos)
        continue;
      std::vector<std::string> args = text->field_args();
      for (std::string& a : args)
        if (a.rfind(kPrompt, 0) == 0) {
          const auto [family, control] = prompt_for(a.substr(kPrompt.size()));
          a = control.empty() ? std::string{"[?]"} : ui_prompt_text(family, control);
        }
      text->set_runtime_args(std::move(args));
    }
  }
}

// ── Tooltips (DESIGN 6.13) ──────────────────────────────────────────────────

void ui_manager::sync_tooltips(scene& sc, const view_2d& base, const ui_pointer& pointer, const element_list& all,
                               float dt) {
  scene_panels& ps = *panels_[&sc];
  auto tooltip_text = [](object& o) {
    ui_interactable* w = widget_of(o);
    return w ? w->get_as<std::string>("tooltip"_key, std::string{}) : std::string{};
  };
  for (object* tip : ps.ordered) {
    auto* tt = comp_of<ui_tooltip_component>(*tip, "UiTooltipComponent"_key);
    object* canvas = tt ? parent_of(*tip) : nullptr;
    auto canvas_rect = canvas ? canvas_rects_.find(canvas) : canvas_rects_.end();
    if (!tt || canvas_rect == canvas_rects_.end())
      continue;
    // The subject: the hovered widget, else the visibly focused one.
    object* subject = nullptr;
    bool from_pointer = false;
    if (object* h = hovered_.id ? ps.find(hovered_.id) : nullptr;
        h && root_canvas_of(*h) == canvas && !tooltip_text(*h).empty()) {
      subject = h;
      from_pointer = true;
    } else if (object* f = focus_visible_ && focused_ ? ps.find(focused_) : nullptr;
               f && root_canvas_of(*f) == canvas && !tooltip_text(*f).empty()) {
      subject = f;
    }
    const std::uint32_t id = subject ? subject->id().id : 0U;
    if (id != tt->subject) {
      tt->subject = id;
      tt->timer = 0.0f;
      tt->shown = false;
    }
    if (!subject) {
      set_visible(*tip, false);
      continue;
    }
    tt->timer += dt;
    if (tt->timer < tt->delay()) {
      set_visible(*tip, false);
      continue;
    }
    tt->shown = true;
    object* label = ref_field(sc, *tip, *tt, "label"_key);
    if (!label)
      label = tip->find_component("TextComponent"_key) ? tip : first_text_child(*tip);
    if (label) {
      const std::string text = tooltip_text(*subject);
      set_label(*label, text, text, std::string{});
    }
    set_visible(*tip, true);

    // Position (canvas-local), kept inside the canvas.
    auto* rc = comp_of<ui_rect_component>(*tip, "UiRectComponent"_key);
    if (!rc)
      continue;
    const rect area = canvas_rect->second;
    const ui::rect_spec spec = rc->spec();
    const rect laid = rc->laid_out_rect();
    vec2 size{laid.max.x - laid.min.x, laid.max.y - laid.min.y};
    if (size.x <= 0.0f || size.y <= 0.0f)
      size = {spec.offset_max.x - spec.offset_min.x, spec.offset_max.y - spec.offset_min.y};
    const vec2 offset = tt->offset();
    vec2 at;
    float above = 0.0f; // where it goes when there is no room below
    if (from_pointer) {
      layer* lyr = nullptr;
      for (const auto& e : all)
        if (e.obj == subject)
          lyr = e.lyr;
      const vec2 p = lyr ? canvas->world_transform().inverse().apply(layer_view(base, *lyr).to_world(pointer.screen))
                         : vec2{0.0f, 0.0f};
      at = p + offset;
      above = p.y - offset.y - size.y;
    } else {
      const rect r = box_in(*subject, *canvas);
      at = {r.min.x, r.max.y + offset.y};
      above = r.min.y - offset.y - size.y;
    }
    if (at.y + size.y > area.max.y)
      at.y = above;
    at.x = std::clamp(at.x, area.min.x, std::max(area.min.x, area.max.x - size.x));
    at.y = std::clamp(at.y, area.min.y, std::max(area.min.y, area.max.y - size.y));
    const rect placed = ui::anchored_rect(area, spec); // where the layout puts it
    layout_offsets_[tip] = at - placed.min;
  }
}

// ── Per frame ───────────────────────────────────────────────────────────────

void ui_manager::sync_widgets(scene& sc, const view_2d& base, const ui_pointer& pointer, const element_list& all,
                              float dt) {
  sync_scroll_views(sc, dt);
  sync_text_inputs(sc, base);
  sync_prompts(sc);
  sync_tooltips(sc, base, pointer, all, dt);
}

} // namespace bdg::genie
