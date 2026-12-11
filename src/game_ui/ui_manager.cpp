// MIT License © 2026 Binary Dice Games
/**
 * @file ui_manager.cpp
 * @brief genie::ui_manager -- the game UI layout pass
 *        (spec/44_game_ui/DESIGN.md sections 4 and 5).
 */
#include "src/game_ui/ui_manager.hpp"

#include "src/game_ui/ui_components.hpp"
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

// ── ui_manager ──────────────────────────────────────────────────────────────

ui_manager_ptr ui_manager::instantiate() {
  return std::make_shared<ui_manager>(dynamic::instantiate("genie"_key, "__GenieUiManager"_key));
}

ui_manager::ui_manager(dynamic&& base) : dynamic(std::move(base)) {}

void ui_manager::set_ui_scale(float scale) {
  ui_scale_ = scale > 0.0f ? scale : 1.0f;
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
      });
}

// ── Registration ────────────────────────────────────────────────────────────

void register_ui_manager() {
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
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("UI Manager"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("Per-session game UI: canvas layout (spec/44_game_ui)."));
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
