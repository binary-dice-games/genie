// MIT License © 2026 Binary Dice Games
/**
 * @file ui_manager.cpp
 * @brief genie::ui_manager -- the game UI layout pass
 *        (spec/44_game_ui/DESIGN.md sections 4 and 5).
 */
#include "src/game_ui/ui_manager.hpp"
#include "src/render/video_settings.hpp"
#include "src/game_ui/ui_manager_detail.hpp"

#include "src/audio/audio_manager.hpp"
#include "src/events/event_manager.hpp"
#include "src/game_ui/ui_complex_widgets.hpp"
#include "src/game_ui/ui_components.hpp"
#include "src/game_ui/ui_panel.hpp"
#include "src/game_ui/ui_touch_controls.hpp"
#include "src/game_ui/ui_value_widgets.hpp"
#include "src/i18n/localization_manager.hpp"
#include "src/game_ui/ui_widgets.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/scene/animation_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/text_component.hpp"
#include "src/scripting/script_attributes.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <functional>
#include <limits>
#include <utility>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;
using namespace ui_detail;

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

/// Writes @p pos/@p scale to the pose when they differ; returns the writes.
int write_pose(object& obj, std::optional<vec2> pos, std::optional<vec2> scale) {
  auto* pose = obj.component_as<pose_component>();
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
  /// Panel slide-transition offsets, added to their positions.
  const std::unordered_map<const object*, vec2>* offsets = nullptr;
  /// Scroll content and tooltip offsets; their placements before the
  /// offset are recorded in @ref bases.
  const std::unordered_map<const object*, vec2>* extra = nullptr;
  std::unordered_map<const object*, rect>* bases = nullptr;
  float text_scale = 1.0f; ///< ui.text_scale, given to every text.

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
    if (auto* text = obj.component_as<text_component>(); text && measure) {
      const float wrap = rc.size_mode(0) == ui_size_mode::content ? 0.0f : offset_size(rc).x;
      if (auto measured = measure(*text, wrap)) {
        vec2 out = *measured;
        if (rc.size_mode(0) != ui_size_mode::content)
          out.x = offset_size(rc).x;
        return out;
      }
    }
    if (auto* mesh = obj.component_as<sprite_component>()) {
      const vec2 px = mesh->image_pixel_size(); // zero until an image is known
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
    vec2 pos = r.min + pivot * size;
    if (offsets)
      if (auto it = offsets->find(&obj); it != offsets->end())
        pos = pos + it->second;
    if (extra)
      if (auto it = extra->find(&obj); it != extra->end()) {
        (*bases)[&obj] = r;
        pos = pos + it->second;
      }
    stats.writes += write_pose(obj, pos, std::nullopt);
    if (auto* mesh = obj.component_as<sprite_component>())
      stats.writes += mesh->set_box(size.x, size.y, pivot);
    if (auto* text = obj.component_as<text_component>()) {
      const rect before = text->local_rect();
      if (text->set_size_scale(text_scale))
        ++stats.writes;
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

ui_manager::ui_manager(dynamic&& base) : dynamic(std::move(base)) {
}

ui_manager::~ui_manager() = default;

void ui_manager::set_text_scale(float scale) {
  text_scale_ = scale > 0.0f ? scale : 1.0f;
}

void ui_manager::set_ui_scale(float scale) {
  ui_scale_ = scale > 0.0f ? scale : 1.0f;
}

const rect* ui_manager::clip_of(const scene& sc, const object& obj) const {
  auto it = clips_.find(sc.serial());
  if (it == clips_.end())
    return nullptr;
  auto c = it->second.find(&obj);
  return c == it->second.end() ? nullptr : &c->second;
}

std::optional<ui_viewport> ui_manager::last_viewport(const scene& sc) const {
  auto it = viewports_.find(sc.serial());
  if (it == viewports_.end())
    return std::nullopt;
  return it->second;
}

void ui_manager::layout(scene& sc, const ui_viewport& viewport, const ui_text_measurer& measure,
                        const ui_string_measurer& measure_string) {
  stats_ = {};
  viewports_[sc.serial()] = viewport;
  auto& clips = clips_[sc.serial()];
  clips.clear();
  sync_panels(sc);
  show_touch_controls(sc);
  pass p{measure, stats_};
  p.offsets = &slide_offsets_;
  p.extra = &layout_offsets_;
  p.bases = &offset_bases_;
  p.text_scale = text_scale_;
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
        canvas_rects_[&obj] = root;
        canvas.set_laid_out_rect(root);
        p.layout_children(obj, root);
        collect_clips(obj, std::nullopt, clips);
      });
  measure_text_inputs(sc, measure_string);
}

// ── Input routing (DESIGN 5.7, 6.1, 6.2) ────────────────────────────────────

namespace {

constexpr float kRepeatDelay = 0.4f;
constexpr float kRepeatRate = 0.1f;

color4 lerp(const color4& a, const color4& b, float t) {
  return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t};
}

bool same(const color4& a, const color4& b) {
  return std::fabs(a.r - b.r) < 1e-4f && std::fabs(a.g - b.g) < 1e-4f && std::fabs(a.b - b.b) < 1e-4f &&
         std::fabs(a.a - b.a) < 1e-4f;
}

/// Shows @p w's state on its object's mesh (DESIGN 6.1).
void apply_transition(object& obj, ui_interactable& w, float dt) {
  auto* mesh = obj.component_as<sprite_component>();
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
      mesh->set_color(*w.shown_tint);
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
  if (pick_dropdown_item(sc, obj))
    return;
  // A selector's arrow buttons step it (DESIGN 6.4).
  int depth = 0;
  for (object* up = parent_of(obj); up && depth < 4; up = parent_of(*up), ++depth) {
    auto* selector = dynamic_cast<ui_selector_component*>(up->find_component("UiSelectorComponent"_key));
    if (!selector)
      continue;
    for (const bool next : {false, true}) {
      if (ref_field(sc, *selector, next ? "next_button"_key : "prev_button"_key) == &obj)
        step_selector(sc, *up, *selector, next ? 1 : -1);
    }
    break;
  }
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

namespace {

/// Whether @p sc holds any canvas or panel (bindings live under canvases).
bool has_ui(scene& sc) {
  bool found = false;
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    lyr.for_each_component<ui_canvas_component>(
        "UiCanvasComponent"_key, [&](object&, ui_canvas_component&) { found = true; });
    lyr.for_each_component<ui_panel_component>(
        "UiPanelComponent"_key, [&](object&, ui_panel_component&) { found = true; });
  });
  return found;
}

} // namespace

int ui_manager::update_bindings(scene& sc, float dt) {
  if (dt > 0.0f) // smoothed frame rate for engine:fps
    fps_ = fps_ <= 0.0f ? 1.0f / dt : fps_ + (1.0f / dt - fps_) * 0.1f;
  if (!has_ui(sc) && !bindings_.count(sc.serial()))
    return 0;
  sc.ensure_object_index();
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
  return bindings_[sc.serial()].update(sc, elements, binding_services_, fps_);
}

void ui_manager::set_localization(std::shared_ptr<localization_manager> localization) {
  localization_ = std::move(localization);
}

// ── Panels (DESIGN 5.5) ─────────────────────────────────────────────────────

namespace {

/// The root canvases of @p sc's visible layers, front first (later layers
/// draw over earlier ones).
std::vector<std::pair<layer*, object*>> front_canvases(scene& sc) {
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
  return canvases;
}

/// Every object below @p sc's root canvases (hidden ones included), by id
/// and in tree order (canvases in layer order).
void collect_objects(scene& sc, std::unordered_map<std::uint32_t, object*>& out, std::vector<object*>& ordered) {
  out.clear();
  ordered.clear();
  std::function<void(object&)> walk = [&](object& obj) {
    out[obj.id().id] = &obj;
    ordered.push_back(&obj);
    for (object* child : ordered_children(obj))
      walk(*child);
  };
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    lyr.for_each_component<ui_canvas_component>("UiCanvasComponent"_key, [&](object& obj, ui_canvas_component&) {
      if (root_canvas_of(obj) == &obj)
        walk(obj);
    });
  });
}

float smooth(float t) {
  t = std::clamp(t, 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}

/// The colour-carrying components of @p obj's subtree (Fade).
void collect_tinted(object& obj, std::vector<std::pair<dynamic*, float>>& out) {
  for (key_t cls : {"SpriteComponent"_key, "TextComponent"_key}) {
    if (auto* comp = obj.find_component(cls)) {
      auto* f = comp->findField<std::vector<float>>("color"_key);
      out.emplace_back(comp, f && f->size() >= 4 ? (*f)[3] : 1.0f);
    }
  }
  for (object* child : ordered_children(obj))
    collect_tinted(*child, out);
}

void set_alpha(dynamic& comp, float a) {
  auto* f = comp.findField<std::vector<float>>("color"_key);
  std::vector<float> c = f && f->size() >= 4 ? *f : std::vector<float>{1.0f, 1.0f, 1.0f, 1.0f};
  if (std::fabs(c[3] - a) < 1e-4f)
    return;
  c[3] = a;
  comp["color"_key] = std::move(c);
  if (auto* written = dynamic_cast<component*>(&comp))
    written->note_field_write("color"_key);
}

} // namespace

void ui_manager::set_game_time(game_time_ptr time) {
  game_time_ = std::move(time);
}

void ui_manager::publish(key_t channel, std::uint32_t source, dynamic_ptr params) {
  if (!events_)
    return;
  events_->send(channel, key_t{source}, params ? params : dynamic_ptr{std::make_shared<dynamic>()});
}

void ui_manager::sync_panels(scene& sc) {
  auto& slot = panels_[sc.serial()];
  if (!slot)
    slot = std::make_unique<scene_panels>();
  scene_panels& ps = *slot;
  // A scene without UI (and none left to forget) costs nothing per frame.
  if (ps.objects.empty() && ps.stacks.empty() && !has_ui(sc))
    return;
  // References between UI objects are ids: index the objects as they are now
  // (created or removed since the scene loaded).
  sc.ensure_object_index();
  ps.previous.swap(ps.objects);
  collect_objects(sc, ps.objects, ps.ordered);
  for (auto& [id, obj] : ps.previous) // destroyed (or replaced) since the last call: only a key now
    if (ps.find(id) != obj)
      forget_object(obj);
  ps.previous.clear();
  std::erase_if(ps.last_focus, [&](const auto& e) { return !ps.objects.count(e.first); });
  std::erase_if(ps.seen, [&](std::uint32_t id) { return !sc.find_object(key_t{id}); });
  std::size_t closed = std::erase_if(ps.stacks, [&](const auto& e) { return !ps.objects.count(e.first); });
  for (auto& [canvas, stack] : ps.stacks)
    closed += std::erase_if(stack, [&](std::uint32_t id) { return !ps.objects.count(id); });
  for (auto it = ps.anims.begin(); it != ps.anims.end();)
    it = ps.objects.count(it->first) ? std::next(it) : ps.anims.erase(it);
  // New panels: open-on-start ones are pushed, the others hidden.
  std::vector<std::pair<object*, ui_panel_component*>> fresh;
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    lyr.for_each_component<ui_panel_component>("UiPanelComponent"_key, [&](object& obj, ui_panel_component& p) {
      if (ps.seen.insert(obj.id().id).second)
        fresh.emplace_back(&obj, &p);
    });
  });
  for (auto& [obj, p] : fresh) {
    object* canvas = root_canvas_of(*obj);
    if (!canvas || !p->open_on_start()) {
      (*obj)["visible"_key] = false;
      continue;
    }
    auto& stack = ps.stacks[canvas->id().id];
    if (!stack.empty() && p->hide_below())
      if (object* below = ps.find(stack.back()))
        (*below)["visible"_key] = false;
    stack.push_back(obj->id().id);
    p->set_open(true);
    (*obj)["visible"_key] = true;
    want_default_focus_ = true;
  }
  if (!fresh.empty() || closed > 0)
    update_pause(sc);
}

void ui_manager::forget_object(const object* obj) {
  slide_offsets_.erase(obj);
  layout_offsets_.erase(obj);
  offset_bases_.erase(obj);
  canvas_rects_.erase(obj);
}

void ui_manager::release_unloaded_scenes(const std::vector<std::uint64_t>& loaded) {
  auto unloaded = [&](const auto& entry) {
    return std::find(loaded.begin(), loaded.end(), entry.first) == loaded.end();
  };
  std::erase_if(viewports_, unloaded);
  std::erase_if(clips_, unloaded);
  std::erase_if(bindings_, unloaded);
  bool had_open_panels = false;
  for (auto it = panels_.begin(); it != panels_.end();) {
    if (!unloaded(*it)) {
      ++it;
      continue;
    }
    if (it->second) {
      for (auto& [id, obj] : it->second->objects) // only a key: the object may be gone
        forget_object(obj);
      for (auto& [canvas, stack] : it->second->stacks)
        had_open_panels = had_open_panels || !stack.empty();
    }
    it = panels_.erase(it);
  }
  // The scene that is shown next pauses again by itself if it has to.
  if (had_open_panels && pausing_ && game_time_) {
    game_time_->set_scale(paused_scale_);
    pausing_ = false;
  }
}

std::size_t ui_manager::debug_state_count() const {
  std::size_t n = panels_.size() + viewports_.size() + clips_.size() + bindings_.size() + slide_offsets_.size() +
                  layout_offsets_.size() + offset_bases_.size() + canvas_rects_.size();
  for (auto& [serial, ps] : panels_)
    if (ps)
      n += ps->seen.size() + ps->stacks.size() + ps->last_focus.size() + ps->anims.size() + ps->objects.size();
  return n;
}

void ui_manager::update_pause(scene& sc) {
  if (!game_time_)
    return;
  bool pause = false;
  if (auto it = panels_.find(sc.serial()); it != panels_.end() && it->second)
    for (auto& [canvas, stack] : it->second->stacks)
      for (std::uint32_t id : stack)
        if (object* o = it->second->find(id))
          if (auto* p = panel_of(*o); p && p->pause_game())
            pause = true;
  if (pause && !pausing_) {
    paused_scale_ = game_time_->scale();
    game_time_->set_scale(0.0f);
    pausing_ = true;
  } else if (!pause && pausing_) {
    game_time_->set_scale(paused_scale_);
    pausing_ = false;
  }
}

void ui_manager::apply_anim(object& panel, panel_anim& anim) {
  const float a = smooth(anim.opening ? anim.t : 1.0f - anim.t);
  switch (anim.kind) {
  case ui_panel_transition::fade:
    if (anim.base_alpha.empty())
      collect_tinted(panel, anim.base_alpha);
    for (auto& [comp, base] : anim.base_alpha)
      set_alpha(*comp, base * a);
    break;
  case ui_panel_transition::scale: {
    auto* pose = panel.component_as<pose_component>();
    if (!pose)
      break;
    if (!anim.base_scale)
      anim.base_scale = read_vec2_or(pose->findField("scale"_key), {1.0f, 1.0f});
    const float k = std::max(a, 0.001f);
    write_pose(panel, std::nullopt, *anim.base_scale * k);
    break;
  }
  case ui_panel_transition::slide_left:
  case ui_panel_transition::slide_right:
  case ui_panel_transition::slide_up:
  case ui_panel_transition::slide_down: {
    vec2 size{0.0f, 0.0f};
    if (object* canvas = root_canvas_of(panel))
      if (auto it = canvas_rects_.find(canvas); it != canvas_rects_.end())
        size = size_of(it->second);
    // SlideLeft enters moving left: it starts one canvas width to the right.
    const vec2 dir = anim.kind == ui_panel_transition::slide_left ? vec2{1.0f, 0.0f}
        : anim.kind == ui_panel_transition::slide_right            ? vec2{-1.0f, 0.0f}
        : anim.kind == ui_panel_transition::slide_up               ? vec2{0.0f, 1.0f}
                                                                   : vec2{0.0f, -1.0f};
    slide_offsets_[&panel] = vec2{dir.x * size.x, dir.y * size.y} * (1.0f - a);
    break;
  }
  default:
    break;
  }
}

void ui_manager::finish_anim(scene& sc, std::uint32_t panel_id, panel_anim& anim) {
  for (auto& [comp, alpha] : anim.base_alpha)
    set_alpha(*comp, alpha);
  anim.base_alpha.clear();
  object* obj = panels_[sc.serial()]->find(panel_id);
  if (!obj)
    return;
  slide_offsets_.erase(obj);
  if (anim.base_scale)
    write_pose(*obj, std::nullopt, *anim.base_scale);
  if (!anim.opening)
    (*obj)["visible"_key] = false;
}

void ui_manager::start_anim(scene& sc, object& panel, ui_panel_component& comp, bool opening) {
  scene_panels& ps = *panels_[sc.serial()];
  const std::uint32_t id = panel.id().id;
  if (auto it = ps.anims.find(id); it != ps.anims.end()) {
    panel_anim previous = std::move(it->second);
    ps.anims.erase(it);
    previous.opening = true; // restore without hiding
    finish_anim(sc, id, previous);
  }
  panel_anim anim;
  anim.kind = comp.transition();
  anim.opening = opening;
  anim.duration = comp.transition_time();
  const bool shown = panel.visible();
  if (anim.kind == ui_panel_transition::none || anim.duration <= 0.0f || (!opening && !shown)) {
    if (!opening)
      panel["visible"_key] = false;
    return;
  }
  if (anim.kind == ui_panel_transition::animation)
    if (auto* ac = dynamic_cast<animation_component*>(panel.find_component("AnimationComponent"_key)))
      ac->play(opening ? "open" : "close");
  apply_anim(panel, anim);
  ps.anims.emplace(id, std::move(anim));
}

void ui_manager::animate_panels(scene& sc, float dt) {
  scene_panels& ps = *panels_[sc.serial()];
  std::vector<std::uint32_t> done;
  for (auto& [id, anim] : ps.anims) {
    anim.t = anim.duration > 0.0f ? std::min(1.0f, anim.t + dt / anim.duration) : 1.0f;
    if (object* obj = ps.find(id))
      apply_anim(*obj, anim);
    if (anim.t >= 1.0f)
      done.push_back(id);
  }
  for (std::uint32_t id : done) {
    panel_anim anim = std::move(ps.anims[id]);
    ps.anims.erase(id);
    finish_anim(sc, id, anim);
  }
}

bool ui_manager::open_panel(scene& sc, object& panel) {
  sc.ensure_object_index();
  auto* comp = panel_of(panel);
  object* canvas = root_canvas_of(panel);
  if (!comp || !canvas)
    return false;
  if (!panels_[sc.serial()])
    sync_panels(sc);
  scene_panels& ps = *panels_[sc.serial()];
  ps.objects[panel.id().id] = &panel;
  ps.seen.insert(panel.id().id);
  auto& stack = ps.stacks[canvas->id().id];
  const std::uint32_t id = panel.id().id;
  if (auto it = std::find(stack.begin(), stack.end(), id); it != stack.end()) {
    // Already open: pop back to it.
    if (it + 1 != stack.end())
      if (object* above = ps.find(*(it + 1)))
        close_panel(sc, *above);
    return true;
  }
  if (!stack.empty()) {
    const std::uint32_t top = stack.back();
    if (object* top_obj = ps.find(top)) {
      if (object* f = focused_ ? ps.find(focused_) : nullptr; f && is_under(*f, top))
        ps.last_focus[top] = focused_;
      if (comp->hide_below()) {
        if (auto a = ps.anims.find(top); a != ps.anims.end()) {
          panel_anim anim = std::move(a->second);
          ps.anims.erase(a);
          finish_anim(sc, top, anim);
        }
        (*top_obj)["visible"_key] = false;
      }
    }
  }
  stack.push_back(id);
  comp->set_open(true);
  panel["visible"_key] = true;
  start_anim(sc, panel, *comp, true);
  if (audio_ && !comp->open_sound().empty())
    audio_->play_ui_sound(comp->open_sound(), 1.0f);
  publish("ui_panel_opened"_key, id);
  want_default_focus_ = true;
  want_focus_ = 0;
  panel_opened_ = true;
  update_pause(sc);
  return true;
}

bool ui_manager::close_panel(scene& sc, object& panel) {
  sc.ensure_object_index();
  object* canvas = root_canvas_of(panel);
  auto slot = panels_.find(sc.serial());
  if (!canvas || slot == panels_.end() || !slot->second)
    return false;
  scene_panels& ps = *slot->second;
  auto& stack = ps.stacks[canvas->id().id];
  auto it = std::find(stack.begin(), stack.end(), panel.id().id);
  if (it == stack.end())
    return false;
  std::vector<std::uint32_t> closing(it, stack.end());
  stack.erase(it, stack.end());
  for (auto c = closing.rbegin(); c != closing.rend(); ++c) {
    object* obj = ps.find(*c);
    auto* comp = obj ? panel_of(*obj) : nullptr;
    if (!comp)
      continue;
    comp->set_open(false);
    start_anim(sc, *obj, *comp, false);
    if (audio_ && !comp->close_sound().empty())
      audio_->play_ui_sound(comp->close_sound(), 1.0f);
    publish("ui_panel_closed"_key, *c);
  }
  if (!stack.empty()) {
    const std::uint32_t top = stack.back();
    if (object* top_obj = ps.find(top)) {
      (*top_obj)["visible"_key] = true;
      auto* comp = panel_of(*top_obj);
      auto remembered = ps.last_focus.find(top);
      if (comp && comp->remember_focus() && remembered != ps.last_focus.end()) {
        want_focus_ = remembered->second;
        want_default_focus_ = false;
      } else {
        want_default_focus_ = true;
      }
    }
  } else {
    want_default_focus_ = true;
  }
  update_pause(sc);
  return true;
}

bool ui_manager::back(scene& sc, bool cancel) {
  auto slot = panels_.find(sc.serial());
  if (slot == panels_.end() || !slot->second)
    return false;
  scene_panels& ps = *slot->second;
  for (auto& [lyr, canvas] : front_canvases(sc)) {
    auto st = ps.stacks.find(canvas->id().id);
    if (st == ps.stacks.end() || st->second.empty())
      continue;
    object* top = ps.find(st->second.back());
    auto* comp = top ? panel_of(*top) : nullptr;
    if (!comp || (cancel && !comp->close_on_back()))
      return false;
    return close_panel(sc, *top);
  }
  return false;
}

std::vector<std::uint32_t> ui_manager::panel_stack(const scene& sc, const object& canvas) const {
  auto slot = panels_.find(sc.serial());
  if (slot == panels_.end() || !slot->second)
    return {};
  auto st = slot->second->stacks.find(canvas.id().id);
  return st == slot->second->stacks.end() ? std::vector<std::uint32_t>{} : st->second;
}

// ── Focus and navigation (DESIGN 5.6) ───────────────────────────────────────

void ui_manager::set_focus(scene&, object* widget, bool visible) {
  const std::uint32_t id = widget ? widget->id().id : 0U;
  focus_visible_ = visible && id != 0;
  if (id == focused_)
    return;
  const std::uint32_t previous = focused_;
  focused_ = id;
  if (editing_ && editing_ != id)
    editing_ = 0; // leaving a text input ends its editing
  if (id == 0)
    return;
  auto params = std::make_shared<dynamic>();
  (*params)["previous"_rkey] = hash_t{previous}; // unsigned in scripts, like Ref.object_id
  publish("ui_focus_changed"_key, id, dynamic_ptr{params});
}

void ui_manager::navigate(scene& sc, const nav_scope& scope, const ui_nav_input& nav, float dt) {
  scene_panels& ps = *panels_[sc.serial()];
  auto focus_obj = [&](int index) { return index >= 0 ? scope.candidates[index].obj : nullptr; };

  if (focus_requested_) {
    focus_requested_ = false;
    set_focus(sc, focus_request_ ? ps.find(focus_request_) : nullptr, true);
    want_default_focus_ = false;
    want_focus_ = 0;
  }
  if (want_focus_ && scope.index_of(want_focus_) >= 0) {
    set_focus(sc, ps.find(want_focus_), focus_visible_);
    want_focus_ = 0;
    want_default_focus_ = false;
  } else if (want_default_focus_ || (focused_ && scope.index_of(focused_) < 0) ||
             (!focused_ && !scope.candidates.empty())) {
    int index = scope.candidates.empty() ? -1 : 0;
    if (auto* panel = scope.root ? panel_of(*scope.root) : nullptr) {
      if (object* target = ref(sc, panel->default_focus()); target && scope.index_of(target->id().id) >= 0)
          index = scope.index_of(target->id().id);
    }
    set_focus(sc, focus_obj(index), focus_visible_);
    want_default_focus_ = false;
    want_focus_ = 0;
  }

  const bool submit = nav.submit && !last_nav_.submit;
  // The press that opened a panel (Escape as a game's pause key) does not
  // also close it.
  const bool opened = std::exchange(panel_opened_, false);
  const bool cancel = nav.cancel && !last_nav_.cancel && !opened;
  const bool tab = nav.focus_next && !last_nav_.focus_next;
  last_nav_ = nav;
  const int current = scope.index_of(focused_);

  if (auto dir = repeater_.update(ui_nav_direction(nav.navigate), dt); dir && current >= 0) {
    if (!focus_visible_) {
      focus_visible_ = true; // the first press shows the focus
    } else if (!nav_adjust(sc, *scope.candidates[current].obj, *scope.candidates[current].widget, *dir)) {
      // Sliders, scrollbars and selectors use the directions along their
      // axis themselves; any other direction moves the focus.
      const auto& from = scope.candidates[current];
      object* target = nullptr;
      const ui_nav_mode mode = from.widget->nav_mode();
      const bool horizontal = *dir == ui_nav_dir::left || *dir == ui_nav_dir::right;
      const bool automatic = mode == ui_nav_mode::automatic || (mode == ui_nav_mode::horizontal && horizontal) ||
                             (mode == ui_nav_mode::vertical && !horizontal);
      if (const bison::key_t id = from.widget->nav_target(*dir); id.id != 0U) {
        if (object* t = ref(sc, id); t && scope.index_of(t->id().id) >= 0)
          target = t;
      } else if (automatic) {
        std::vector<ui_nav_candidate> cands;
        cands.reserve(scope.candidates.size());
        for (const auto& c : scope.candidates)
          cands.push_back({c.obj->id().id, c.centre});
        if (auto picked = ui_pick_neighbour(from.centre, *dir, cands, from.obj->id().id))
          target = ps.find(*picked);
      }
      if (target)
        set_focus(sc, target, true);
    }
  }
  if (nav_edit_ && !ui_nav_direction(nav.navigate)) { // navigation stopped: commit
    if (object* obj = ps.find(nav_edit_))
      if (auto* slider = dynamic_cast<ui_slider_component*>(obj->find_component("UiSliderComponent"_key)))
        commit_slider(sc, *obj, *slider);
    nav_edit_ = 0;
  }
  if (scope.root) {
    if (nav.page_prev && !last_page_prev_)
      page_tabs(sc, *scope.root, -1);
    if (nav.page_next && !last_page_next_)
      page_tabs(sc, *scope.root, 1);
  }
  last_page_prev_ = nav.page_prev;
  last_page_next_ = nav.page_next;
  if (tab && !scope.candidates.empty()) {
    const int next = current < 0 ? 0 : (current + 1) % static_cast<int>(scope.candidates.size());
    set_focus(sc, focus_obj(next), true);
  }
  if (submit && focused_) {
    const int index = scope.index_of(focused_);
    focus_visible_ = index >= 0;
    if (index >= 0) {
      ui_interactable* w = scope.candidates[index].widget;
      object& obj = *scope.candidates[index].obj;
      if (auto* button = dynamic_cast<ui_button_component*>(w); button && button->interactable())
        fire_click(sc, obj, *button);
      else if (auto* dropdown = dynamic_cast<ui_dropdown_component*>(w); dropdown && dropdown->interactable())
        open_dropdown(sc, obj, *dropdown);
      else if (auto* input = dynamic_cast<ui_text_input_component*>(w); input && input->interactable())
        begin_edit(sc, obj);
      else if (auto* toggle = dynamic_cast<ui_toggle_component*>(w); toggle && toggle->interactable()) {
        play(*toggle, "press_sound");
        user_toggle(sc, obj, *toggle, !toggle->is_on());
      }
    }
  }
  if (cancel) {
    if (editing_)
      end_edit(sc); // Escape stops typing before it closes panels
    else
      back(sc, true);
  }
}

// ── Value widgets (DESIGN 6.3, 6.4, 6.6, 6.7, 6.9) ──────────────────────────

namespace {

/// Shows fraction @p t of @p fill: its `"fill_amount"` when it has a fill
/// method, else its anchors along the direction.
void show_fill(object& fill, float t, ui_fill_direction d) {
  t = std::clamp(t, 0.0f, 1.0f);
  if (auto* mesh = comp_of<sprite_component>(fill, "SpriteComponent"_key);
      mesh && mesh->get_as<key_t>("fill_method"_key, "None"_key).id != "None"_key.id) {
    if (std::fabs(mesh->get_as<float>("fill_amount"_key, 1.0f) - t) > 1e-5f) {
      (*mesh)["fill_amount"_key] = t;
      mesh->queue_sprite_sync();
    }
    return;
  }
  auto* rc = comp_of<ui_rect_component>(fill, "UiRectComponent"_key);
  if (!rc)
    return;
  ui::rect_spec spec = rc->spec();
  vec2 lo = spec.anchor_min, hi = spec.anchor_max;
  switch (d) {
  case ui_fill_direction::left_to_right:
    lo.x = 0.0f, hi.x = t;
    break;
  case ui_fill_direction::right_to_left:
    lo.x = 1.0f - t, hi.x = 1.0f;
    break;
  case ui_fill_direction::top_to_bottom: // +y is down
    lo.y = 0.0f, hi.y = t;
    break;
  case ui_fill_direction::bottom_to_top:
    lo.y = 1.0f - t, hi.y = 1.0f;
    break;
  }
  if (!near(lo, spec.anchor_min) || !near(hi, spec.anchor_max))
    rc->set_anchors(lo, hi);
}

/// Places @p handle's anchors over [t, t + size] of the track (a point for
/// size 0) along the direction.
void place_handle(object& handle, float t, float size, ui_fill_direction d) {
  auto* rc = comp_of<ui_rect_component>(handle, "UiRectComponent"_key);
  if (!rc)
    return;
  ui::rect_spec spec = rc->spec();
  vec2 lo = spec.anchor_min, hi = spec.anchor_max;
  const float a = t, b = std::min(1.0f, t + size);
  switch (d) {
  case ui_fill_direction::left_to_right:
    lo.x = a, hi.x = b;
    break;
  case ui_fill_direction::right_to_left:
    lo.x = 1.0f - b, hi.x = 1.0f - a;
    break;
  case ui_fill_direction::top_to_bottom:
    lo.y = a, hi.y = b;
    break;
  case ui_fill_direction::bottom_to_top:
    lo.y = 1.0f - b, hi.y = 1.0f - a;
    break;
  }
  if (!near(lo, spec.anchor_min) || !near(hi, spec.anchor_max))
    rc->set_anchors(lo, hi);
}

/// The fraction of @p obj's track under @p point (layer space).
float track_fraction(object& obj, vec2 point, ui_fill_direction d) {
  auto* rc = comp_of<ui_rect_component>(obj, "UiRectComponent"_key);
  if (!rc)
    return 0.0f;
  const rect r = rc->laid_out_rect();
  const vec2 local = obj.world_transform().inverse().apply(point);
  const vec2 size = size_of(r);
  const float u = size.x > 0.0f ? (local.x - r.min.x) / size.x : 0.0f;
  const float v = size.y > 0.0f ? (local.y - r.min.y) / size.y : 0.0f;
  switch (d) {
  case ui_fill_direction::left_to_right:
    return std::clamp(u, 0.0f, 1.0f);
  case ui_fill_direction::right_to_left:
    return std::clamp(1.0f - u, 0.0f, 1.0f);
  case ui_fill_direction::top_to_bottom:
    return std::clamp(v, 0.0f, 1.0f);
  case ui_fill_direction::bottom_to_top:
    break;
  }
  return std::clamp(1.0f - v, 0.0f, 1.0f);
}

/// The sign a navigation direction moves a value growing along @p d (0:
/// across the axis, not consumed).
int nav_sign(ui_nav_dir dir, ui_fill_direction d) {
  switch (d) {
  case ui_fill_direction::left_to_right:
    return dir == ui_nav_dir::right ? 1 : dir == ui_nav_dir::left ? -1 : 0;
  case ui_fill_direction::right_to_left:
    return dir == ui_nav_dir::left ? 1 : dir == ui_nav_dir::right ? -1 : 0;
  case ui_fill_direction::top_to_bottom:
    return dir == ui_nav_dir::down ? 1 : dir == ui_nav_dir::up ? -1 : 0;
  case ui_fill_direction::bottom_to_top:
    break;
  }
  return dir == ui_nav_dir::up ? 1 : dir == ui_nav_dir::down ? -1 : 0;
}

float fraction(float v, float lo, float hi) {
  return hi != lo ? std::clamp((v - lo) / (hi - lo), 0.0f, 1.0f) : 0.0f;
}

} // namespace

void ui_manager::value_changed(scene&, object& obj, const field& value, bool committed, int32_t index) {
  auto params = std::make_shared<dynamic>();
  if (!value.is<std::monostate>())
    (*params)["value"_rkey] = value;
  if (index >= 0)
    (*params)["index"_rkey] = index;
  publish(committed ? "ui_value_committed"_key : "ui_value_changed"_key, obj.id().id, dynamic_ptr{params});
}

void ui_manager::user_toggle(scene& sc, object& obj, ui_toggle_component& t, bool on) {
  if (pick_dropdown_item(sc, obj))
    return;
  object* group_obj = ref_field(sc, t, "group"_key);
  auto* group = group_obj ? comp_of<ui_toggle_group_component>(*group_obj, "UiToggleGroupComponent"_key) : nullptr;
  if (!on && group && !group->allow_none())
    return; // a radio button turns off only by another turning on
  if (t.is_on() == on)
    return;
  auto set = [&](object& o, ui_toggle_component& tc, bool value) {
    tc["is_on"_key] = value;
    tc.last_on = value;
    auto params = std::make_shared<dynamic>();
    (*params)["value"_rkey] = value;
    publish("ui_toggle"_key, o.id().id, dynamic_ptr{params});
    value_changed(sc, o, field{value}, false);
  };
  if (group && on) { // turn the other members off first
    scene_panels& ps = *panels_[sc.serial()];
    for (object* o : ps.ordered) {
      auto* other = comp_of<ui_toggle_component>(*o, "UiToggleComponent"_key);
      if (!other || other == &t || !other->is_on())
        continue;
      if (ref_field(sc, *other, "group"_key) == group_obj)
        set(*o, *other, false);
    }
  }
  set(obj, t, on);
  if (group) {
    const std::string name = on ? obj.get_as<std::string>("name"_key, std::string{}) : std::string{};
    if (group->value() != name) {
      (*group)["value"_key] = name;
      group->applied_value = name;
      value_changed(sc, *group_obj, field{name}, false);
    }
  }
}

std::vector<ui_option> ui_manager::options_of(const ui_selector_component& s) const {
  const key_t source = s.get_as<key_t>("options_source"_key, "List"_key);
  if (source.id == "Resolutions"_key.id || source.id == "DisplayModes"_key.id) {
    std::vector<ui_option> out;
    const bool sizes = source.id == "Resolutions"_key.id;
    for (const display_mode& m : video_ ? video_->display_modes() : std::vector<display_mode>{}) {
      const std::string value = sizes ? format_resolution(m) : format_display_mode(m);
      if (std::any_of(out.begin(), out.end(), [&](const ui_option& o) { return o.value == value; }))
        continue;
      std::string label = std::to_string(m.width) + " x " + std::to_string(m.height);
      if (!sizes && m.refresh_rate > 0.0f)
        label += " @ " + std::to_string(static_cast<int>(std::lround(m.refresh_rate))) + " Hz";
      out.push_back({label, value});
    }
    return out;
  }
  if (source.id == "Languages"_key.id) {
    std::vector<ui_option> out;
    if (localization_)
      for (const auto& lang : localization_->languages())
        out.push_back({lang.name.empty() ? lang.code : lang.name, lang.code});
    return out;
  }
  return s.list_options();
}

void ui_manager::step_selector(scene& sc, object& obj, ui_selector_component& s, int delta) {
  const auto options = options_of(s);
  const int n = static_cast<int>(options.size());
  if (n == 0 || delta == 0)
    return;
  int index = std::clamp(s.index(), 0, n - 1) + delta;
  if (s.wrap())
    index = ((index % n) + n) % n;
  index = std::clamp(index, 0, n - 1);
  if (index == s.index())
    return;
  s["index"_key] = static_cast<int32_t>(index);
  s["value"_key] = options[static_cast<std::size_t>(index)].value;
  s.applied_value = options[static_cast<std::size_t>(index)].value;
  value_changed(sc, obj, field{options[static_cast<std::size_t>(index)].value}, false, index);
}

void ui_manager::set_slider(scene& sc, object& obj, ui_slider_component& s, float v) {
  v = s.constrain(v);
  if (!s.edit_start)
    s.edit_start = s.value();
  if (std::fabs(v - s.value()) < 1e-6f)
    return;
  s["value"_key] = v;
  value_changed(sc, obj, field{v}, false);
}

void ui_manager::commit_slider(scene& sc, object& obj, ui_slider_component& s) {
  if (!s.edit_start)
    return;
  const float start = *s.edit_start;
  s.edit_start.reset();
  if (std::fabs(start - s.value()) < 1e-6f)
    return;
  value_changed(sc, obj, field{s.value()}, true);
}

void ui_manager::set_scrollbar(scene& sc, object& obj, ui_scrollbar_component& s, float v) {
  v = s.constrain(v);
  if (std::fabs(v - s.value()) < 1e-6f)
    return;
  s["value"_key] = v;
  value_changed(sc, obj, field{v}, false);
}

bool ui_manager::nav_adjust(scene& sc, object& obj, ui_interactable& w, ui_nav_dir dir) {
  if (auto* input = dynamic_cast<ui_text_input_component*>(&w); input && editing_ == obj.id().id)
    return dir == ui_nav_dir::left || dir == ui_nav_dir::right || input->multiline();
  if (auto* slider = dynamic_cast<ui_slider_component*>(&w)) {
    const int sign = nav_sign(dir, slider->direction());
    if (sign == 0)
      return false;
    nav_edit_ = obj.id().id;
    set_slider(sc, obj, *slider, slider->value() + static_cast<float>(sign) * slider->nav_step());
    return true;
  }
  if (auto* bar = dynamic_cast<ui_scrollbar_component*>(&w)) {
    const int sign = nav_sign(dir, bar->direction());
    if (sign == 0)
      return false;
    const int32_t n = bar->steps();
    const float step = n > 1 ? 1.0f / static_cast<float>(n - 1) : 0.1f;
    set_scrollbar(sc, obj, *bar, bar->value() + static_cast<float>(sign) * step);
    return true;
  }
  if (auto* selector = dynamic_cast<ui_selector_component*>(&w)) {
    if (dir != ui_nav_dir::left && dir != ui_nav_dir::right)
      return false;
    step_selector(sc, obj, *selector, dir == ui_nav_dir::right ? 1 : -1);
    return true;
  }
  return false;
}

void ui_manager::drag_value(scene& sc, object& obj, ui_interactable& w, vec2 point, bool pressed) {
  if (auto* input = dynamic_cast<ui_text_input_component*>(&w)) {
    text_pointer(sc, obj, *input, point, pressed);
    return;
  }
  if (auto* slider = dynamic_cast<ui_slider_component*>(&w)) {
    const float t = track_fraction(obj, point, slider->direction());
    const float lo = slider->min_value(), hi = slider->max_value();
    if (pressed) {
      slider->edit_start = slider->value();
      slider->dragging = true;
      const bool step_mode = slider->get_as<key_t>("track_click"_key, "Jump"_key).id == "Step"_key.id;
      object* handle = ref_field(sc, *slider, "handle"_key);
      bool on_handle = false;
      if (handle)
        if (auto* hr = comp_of<ui_rect_component>(*handle, "UiRectComponent"_key))
          on_handle = hr->laid_out_rect().contains(handle->world_transform().inverse().apply(point));
      if (step_mode && !on_handle) {
        slider->dragging = false; // one step towards the press
        const float target = lo + (hi - lo) * t;
        const float sign = target > slider->value() ? 1.0f : -1.0f;
        set_slider(sc, obj, *slider, slider->value() + sign * slider->nav_step());
        return;
      }
    }
    if (slider->dragging)
      set_slider(sc, obj, *slider, lo + (hi - lo) * t);
    return;
  }
  if (auto* bar = dynamic_cast<ui_scrollbar_component*>(&w)) {
    const float t = track_fraction(obj, point, bar->direction());
    const float size = std::clamp(bar->size(), 0.0f, 1.0f);
    const float start = bar->value() * (1.0f - size);
    if (pressed) {
      if (t >= start && t <= start + size) {
        bar->grab = t - start;
      } else { // page towards the press: the handle moves by its length
        bar->grab.reset();
        const float page = size < 1.0f ? size / (1.0f - size) : 1.0f;
        set_scrollbar(sc, obj, *bar, bar->value() + (t < start ? -page : page));
        return;
      }
    }
    if (bar->grab && size < 1.0f)
      set_scrollbar(sc, obj, *bar, (t - *bar->grab) / (1.0f - size));
  }
}

void ui_manager::page_tabs(scene& sc, object& root, int delta) {
  scene_panels& ps = *panels_[sc.serial()];
  object* group_obj = nullptr;
  for (object* o : ps.ordered)
    if (auto* g = comp_of<ui_toggle_group_component>(*o, "UiToggleGroupComponent"_key);
        g && g->pages() && is_under(*o, root.id().id) && visible_in_tree(*o)) {
      group_obj = o;
      break;
    }
  if (!group_obj)
    return;
  std::vector<std::pair<object*, ui_toggle_component*>> members;
  for (object* o : ps.ordered)
    if (auto* t = comp_of<ui_toggle_component>(*o, "UiToggleComponent"_key))
      if (t->interactable() && ref_field(sc, *t, "group"_key) == group_obj)
        members.emplace_back(o, t);
  if (members.empty())
    return;
  const int n = static_cast<int>(members.size());
  int active = 0;
  for (int i = 0; i < n; ++i)
    if (members[static_cast<std::size_t>(i)].second->is_on())
      active = i;
  const int next = ((active + delta) % n + n) % n;
  auto& [obj, toggle] = members[static_cast<std::size_t>(next)];
  user_toggle(sc, *obj, *toggle, true);
}

namespace {

/// A selector, or a dropdown (which is one).
ui_selector_component* selector_of(object& obj) {
  if (auto* s = comp_of<ui_selector_component>(obj, "UiSelectorComponent"_key))
    return s;
  return comp_of<ui_selector_component>(obj, "UiDropdownComponent"_key);
}

} // namespace

void ui_manager::sync_values(scene& sc, float dt) {
  scene_panels& ps = *panels_[sc.serial()];

  // Toggle groups: exclusivity, external value writes, pages.
  std::unordered_map<object*, std::vector<std::pair<object*, ui_toggle_component*>>> groups;
  for (object* o : ps.ordered)
    if (auto* t = comp_of<ui_toggle_component>(*o, "UiToggleComponent"_key))
      if (object* g = ref_field(sc, *t, "group"_key))
        if (g->find_component("UiToggleGroupComponent"_key))
          groups[g].emplace_back(o, t);
  for (auto& [gobj, members] : groups) {
    auto* group = comp_of<ui_toggle_group_component>(*gobj, "UiToggleGroupComponent"_key);
    const std::string value = group->value();
    if (group->applied_value && *group->applied_value != value) {
      // Written from outside (a binding, a script): show that member.
      for (auto& [o, t] : members)
        if (t->is_on() != (o->get_as<std::string>("name"_key, std::string{}) == value))
          (*t)["is_on"_key] = !t->is_on();
    }
    // At most one on: a newly-on member wins.
    std::pair<object*, ui_toggle_component*> active{nullptr, nullptr};
    for (auto& m : members)
      if (m.second->is_on() && (!active.first || !m.second->last_on.value_or(false)))
        active = m;
    for (auto& m : members)
      if (m.second->is_on() && m.first != active.first)
        (*m.second)["is_on"_key] = false;
    if (!active.first && !group->allow_none() && !members.empty()) {
      active = members.front();
      (*active.second)["is_on"_key] = true;
    }
    const std::string name = active.first ? active.first->get_as<std::string>("name"_key, std::string{}) : "";
    if (group->value() != name)
      (*group)["value"_key] = name;
    group->applied_value = name;
    if (group->pages())
      for (auto& [o, t] : members)
        if (object* page = ref_field(sc, *t, "page"_key))
          set_visible(*page, t->is_on());
  }

  for (object* o : ps.ordered) {
    if (auto* t = comp_of<ui_toggle_component>(*o, "UiToggleComponent"_key)) {
      const bool on = t->is_on();
      t->last_on = on;
      if (object* check = ref_field(sc, *t, "checkmark"_key))
        set_visible(*check, on);
      const std::string image = t->get_as<std::string>(on ? "on_image"_key : "off_image"_key, std::string{});
      if (!image.empty()) {
        object* target = ref(sc, t->target_ref());
        if (!target)
          target = o;
        if (t->transition() == ui_transition::sprite_swap)
          t->base_image = image; // states without their own image show it
        else if (auto* mesh = comp_of<sprite_component>(*target, "SpriteComponent"_key); mesh && mesh->image() != image)
          mesh->set_image(image);
      }
    } else if (auto* s = selector_of(*o)) {
      const auto options = options_of(*s);
      const int n = static_cast<int>(options.size());
      if (n == 0)
        continue;
      const std::string value = s->get_as<std::string>("value"_key, std::string{});
      // A value written from outside (a binding, a script; or the saved
      // value on the first pass) selects its option. One that matches no
      // option is kept and shown as it is -- e.g. a window size the
      // display does not list -- rather than replaced (a bound widget
      // would write the replacement back to its source).
      const bool external = !value.empty() && (!s->applied_value || *s->applied_value != value);
      bool matched = false;
      if (external)
        for (int i = 0; i < n && !matched; ++i)
          if (options[static_cast<std::size_t>(i)].value == value) {
            matched = true;
            if (s->index() != i)
              (*s)["index"_key] = static_cast<int32_t>(i);
          }
      const int index = std::clamp(s->index(), 0, n - 1);
      if (index != s->index())
        (*s)["index"_key] = static_cast<int32_t>(index);
      if (external)
        s->kept_at_index = matched ? std::nullopt : std::optional<int32_t>{index};
      else if (s->kept_at_index && *s->kept_at_index != index)
        s->kept_at_index.reset(); // the player or a script picked an option
      const bool keep_value = s->kept_at_index.has_value();
      const ui_option kept{value, value};
      const ui_option& option = keep_value ? kept : options[static_cast<std::size_t>(index)];
      if (value != option.value)
        (*s)["value"_key] = option.value;
      s->applied_value = option.value;
      object* label = ref(sc, s->label_ref());
      if (!label)
        label = first_text_child(*o);
      if (label)
        set_label(*label, option.label, option.label, option.value);
      const bool wrap = s->wrap();
      for (const bool next : {false, true}) {
        object* button = ref_field(sc, *s, next ? "next_button"_key : "prev_button"_key);
        auto* bw = button ? widget_of(*button) : nullptr;
        const bool enabled = wrap || (next ? index < n - 1 : index > 0);
        if (bw && bw->interactable() != enabled)
          (*bw)["interactable"_key] = enabled;
      }
      if (object* indicator = ref_field(sc, *s, "indicator"_key)) {
        int i = 0;
        for (object* pip : ordered_children(*indicator)) {
          if (auto* mesh = comp_of<sprite_component>(*pip, "SpriteComponent"_key)) {
            color4 c = mesh->color();
            const float a = i == index ? 1.0f : 0.35f;
            if (std::fabs(c.a - a) > 1e-4f)
              mesh->set_color({c.r, c.g, c.b, a});
          }
          ++i;
        }
      }
    } else if (auto* sl = comp_of<ui_slider_component>(*o, "UiSliderComponent"_key)) {
      const float v = sl->constrain(sl->value());
      if (std::fabs(v - sl->value()) > 1e-6f)
        (*sl)["value"_key] = v;
      const float t = fraction(v, sl->min_value(), sl->max_value());
      if (object* fill = ref_field(sc, *sl, "fill"_key))
        show_fill(*fill, t, sl->direction());
      if (object* handle = ref_field(sc, *sl, "handle"_key))
        place_handle(*handle, t, 0.0f, sl->direction());
      if (object* label = ref_field(sc, *sl, "value_label"_key)) {
        const std::string format = sl->get_as<std::string>("value_format"_key, std::string{"{0}"});
        const std::string text = ui_format_value(format, v, sl->max_value(), t);
        set_label(*label, format, text, ui_format_value("{0}", v, sl->max_value(), t));
      }
    } else if (auto* bar = comp_of<ui_scrollbar_component>(*o, "UiScrollbarComponent"_key)) {
      const float v = bar->constrain(bar->value());
      if (std::fabs(v - bar->value()) > 1e-6f)
        (*bar)["value"_key] = v;
      const float size = std::clamp(bar->size(), 0.0f, 1.0f);
      if (object* handle = ref_field(sc, *bar, "handle"_key))
        place_handle(*handle, v * (1.0f - size), size, bar->direction());
    } else if (auto* pb = comp_of<ui_progress_bar_component>(*o, "UiProgressBarComponent"_key)) {
      const float target = fraction(pb->value(), pb->min_value(), pb->max_value());
      const float smoothing = pb->get_as<float>("smoothing"_key, 0.0f);
      if (!pb->shown) {
        pb->shown = target;
        pb->from = pb->target = target;
        pb->elapsed = smoothing;
      }
      if (std::fabs(target - pb->target) > 1e-6f) {
        if (target < pb->target)
          pb->trail_wait = pb->get_as<float>("delay"_key, 0.5f);
        pb->from = *pb->shown;
        pb->target = target;
        pb->elapsed = 0.0f;
      }
      pb->elapsed += dt;
      pb->shown = smoothing > 0.0f ? pb->from + (pb->target - pb->from) * std::min(1.0f, pb->elapsed / smoothing)
                                   : pb->target;
      if (!pb->trail || *pb->trail < *pb->shown) {
        pb->trail = *pb->shown;
      } else {
        float move = dt; // seconds of catching up this frame, after the delay
        if (pb->trail_wait > 0.0f) {
          pb->trail_wait -= dt;
          move = pb->trail_wait < 0.0f ? -pb->trail_wait : 0.0f;
          pb->trail_wait = std::max(0.0f, pb->trail_wait);
        }
        pb->trail = std::max(*pb->shown, *pb->trail - pb->get_as<float>("catch_up_speed"_key, 1.0f) * move);
      }
      const ui_fill_direction d = [&] {
        const key_t k = pb->get_as<key_t>("direction"_key, "LeftToRight"_key);
        return k.id == "RightToLeft"_key.id   ? ui_fill_direction::right_to_left
            : k.id == "BottomToTop"_key.id ? ui_fill_direction::bottom_to_top
            : k.id == "TopToBottom"_key.id ? ui_fill_direction::top_to_bottom
                                           : ui_fill_direction::left_to_right;
      }();
      object* fill = ref_field(sc, *pb, "fill"_key);
      if (!fill)
        for (object* child : ordered_children(*o))
          if (child->find_component("SpriteComponent"_key)) {
            fill = child;
            break;
          }
      if (fill) {
        show_fill(*fill, *pb->shown, d);
        if (const auto keys = pb->gradient(); !keys.empty())
          if (auto* mesh = comp_of<sprite_component>(*fill, "SpriteComponent"_key)) {
            const color4 c = ui_gradient_at(keys, *pb->shown);
            const color4 now = mesh->color();
            if (std::fabs(now.r - c.r) + std::fabs(now.g - c.g) + std::fabs(now.b - c.b) + std::fabs(now.a - c.a) > 1e-4f)
              mesh->set_color(c);
          }
      }
      if (object* trail = ref_field(sc, *pb, "delayed_fill"_key))
        show_fill(*trail, *pb->trail, d);
      if (object* label = ref_field(sc, *pb, "value_label"_key)) {
        const std::string format = pb->get_as<std::string>("value_format"_key, std::string{"{0}"});
        set_label(*label, format, ui_format_value(format, pb->value(), pb->max_value(), target),
                  ui_format_value("{0}", pb->value(), pb->max_value(), target));
      }
    }
  }
}

vec2 ui_manager::view_size() const {
  return view_ && view_->zoom > 0.0f ? view_->size / view_->zoom : vec2{0.0f, 0.0f};
}

bool ui_manager::process_input(scene& sc, const view_2d& base, const ui_pointer& pointer, float dt,
                               const ui_nav_input& nav, const ui_text_entry& text) {
  view_ = base;
  pointer_ = pointer;
  // Panels: new ones, script requests, transitions.
  sync_panels(sc);
  scene_panels& ps = *panels_[sc.serial()];
  {
    std::vector<std::pair<object*, int>> requests;
    for (auto& [id, obj] : ps.objects)
      if (auto* p = panel_of(*obj))
        if (const int r = p->take_request())
          requests.emplace_back(obj, r);
    for (auto& [id, open] : std::exchange(panel_requests_, {}))
      if (object* obj = ps.find(id))
        requests.emplace_back(obj, open ? 1 : -1);
    for (auto& [obj, r] : requests)
      r > 0 ? open_panel(sc, *obj) : close_panel(sc, *obj);
    if (std::exchange(back_requested_, false))
      back(sc);
  }
  animate_panels(sc, dt);
  // Dropdowns open on request and drop the item clones of closed lists
  // here, before this frame collects its elements.
  sync_dropdowns(sc);
  std::unordered_set<std::uint32_t> closing;
  for (auto& [id, anim] : ps.anims)
    if (!anim.opening)
      closing.insert(id);
  auto in_closing = [&](const object& obj) {
    for (const object* o = &obj; o; o = parent_of(*o))
      if (closing.count(o->id().id))
        return true;
    return false;
  };

  // The canvases, front first: later layers draw over earlier ones.
  const auto canvases = front_canvases(sc);

  // Hit test: top-most element first, within its masks; a modal panel
  // takes every pointer event of its canvas and those behind it.
  std::vector<ui_element_ref> all;
  std::vector<std::pair<object*, std::vector<ui_element_ref>>> per_canvas;
  object* hit = nullptr;
  ui_interactable* hit_widget = nullptr;
  bool blocked = false;
  for (auto& [lyr, canvas] : canvases) {
    std::vector<ui_element_ref> elements;
    collect_elements(*canvas, *lyr, elements);
    std::erase_if(elements, [&](const ui_element_ref& e) { return in_closing(*e.obj); });
    std::uint32_t top = 0;
    if (auto st = ps.stacks.find(canvas->id().id); st != ps.stacks.end() && !st->second.empty())
      top = st->second.back();
    object* top_obj = top ? ps.find(top) : nullptr;
    auto* top_panel = top_obj ? panel_of(*top_obj) : nullptr;
    const bool modal = top_panel && top_panel->modal();
    if (modal) // below a modal panel nothing takes input
      std::erase_if(elements, [&](const ui_element_ref& e) { return !is_under(*e.obj, top); });
    if (pointer.inside && !hit && !blocked) {
      const vec2 point = layer_view(base, *lyr).to_world(pointer.screen);
      for (auto it = elements.rbegin(); it != elements.rend(); ++it) {
        if (!it->widget && !it->rect->blocks_input())
          continue;
        if (dynamic_cast<ui_touch_control*>(it->widget))
          continue; // a finger's, not the pointer's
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
      if (!hit && modal)
        blocked = true;
    }
    all.insert(all.end(), elements.begin(), elements.end());
    per_canvas.emplace_back(top_obj ? top_obj : canvas, std::move(elements));
  }

  top_panel_ = 0;
  for (auto& [c, elements] : per_canvas)
    if (c->find_component("UiPanelComponent"_key)) {
      top_panel_ = c->id().id;
      break;
    }

  {
    std::vector<ui_element_ref> back_to_front;
    for (auto it = per_canvas.rbegin(); it != per_canvas.rend(); ++it)
      back_to_front.insert(back_to_front.end(), it->second.begin(), it->second.end());
    sync_touch_controls(sc, base, back_to_front);
  }

  // Pointer use hides the focus highlight.
  if (pointer.inside && last_pointer_screen_ &&
      (std::fabs(pointer.screen.x - last_pointer_screen_->x) > 0.5f ||
          std::fabs(pointer.screen.y - last_pointer_screen_->y) > 0.5f || (pointer.down && !was_down_)))
    focus_visible_ = false;
  last_pointer_screen_ = pointer.inside ? std::optional<vec2>{pointer.screen} : std::nullopt;

  // Navigation scope: the front-most navigable canvas with focusable
  // widgets (in its top panel when one is open).
  nav_scope scope;
  for (size_t c = 0; c < canvases.size(); ++c) {
    auto* canvas_comp =
        dynamic_cast<ui_canvas_component*>(canvases[c].second->find_component("UiCanvasComponent"_key));
    if (canvas_comp && !canvas_comp->get_as<bool>("navigation"_key, true))
      continue;
    object* root = per_canvas[c].first;
    nav_scope s;
    s.root = root;
    for (const ui_element_ref& e : per_canvas[c].second) {
      if (!e.widget || !e.widget->interactable() || e.widget->nav_mode() == ui_nav_mode::none ||
          dynamic_cast<ui_touch_control*>(e.widget) || !is_under(*e.obj, root->id().id))
        continue;
      const rect r = e.rect->laid_out_rect();
      const vec2 centre = e.obj->world_transform().apply((r.min + r.max) * 0.5f);
      if (const rect* clip = clip_of(sc, *e.obj); clip && !clip->contains(centre)) {
        // Scrolled out of view: still reachable when a scroll view above
        // follows the focus (it scrolls the widget in).
        bool follows = false;
        for (object* up = parent_of(*e.obj); up && !follows; up = parent_of(*up))
          if (auto* sv = comp_of<ui_scroll_view_component>(*up, "UiScrollViewComponent"_key))
            follows = sv->follow_focus();
        if (!follows)
          continue;
      }
      s.candidates.push_back({e.obj, e.widget, centre});
    }
    if (!s.candidates.empty() || root != canvases[c].second) {
      scope = std::move(s);
      break;
    }
  }
  navigate(sc, scope, nav, dt);

  const bool pressed = pointer.down && !was_down_;
  const bool released = !pointer.down && was_down_;
  was_down_ = pointer.down;
  const bool was_captured = captured_.id != 0;

  // Clicks requested by code.
  for (const ui_element_ref& e : all)
    if (auto* button = dynamic_cast<ui_button_component*>(e.widget); button && button->take_click_request())
      fire_click(sc, *e.obj, *button);

  if (pressed && editing_ && (!hit || hit->id().id != editing_))
    end_edit(sc);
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
      drag_value(sc, *hit, *hit_widget, last_point_, true); // sliders, scrollbars, text inputs
    } else {
      play(*hit_widget, "disabled_sound");
    }
  }

  // Scroll views: drags past the threshold (taking the pointer from a
  // pressed button), the wheel and the right stick.
  scroll_input(sc, base, pointer, pressed, all, nav, dt);

  // The captured widget: hold, repeat and release.
  // Looked up among the visible elements: a hidden or removed widget
  // loses the capture.
  object* captured = nullptr;
  layer* captured_layer = nullptr;
  for (const ui_element_ref& e : all)
    if (captured_.id && e.obj->id().id == captured_.id) {
      captured = e.obj;
      captured_layer = e.lyr;
    }
  if (captured_.id && !captured)
    captured_ = key_t{0U};
  bool captured_over = false;
  if (captured) {
    captured_over = hit == captured;
    auto* button = dynamic_cast<ui_button_component*>(widget_of(*captured));
    held_ += dt;
    if (ui_interactable* w = widget_of(*captured); w && w->interactable() && !pressed) {
      if (pointer.down && pointer.inside && captured_layer) // drag a slider or scrollbar
        drag_value(sc, *captured, *w, layer_view(base, *captured_layer).to_world(pointer.screen), false);
      if (released) {
        if (auto* slider = dynamic_cast<ui_slider_component*>(w)) {
          slider->dragging = false;
          commit_slider(sc, *captured, *slider);
        } else if (auto* bar = dynamic_cast<ui_scrollbar_component*>(w)) {
          bar->grab.reset();
        } else if (auto* dropdown = dynamic_cast<ui_dropdown_component*>(w); dropdown && captured_over) {
          play(*dropdown, "press_sound");
          open_dropdown(sc, *captured, *dropdown);
        } else if (auto* input = dynamic_cast<ui_text_input_component*>(w)) {
          input->selecting = false;
        } else if (auto* toggle = dynamic_cast<ui_toggle_component*>(w); toggle && captured_over) {
          play(*toggle, "press_sound");
          user_toggle(sc, *captured, *toggle, !toggle->is_on());
        }
      }
    }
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

  // Typing into the edited text input.
  edit_text(sc, text, dt);

  // Value widget visuals follow their values, whoever wrote them.
  sync_values(sc, dt);
  sync_widgets(sc, base, pointer, all, dt);

  // States and transitions of every widget.
  auto show_state = [&](object& obj, ui_interactable& widget, ui_state state, float step) {
    if (state != widget.state()) {
      widget.set_state(state);
      if (events_) {
        auto params = std::make_shared<dynamic>();
        (*params)["state"_rkey] = std::string{ui_state_name(state)};
        events_->send("ui_state_changed"_key, obj.id(), dynamic_ptr{params});
      }
    }
    object* target = ref(sc, widget.target_ref());
    if (!target)
      target = &obj;
    if (widget.state_animations() && widget.animated_state != state) {
      widget.animated_state = state;
      if (auto* anim = comp_of<animation_component>(*target, "AnimationComponent"_key)) {
        std::string name = ui_state_name(state);
        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return std::tolower(c); });
        anim->play(name);
      }
    }
    apply_transition(*target, widget, step);
    if (widget.label_colors() && widget.transition() == ui_transition::color_tint) {
      object* label = ref(sc, widget.label_ref());
      if (!label)
        label = first_text_child(obj);
      if (auto* text = label ? comp_of<text_component>(*label, "TextComponent"_key) : nullptr) {
        if (!widget.label_base_color)
          widget.label_base_color = text->color();
        const color4 tint = widget.state_color(state);
        const color4& b = *widget.label_base_color;
        const color4 want{b.r * tint.r, b.g * tint.g, b.b * tint.b, b.a * tint.a};
        if (!same(text->color(), want))
          (*text)["color"_key] = std::vector<float>{want.r, want.g, want.b, want.a};
      }
    }
  };
  std::unordered_set<std::uint32_t> lit;
  for (const ui_element_ref& e : all) {
    if (!e.widget)
      continue;
    ui_state state = ui_state::normal;
    const auto* touch = dynamic_cast<ui_touch_control*>(e.widget);
    if (!e.widget->interactable() || (touch && !touch->usable))
      state = ui_state::disabled;
    else if (touch && touch->held)
      state = ui_state::pressed;
    else if (captured == e.obj && captured_over && captured_.id)
      state = ui_state::pressed;
    else if (hovered_.id && e.obj->id().id == hovered_.id)
      state = ui_state::hover;
    else if (focus_visible_ && e.obj->id().id == focused_)
      state = ui_state::selected;
    if (state != ui_state::normal && state != ui_state::disabled)
      lit.insert(e.obj->id().id);
    lit_.erase(e.obj->id().id);
    show_state(*e.obj, *e.widget, state, dt);
  }
  // Those that left the input (hidden, or below a modal panel) go back to
  // normal at once: nothing else would tell them.
  for (const std::uint32_t id : lit_) {
    object* obj = sc.find_object(key_t{id});
    ui_interactable* widget = obj ? widget_of(*obj) : nullptr;
    if (widget)
      show_state(*obj, *widget, ui_state::normal, std::numeric_limits<float>::max());
  }
  lit_ = std::move(lit);

  pointer_over_ui_ = hit != nullptr || blocked || was_captured || captured_.id != 0 || scroll_drag_.active;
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
  // Ground picking for scripts (spec/49 section 3.7): exact under perspective.
  auto point_result = [](vec2 p) {
    dynamic result;
    result["x"_key] = p.x;
    result["y"_key] = p.y;
    return result;
  };
  proto->addMethod("pointer_world"_rkey,
      method{[point_result](dynamic& self, const dynamic&) -> dynamic {
               auto& ui = static_cast<ui_manager&>(self);
               dynamic result = point_result(ui.screen_to_world(ui.game_pointer().screen));
               result["inside"_key] = ui.game_pointer().inside;
               return result;
             },
          attr<DisplayName>("pointer_world"), attr<Scriptable>(), attr<ScriptArgs>(std::vector<std::string>{}),
          attr<Description>("The ground point under the pointer in the Game view (exact under perspective): "
                            "\"x\", \"y\", and \"inside\" (the pointer is over the view).")});
  proto->addMethod("screen_to_world"_rkey,
      method{[point_result](dynamic& self, const dynamic& p) -> dynamic {
               return point_result(static_cast<ui_manager&>(self).screen_to_world(
                   {p.get_as<float>("x"_key, 0.0f), p.get_as<float>("y"_key, 0.0f)}));
             },
          attr<DisplayName>("screen_to_world"), attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"x:float", "y:float"}),
          attr<Description>("The ground point under a Game-view screen position: \"x\", \"y\".")});
  proto->addMethod("world_to_screen"_rkey,
      method{[point_result](dynamic& self, const dynamic& p) -> dynamic {
               return point_result(static_cast<ui_manager&>(self).world_to_screen(
                   {p.get_as<float>("x"_key, 0.0f), p.get_as<float>("y"_key, 0.0f)}));
             },
          attr<DisplayName>("world_to_screen"), attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"x:float", "y:float"}),
          attr<Description>("The Game-view screen position of a ground point: \"x\", \"y\".")});
  proto->addMethod("view_size"_rkey,
      method{[point_result](dynamic& self, const dynamic&) -> dynamic {
               return point_result(static_cast<ui_manager&>(self).view_size());
             },
          attr<DisplayName>("view_size"), attr<Scriptable>(), attr<ScriptArgs>(std::vector<std::string>{}),
          attr<Description>("How much the Game view shows, in world units at the camera's own depth: \"x\" wide, "
                            "\"y\" high; zeros before its first frame.")});
  // Directions under a turned camera (spec/53_view_directions).
  proto->addMethod("view_direction"_rkey,
      method{[](dynamic& self, const dynamic&) -> dynamic {
               const auto& view = static_cast<ui_manager&>(self).game_view();
               dynamic result;
               result["value"_key] = std::string(view_heading_name(view ? view->heading : view_heading::north));
               return result;
             },
          attr<DisplayName>("view_direction"), attr<Scriptable>(), attr<ScriptArgs>(std::vector<std::string>{}),
          attr<Description>("Where the Game view looks: \"North\", \"East\", \"South\" or \"West\".")});
  proto->addMethod("view_pitch"_rkey,
      method{[](dynamic& self, const dynamic&) -> dynamic {
               const auto& view = static_cast<ui_manager&>(self).game_view();
               dynamic result;
               result["value"_key] = std::string(view_pitch_name(view ? view->pitch : view_pitch::top));
               return result;
             },
          attr<DisplayName>("view_pitch"), attr<Scriptable>(), attr<ScriptArgs>(std::vector<std::string>{}),
          attr<Description>("How the Game view looks at the scene: \"Top\", \"Side\" or \"Isometric\".")});
  proto->addMethod("view_to_world"_rkey,
      method{[point_result](dynamic& self, const dynamic& p) -> dynamic {
               vec2 d{p.get_as<float>("x"_key, 0.0f), p.get_as<float>("y"_key, 0.0f)};
               const auto& view = static_cast<ui_manager&>(self).game_view();
               return point_result(view ? view->unturn_vector(d) : d);
             },
          attr<DisplayName>("view_to_world"), attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"x:float", "y:float"}),
          attr<Description>("A screen direction of the Game view as a world direction: \"x\", \"y\".")});
  proto->addMethod("world_to_view"_rkey,
      method{[point_result](dynamic& self, const dynamic& p) -> dynamic {
               vec2 d{p.get_as<float>("x"_key, 0.0f), p.get_as<float>("y"_key, 0.0f)};
               const auto& view = static_cast<ui_manager&>(self).game_view();
               return point_result(view ? view->turn_vector(d) : d);
             },
          attr<DisplayName>("world_to_view"), attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"x:float", "y:float"}),
          attr<Description>("A world direction as a screen direction of the Game view: \"x\", \"y\".")});
  proto->addMethod("pointer_over_ui"_rkey,
      method{[](dynamic& self, const dynamic&) -> dynamic {
               dynamic result;
               result["value"_key] = static_cast<ui_manager&>(self).pointer_over_ui();
               return result;
             },
          attr<DisplayName>("pointer_over_ui"), attr<Scriptable>(), attr<ScriptArgs>(std::vector<std::string>{}),
          attr<Description>("Whether the pointer is over (or captured by) the game UI this frame.")});
  proto->addMethod("request_focus"_rkey,
      method{[](dynamic& self, const dynamic& p) -> dynamic {
               static_cast<ui_manager&>(self).request_focus(
                   static_cast<std::uint32_t>(p.get_as<int32_t>("object_id"_key, 0)));
               return {};
             },
          attr<DisplayName>("request_focus"), attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"object_id:int"}),
          attr<Description>("Focus the widget with this object id (0 clears) on the next UI pass.")});
  proto->addMethod("focused"_rkey,
      method{[](dynamic& self, const dynamic&) -> dynamic {
               dynamic result;
               result["value"_key] = hash_t{static_cast<ui_manager&>(self).focused_id()};
               return result;
             },
          attr<DisplayName>("focused"), attr<Scriptable>(), attr<ScriptArgs>(std::vector<std::string>{}),
          attr<Description>("The focused widget's object id (0: none).")});
  for (const bool open : {true, false}) {
    proto->addMethod(open ? "request_open"_rkey : "request_close"_rkey,
        method{[open](dynamic& self, const dynamic& p) -> dynamic {
                 static_cast<ui_manager&>(self).request_panel(
                     static_cast<std::uint32_t>(p.get_as<int32_t>("object_id"_key, 0)), open);
                 return {};
               },
            attr<DisplayName>(open ? "request_open" : "request_close"), attr<Scriptable>(),
            attr<ScriptArgs>(std::vector<std::string>{"object_id:int"}),
            attr<Description>(open ? "Open the panel with this object id on the next UI pass."
                                   : "Close the panel with this object id on the next UI pass.")});
  }
  proto->addMethod("top_panel"_rkey,
      method{[](dynamic& self, const dynamic&) -> dynamic {
               dynamic result;
               result["value"_key] = hash_t{static_cast<ui_manager&>(self).top_panel()};
               return result;
             },
          attr<DisplayName>("top_panel"), attr<Scriptable>(), attr<ScriptArgs>(std::vector<std::string>{}),
          attr<Description>("The top open panel's object id (0: none).")});
  proto->addMethod("back"_rkey,
      method{[](dynamic& self, const dynamic&) -> dynamic {
               static_cast<ui_manager&>(self).request_back();
               return {};
             },
          attr<DisplayName>("back"), attr<Scriptable>(), attr<ScriptArgs>(std::vector<std::string>{}),
          attr<Description>("Close the top panel of the front-most canvas on the next UI pass.")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("UI Manager"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("Per-session game UI: layout, input, panels and focus (spec/44_game_ui)."));
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
