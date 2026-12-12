// MIT License © 2026 Binary Dice Games
/**
 * @file ui_manager.cpp
 * @brief genie::ui_manager -- the game UI layout pass
 *        (spec/44_game_ui/DESIGN.md sections 4 and 5).
 */
#include "src/game_ui/ui_manager.hpp"

#include "src/audio/audio_manager.hpp"
#include "src/events/event_manager.hpp"
#include "src/game_ui/ui_components.hpp"
#include "src/game_ui/ui_widgets.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/mesh_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/text_component.hpp"
#include "src/scripting/script_attributes.hpp"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

constexpr float kEpsilon = 1e-4f;

bool near(float a, float b) {
  return std::fabs(a - b) <= kEpsilon;
}

bool near(vec2 a, vec2 b) {
  return near(a.x, b.x) && near(a.y, b.y);
}

vec2 size_of(const rect& r) {
  return {r.max.x - r.min.x, r.max.y - r.min.y};
}

float& axis_ref(vec2& v, int axis) {
  return axis == 0 ? v.x : v.y;
}

float axis_of(vec2 v, int axis) {
  return axis == 0 ? v.x : v.y;
}

/// The direct child objects of @p obj, in sibling order ("sibling_order",
/// ties by collection key -- the hierarchy window's order).
std::vector<object*> ordered_children(object& obj) {
  std::vector<std::pair<key_t, object*>> kids;
  if (auto* cf = obj.findField<dynamic_ptr>("children"_key); cf && *cf)
    (*cf)->forEachChild<object>([&](key_t k, object& child) { kids.emplace_back(k, &child); });
  std::stable_sort(kids.begin(), kids.end(), [](const auto& a, const auto& b) {
    const int32_t oa = a.second->template get_as<int32_t>("sibling_order"_key, 0);
    const int32_t ob = b.second->template get_as<int32_t>("sibling_order"_key, 0);
    return oa != ob ? oa < ob : a.first.id < b.first.id;
  });
  std::vector<object*> out;
  out.reserve(kids.size());
  for (auto& [k, o] : kids)
    out.push_back(o);
  return out;
}

object* parent_of(const object& obj) {
  auto ud = std::dynamic_pointer_cast<object_parent>(obj.getUserdata());
  return ud ? ud->parent : nullptr;
}

/// Writes @p pos/@p scale to the pose when they differ; returns the writes.
int write_pose(object& obj, std::optional<vec2> pos, std::optional<vec2> scale) {
  auto* pose = dynamic_cast<pose_component*>(obj.find_component("PoseComponent"_key));
  if (!pose)
    return 0;
  int writes = 0;
  if (pos && !near(read_vec2_or(pose->findField("position"_key), {0.0f, 0.0f}), *pos)) {
    pose->set_position(pos->x, pos->y);
    ++writes;
  }
  if (scale && !near(read_vec2_or(pose->findField("scale"_key), {1.0f, 1.0f}), *scale)) {
    pose->set_scale(scale->x, scale->y);
    ++writes;
  }
  return writes;
}

} // namespace

// ── The pass ────────────────────────────────────────────────────────────────

struct ui_manager::pass {
  const ui_text_measurer& measure;
  ui_layout_stats& stats;
  layer* lyr = nullptr;

  static ui_rect_component* rect_of(object& obj) {
    return dynamic_cast<ui_rect_component*>(obj.find_component("UiRectComponent"_key));
  }
  static ui_layout_component* layout_of(object& obj) {
    return dynamic_cast<ui_layout_component*>(obj.find_component("UiLayoutComponent"_key));
  }

  /// The visible children of @p obj that take part in UI layout.
  static std::vector<std::pair<object*, ui_rect_component*>> rect_children(object& obj) {
    std::vector<std::pair<object*, ui_rect_component*>> out;
    for (object* child : ordered_children(obj)) {
      if (!child->visible())
        continue;
      if (auto* rc = rect_of(*child))
        out.emplace_back(child, rc);
    }
    return out;
  }

  /// The size from the offsets (the `Fixed` size).
  static vec2 offset_size(const ui_rect_component& rc) {
    const ui::rect_spec s = rc.spec();
    return {std::max(0.0f, s.offset_max.x - s.offset_min.x), std::max(0.0f, s.offset_max.y - s.offset_min.y)};
  }

  /// The element's natural (content) size: its layout's, text's or image's,
  /// else the offsets'.
  vec2 content_size(object& obj, ui_rect_component& rc) {
    if (auto* lc = layout_of(obj)) {
      std::vector<ui::layout_item> items;
      for (auto& [child, crc] : rect_children(obj))
        if (!crc->ignore_layout())
          items.push_back(item_of(*child, *crc));
      return ui::preferred_size(lc->spec(), items);
    }
    if (auto* text = dynamic_cast<text_component*>(obj.find_component("TextComponent"_key)); text && measure) {
      const float wrap = rc.size_mode(0) == ui_size_mode::content ? 0.0f : offset_size(rc).x;
      if (auto measured = measure(*text, wrap)) {
        vec2 out = *measured;
        if (rc.size_mode(0) != ui_size_mode::content)
          out.x = offset_size(rc).x;
        return out;
      }
    }
    if (auto* mesh = dynamic_cast<mesh_component*>(obj.find_component("MeshComponent"_key))) {
      const vec2 px = mesh->image_pixel_size();
      if (px.x > 0.0f && px.y > 0.0f)
        return px;
    }
    return offset_size(rc);
  }

  /// The element as an item of its parent's layout.
  ui::layout_item item_of(object& obj, ui_rect_component& rc) {
    ui::layout_item it;
    it.min = rc.min_size();
    it.flexible = rc.flexible();
    it.margin = rc.margin();
    const vec2 hint = rc.preferred_size();
    const bool need_content = hint.x < 0.0f || hint.y < 0.0f || rc.size_mode(0) == ui_size_mode::content ||
                              rc.size_mode(1) == ui_size_mode::content;
    const vec2 content = need_content ? content_size(obj, rc) : vec2{0.0f, 0.0f};
    const vec2 fixed = offset_size(rc);
    for (int axis = 0; axis < 2; ++axis) {
      const bool by_content = rc.size_mode(axis) == ui_size_mode::content;
      axis_ref(it.own, axis) = by_content ? axis_of(content, axis) : axis_of(fixed, axis);
      const float h = axis_of(hint, axis);
      axis_ref(it.preferred, axis) = h >= 0.0f ? h : (by_content ? axis_of(content, axis) : axis_of(fixed, axis));
    }
    return it;
  }

  /// Places @p obj at @p r (its parent's local space) and lays out its
  /// children.
  void place(object& obj, ui_rect_component& rc, const rect& r) {
    ++stats.elements;
    const vec2 size = size_of(r);
    const vec2 pivot = rc.pivot();
    stats.writes += write_pose(obj, r.min + pivot * size, std::nullopt);
    if (auto* mesh = dynamic_cast<mesh_component*>(obj.find_component("MeshComponent"_key)))
      stats.writes += mesh->set_box(size.x, size.y, pivot);
    if (auto* text = dynamic_cast<text_component*>(obj.find_component("TextComponent"_key))) {
      const rect before = text->local_rect();
      text->set_box_size(size.x, size.y);
      if (!near(size_of(before), size))
        ++stats.writes;
      if (text->set_pivot(pivot))
        ++stats.writes;
    }
    const vec2 lo = -(pivot * size);
    const rect local{lo, lo + size};
    rc.set_laid_out_rect(local);
    layout_children(obj, local);
  }

  /// Places the UI children of @p obj inside @p area (@p obj's local rect).
  void layout_children(object& obj, const rect& area) {
    auto kids = rect_children(obj);
    if (kids.empty())
      return;
    std::vector<std::pair<object*, ui_rect_component*>> free;
    if (auto* lc = layout_of(obj)) {
      std::vector<std::pair<object*, ui_rect_component*>> laid;
      std::vector<ui::layout_item> items;
      for (auto& kid : kids) {
        if (kid.second->ignore_layout()) {
          free.push_back(kid);
          continue;
        }
        laid.push_back(kid);
        items.push_back(item_of(*kid.first, *kid.second));
      }
      const auto rects = ui::arrange(lc->spec(), area, items);
      for (size_t i = 0; i < laid.size() && i < rects.size(); ++i)
        place(*laid[i].first, *laid[i].second, rects[i]);
    } else {
      free = std::move(kids);
    }
    for (auto& [child, crc] : free) {
      rect r = ui::anchored_rect(area, crc->spec());
      const bool content_x = crc->size_mode(0) == ui_size_mode::content;
      const bool content_y = crc->size_mode(1) == ui_size_mode::content;
      if (content_x || content_y) {
        const vec2 content = content_size(*child, *crc);
        if (content_x)
          r = ui::resize_about_pivot(r, 0, content.x, crc->pivot());
        if (content_y)
          r = ui::resize_about_pivot(r, 1, content.y, crc->pivot());
      }
      place(*child, *crc, r);
    }
  }
};

// ── Masks ───────────────────────────────────────────────────────────────────

namespace {

/// The layer-space bounding box of @p local under @p obj's world transform.
rect world_box(object& obj, const rect& local) {
  const transform2d world = obj.world_transform();
  const vec2 corners[4] = {world.apply(local.min), world.apply({local.max.x, local.min.y}), world.apply(local.max),
      world.apply({local.min.x, local.max.y})};
  rect out{corners[0], corners[0]};
  for (const vec2& c : corners) {
    out.min = {std::min(out.min.x, c.x), std::min(out.min.y, c.y)};
    out.max = {std::max(out.max.x, c.x), std::max(out.max.y, c.y)};
  }
  return out;
}

rect intersect(const rect& a, const rect& b) {
  return rect{{std::max(a.min.x, b.min.x), std::max(a.min.y, b.min.y)},
      {std::min(a.max.x, b.max.x), std::min(a.max.y, b.max.y)}};
}

/// Records @p clip for @p obj's subtree (not @p obj itself: a mask clips
/// its children), narrowing it at every enabled mask.
void collect_clips(object& obj, const std::optional<rect>& clip, std::unordered_map<const object*, rect>& out) {
  std::optional<rect> inner = clip;
  if (auto* mask = dynamic_cast<ui_mask_component*>(obj.find_component("UiMaskComponent"_key));
      mask && mask->enabled()) {
    if (auto* rc = dynamic_cast<ui_rect_component*>(obj.find_component("UiRectComponent"_key))) {
      const ui::edges4 pad = mask->padding();
      rect local = rc->laid_out_rect();
      local.min = local.min + vec2{pad[0], pad[1]};
      local.max = local.max - vec2{pad[2], pad[3]};
      const rect box = world_box(obj, local);
      inner = clip ? intersect(*clip, box) : box;
    }
  }
  auto* cf = obj.findField<dynamic_ptr>("children"_key);
  if (!cf || !*cf)
    return;
  (*cf)->forEachChild<object>([&](key_t, object& child) {
    if (inner)
      out[&child] = *inner;
    collect_clips(child, inner, out);
  });
}

} // namespace

// ── ui_manager ──────────────────────────────────────────────────────────────

ui_manager_ptr ui_manager::instantiate() {
  return std::make_shared<ui_manager>(dynamic::instantiate("genie"_key, "__GenieUiManager"_key));
}

ui_manager::ui_manager(dynamic&& base) : dynamic(std::move(base)) {}

void ui_manager::set_ui_scale(float scale) {
  ui_scale_ = scale > 0.0f ? scale : 1.0f;
}

const rect* ui_manager::clip_of(const scene& sc, const object& obj) const {
  auto it = clips_.find(&sc);
  if (it == clips_.end())
    return nullptr;
  auto c = it->second.find(&obj);
  return c == it->second.end() ? nullptr : &c->second;
}

std::optional<ui_viewport> ui_manager::last_viewport(const scene& sc) const {
  auto it = viewports_.find(&sc);
  if (it == viewports_.end())
    return std::nullopt;
  return it->second;
}

void ui_manager::layout(scene& sc, const ui_viewport& viewport, const ui_text_measurer& measure) {
  stats_ = {};
  viewports_[&sc] = viewport;
  auto& clips = clips_[&sc];
  clips.clear();
  pass p{measure, stats_};
  const float zoom = viewport.zoom > 0.0f ? viewport.zoom : 1.0f;
  sc.for_each_component<ui_canvas_component>(
      "UiCanvasComponent"_key, [&](layer& lyr, object& obj, ui_canvas_component& canvas) {
        if (!obj.visible())
          return;
        // Only roots: a canvas inside another canvas is laid out as an
        // element of it (when it has a UiRectComponent).
        for (object* up = parent_of(obj); up; up = parent_of(*up))
          if (up->find_component("UiCanvasComponent"_key))
            return;
        ++stats_.canvases;
        p.lyr = &lyr;
        rect root;
        if (canvas.world_mode()) {
          const vec2 size = canvas.world_size();
          root = rect{size * -0.5f, size * 0.5f};
        } else {
          const vec2 view = viewport.size_px / zoom;
          float s = ui::canvas_scale(canvas.scale_mode(), view, canvas.reference_resolution(), canvas.match(),
                                     canvas.scale(), zoom) *
                    ui_scale_;
          if (!(s > 0.0f))
            s = 1.0f;
          const vec2 centre = lyr.screen_space() ? vec2{0.0f, 0.0f} : viewport.camera;
          stats_.writes += write_pose(obj, centre, vec2{s, s});
          const vec2 half = view / (2.0f * s);
          root = rect{-half, half};
          if (canvas.get_as<bool>("respect_safe_area"_key, true)) {
            const float k = 1.0f / (zoom * s);
            root.min.x += viewport.safe_insets[0] * k;
            root.min.y += viewport.safe_insets[1] * k;
            root.max.x -= viewport.safe_insets[2] * k;
            root.max.y -= viewport.safe_insets[3] * k;
          }
        }
        p.layout_children(obj, root);
        collect_clips(obj, std::nullopt, clips);
      });
}

// ── Input routing (DESIGN 5.7, 6.1, 6.2) ────────────────────────────────────

namespace {

constexpr float kRepeatDelay = 0.4f;
constexpr float kRepeatRate = 0.1f;

/// The widget (an interactable component) of @p obj, if any.
ui_interactable* widget_of(object& obj) {
  auto* cf = obj.findField<dynamic_ptr>("components"_key);
  if (!cf || !*cf)
    return nullptr;
  ui_interactable* found = nullptr;
  (*cf)->forEachChild<dynamic>([&](key_t, dynamic& comp) {
    if (!found)
      found = dynamic_cast<ui_interactable*>(&comp);
  });
  return found;
}

/// An element of a canvas, in draw order.
struct ui_element_ref {
  object* obj = nullptr;
  ui_rect_component* rect = nullptr;
  ui_interactable* widget = nullptr;
  layer* lyr = nullptr;
};

/// The visible UI elements below @p obj, parents before children (draw
/// order on an `Index` layer).
void collect_elements(object& obj, layer& lyr, std::vector<ui_element_ref>& out) {
  for (object* child : ordered_children(obj)) {
    if (!child->visible())
      continue;
    auto* rc = dynamic_cast<ui_rect_component*>(child->find_component("UiRectComponent"_key));
    if (!rc)
      continue;
    out.push_back({child, rc, widget_of(*child), &lyr});
    collect_elements(*child, lyr, out);
  }
}

color4 lerp(const color4& a, const color4& b, float t) {
  return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t};
}

bool same(const color4& a, const color4& b) {
  return std::fabs(a.r - b.r) < 1e-4f && std::fabs(a.g - b.g) < 1e-4f && std::fabs(a.b - b.b) < 1e-4f &&
         std::fabs(a.a - b.a) < 1e-4f;
}

/// Shows @p w's state on its object's mesh (DESIGN 6.1).
void apply_transition(object& obj, ui_interactable& w, float dt) {
  auto* mesh = dynamic_cast<mesh_component*>(obj.find_component("MeshComponent"_key));
  if (!mesh)
    return;
  const ui_transition t = w.transition();
  if (t == ui_transition::sprite_swap) {
    if (!w.base_image)
      w.base_image = mesh->image();
    std::string image = w.state_image(w.state());
    if (image.empty())
      image = *w.base_image;
    if (mesh->image() != image)
      mesh->set_image(image);
  }
  if (t == ui_transition::color_tint) {
    if (!w.base_color)
      w.base_color = mesh->color();
    const color4 tint = w.state_color(w.state());
    const color4 target{w.base_color->r * tint.r, w.base_color->g * tint.g, w.base_color->b * tint.b,
        w.base_color->a * tint.a};
    const color4 from = w.shown_tint ? *w.shown_tint : *w.base_color;
    const float fade = w.fade_time();
    const color4 now = fade <= 0.0f ? target : lerp(from, target, std::min(1.0f, dt / fade));
    w.shown_tint = same(now, target) ? target : now;
    if (!same(mesh->color(), *w.shown_tint))
      (*mesh)["color"_key] = std::vector<float>{w.shown_tint->r, w.shown_tint->g, w.shown_tint->b, w.shown_tint->a};
  }
}

} // namespace

void ui_manager::set_event_manager(std::shared_ptr<event_manager> events) {
  events_ = std::move(events);
}

void ui_manager::set_audio_manager(std::shared_ptr<audio_manager> audio) {
  audio_ = std::move(audio);
}

void ui_manager::play(const ui_interactable& w, const char* sound_field) {
  if (!audio_)
    return;
  const std::string name = w.sound(sound_field);
  if (!name.empty())
    audio_->play_ui_sound(name, 1.0f);
}

void ui_manager::fire_click(scene& sc, object& obj, ui_button_component& button) {
  ++clicks_;
  play(button, "press_sound");
  run_actions(sc, obj, button, "on_click"_key);
  if (!events_)
    return;
  auto params = std::make_shared<dynamic>();
  (*params)["x"_rkey] = last_point_.x;
  (*params)["y"_rkey] = last_point_.y;
  events_->send("ui_click"_key, obj.id(), dynamic_ptr{params});
}

void ui_manager::set_binding_services(ui_binding_services services) {
  binding_services_ = std::move(services);
}

int ui_manager::update_bindings(scene& sc, float dt) {
  if (dt > 0.0f) // smoothed frame rate for engine:fps
    fps_ = fps_ <= 0.0f ? 1.0f / dt : fps_ + (1.0f / dt - fps_) * 0.1f;
  std::vector<object*> elements;
  std::function<void(object&)> walk = [&](object& obj) {
    elements.push_back(&obj);
    for (object* child : ordered_children(obj))
      walk(*child);
  };
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    lyr.for_each_component<ui_canvas_component>("UiCanvasComponent"_key, [&](object& obj, ui_canvas_component&) {
      for (object* up = parent_of(obj); up; up = parent_of(*up))
        if (up->find_component("UiCanvasComponent"_key))
          return; // nested canvases are walked by their root
      walk(obj);
    });
  });
  return bindings_[&sc].update(sc, elements, binding_services_, fps_);
}

void ui_manager::set_action_services(ui_action_services services) {
  action_services_ = std::move(services);
}

int ui_manager::run_actions(scene& sc, object& widget, const dynamic& component, key_t list_field,
                            const ui_action_args& args) {
  auto* list = component.findField<dynamic_ptr>(list_field);
  if (!list || !*list)
    return 0;
  return run_ui_actions(**list, sc, widget, args, action_services_, warned_actions_);
}

bool ui_manager::process_input(scene& sc, const view_2d& base, const ui_pointer& pointer, float dt) {
  // The canvases, front first: later layers draw over earlier ones.
  std::vector<std::pair<layer*, object*>> canvases;
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    if (!lyr.visible())
      return;
    lyr.for_each_component<ui_canvas_component>("UiCanvasComponent"_key, [&](object& obj, ui_canvas_component&) {
      if (!visible_in_tree(obj))
        return;
      for (object* up = parent_of(obj); up; up = parent_of(*up))
        if (up->find_component("UiCanvasComponent"_key))
          return;
      canvases.emplace_back(&lyr, &obj);
    });
  });
  std::reverse(canvases.begin(), canvases.end());

  // Hit test: top-most element first, within its masks.
  std::vector<ui_element_ref> all;
  object* hit = nullptr;
  ui_interactable* hit_widget = nullptr;
  for (auto& [lyr, canvas] : canvases) {
    std::vector<ui_element_ref> elements;
    collect_elements(*canvas, *lyr, elements);
    if (pointer.inside && !hit) {
      const vec2 point = layer_view(base, *lyr).to_world(pointer.screen);
      for (auto it = elements.rbegin(); it != elements.rend(); ++it) {
        if (!it->widget && !it->rect->blocks_input())
          continue;
        if (const rect* clip = clip_of(sc, *it->obj); clip && !clip->contains(point))
          continue;
        const vec2 local = it->obj->world_transform().inverse().apply(point);
        if (!it->rect->laid_out_rect().contains(local))
          continue;
        hit = it->obj;
        hit_widget = it->widget;
        last_point_ = point;
        break;
      }
    }
    all.insert(all.end(), elements.begin(), elements.end());
  }

  const bool pressed = pointer.down && !was_down_;
  const bool released = !pointer.down && was_down_;
  was_down_ = pointer.down;
  const bool was_captured = captured_.id != 0;

  // Clicks requested by code.
  for (const ui_element_ref& e : all)
    if (auto* button = dynamic_cast<ui_button_component*>(e.widget); button && button->take_click_request())
      fire_click(sc, *e.obj, *button);

  if (pressed && hit_widget) {
    if (hit_widget->interactable()) {
      captured_ = hit->id();
      held_ = 0.0f;
      next_repeat_ = kRepeatDelay;
      hold_fired_ = false;
      repeat_fired_ = false;
      auto* button = dynamic_cast<ui_button_component*>(hit_widget);
      if (button && button->click_on() == ui_click_on::press && button->hold_time() <= 0.0f) {
        fire_click(sc, *hit, *button);
        repeat_fired_ = true; // no second click on release
      }
    } else {
      play(*hit_widget, "disabled_sound");
    }
  }

  // The captured widget: hold, repeat and release.
  // Looked up among the visible elements: a hidden or removed widget
  // loses the capture.
  object* captured = nullptr;
  for (const ui_element_ref& e : all)
    if (captured_.id && e.obj->id().id == captured_.id)
      captured = e.obj;
  if (captured_.id && !captured)
    captured_ = key_t{0U};
  bool captured_over = false;
  if (captured) {
    captured_over = hit == captured;
    auto* button = dynamic_cast<ui_button_component*>(widget_of(*captured));
    held_ += dt;
    if (button && button->interactable()) {
      const float hold = button->hold_time();
      if (hold > 0.0f) {
        button->set_progress(captured_over ? std::min(1.0f, held_ / hold) : 0.0f);
        if (!captured_over)
          held_ = 0.0f;
        if (captured_over && held_ >= hold && !hold_fired_) {
          hold_fired_ = true;
          fire_click(sc, *captured, *button);
        }
      } else if (button->repeat() && captured_over && !released) {
        while (held_ >= next_repeat_) {
          fire_click(sc, *captured, *button);
          repeat_fired_ = true;
          next_repeat_ += kRepeatRate;
        }
      }
      if (released) {
        if (captured_over && button->click_on() == ui_click_on::release && hold <= 0.0f && !repeat_fired_)
          fire_click(sc, *captured, *button);
        button->set_progress(0.0f);
      }
    }
    if (released || !pointer.down)
      captured_ = key_t{0U};
  }

  // Hover (desktop pointers; nothing is hovered while another is captured).
  key_t hovered{0U};
  if (hit_widget && hit_widget->interactable() && (!captured || captured == hit))
    hovered = hit->id();
  if (hovered.id != hovered_.id && hovered.id != 0) {
    if (auto* w = widget_of(*hit))
      play(*w, "hover_sound");
  }
  hovered_ = hovered;

  // States and transitions of every widget.
  for (const ui_element_ref& e : all) {
    if (!e.widget)
      continue;
    ui_state state = ui_state::normal;
    if (!e.widget->interactable())
      state = ui_state::disabled;
    else if (captured == e.obj && captured_over && captured_.id)
      state = ui_state::pressed;
    else if (hovered_.id && e.obj->id().id == hovered_.id)
      state = ui_state::hover;
    if (state != e.widget->state()) {
      e.widget->set_state(state);
      if (events_) {
        auto params = std::make_shared<dynamic>();
        (*params)["state"_rkey] = std::string{ui_state_name(state)};
        events_->send("ui_state_changed"_key, e.obj->id(), dynamic_ptr{params});
      }
    }
    apply_transition(*e.obj, *e.widget, dt);
  }

  pointer_over_ui_ = hit != nullptr || was_captured || captured_.id != 0;
  return pointer_over_ui_;
}

// ── Registration ────────────────────────────────────────────────────────────

void register_ui_manager() {
  // Bindings find "<field>_binding" by name; baked scenes keep only hashes,
  // so name the binding slot of every field of every registered class.
  {
    std::vector<std::string> names;
    auto registry = dynamic::getRegistry().rlock();
    if (auto it = registry->find("genie"_key); it != registry->end()) {
      for (const auto& [klass, proto] : it->second) {
        if (!proto)
          continue;
        proto->forEach([&](key_t fk, const field&) {
          if (auto name = lookup_registered_key_name(fk.id); name && !name->empty() && (*name)[0] != '_')
            names.push_back(std::string{*name} + "_binding");
        });
      }
    }
    for (const std::string& n : names)
      register_key_name(hash(n.c_str()), n);
  }
  auto proto = dynamic_ptr{"__GenieUiManager"_rkey, {}};
  proto->addMethod("set_ui_scale"_rkey,
      method{[](dynamic& self, const dynamic& p) -> dynamic {
               static_cast<ui_manager&>(self).set_ui_scale(p.get_as<float>("scale"_key, 1.0f));
               return {};
             },
          attr<DisplayName>("set_ui_scale"), attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"scale:float"}),
          attr<Description>("Set the player's UI scale (multiplies every Screen canvas scale).")});
  proto->addMethod("ui_scale"_rkey,
      method{[](dynamic& self, const dynamic&) -> dynamic {
               dynamic result;
               result["value"_key] = static_cast<ui_manager&>(self).ui_scale();
               return result;
             },
          attr<DisplayName>("ui_scale"), attr<Scriptable>(), attr<ScriptArgs>(std::vector<std::string>{}),
          attr<Description>("The player's UI scale.")});
  proto->addMethod("pointer_over_ui"_rkey,
      method{[](dynamic& self, const dynamic&) -> dynamic {
               dynamic result;
               result["value"_key] = static_cast<ui_manager&>(self).pointer_over_ui();
               return result;
             },
          attr<DisplayName>("pointer_over_ui"), attr<Scriptable>(), attr<ScriptArgs>(std::vector<std::string>{}),
          attr<Description>("Whether the pointer is over (or captured by) the game UI this frame.")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("UI Manager"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("Per-session game UI: canvas layout (spec/44_game_ui)."));
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
