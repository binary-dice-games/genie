// MIT License © 2026 Binary Dice Games
/**
 * @file sketch_overlay.cpp
 * @brief The sketch layer: its overlay and its tools.
 */
#include "src/imgui/viewport_editor.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/config/config.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/events/event_manager.hpp"
#include "src/math/view_2d.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sketch_draw.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/vision/vision_manager.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/editor/sketch_tool.hpp"
#include "src/imgui/asset_preview.hpp"
#endif

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#ifdef WISH_IMGUI_ENABLED

#ifndef GENIE_PLAYER_ONLY

namespace bdg::genie::viewport {

using namespace bdg::bison;
namespace wish = bdg::wish;

/// @brief ImGui color from a `color4`, with its alpha scaled by @p alpha.
ImU32 sketch_im_color(const color4& c, float alpha) {
  auto b = [](float v) { return static_cast<int>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
  return IM_COL32(b(c.r), b(c.g), b(c.b), b(c.a * alpha));
}

/// @brief Draws a stroke primitive, splitting it into dashes when needed.
void draw_sketch_stroke(ImDrawList* dl, const std::vector<ImVec2>& pts, bool closed, ImU32 color, float width_px,
    int dash) {
  if (pts.size() < 2)
    return;
  if (dash == 0) {
    dl->AddPolyline(pts.data(), static_cast<int>(pts.size()), color, closed ? ImDrawFlags_Closed : ImDrawFlags_None,
        width_px);
    return;
  }
  const float on = dash == 1 ? 10.0f : width_px;
  const float off = dash == 1 ? 7.0f : width_px * 2.5f;
  std::vector<ImVec2> run;
  float phase = 0.0f;
  bool drawing = true;
  const std::size_t n = closed ? pts.size() + 1 : pts.size();
  for (std::size_t i = 0; i + 1 < n; ++i) {
    ImVec2 a = pts[i];
    ImVec2 b = pts[(i + 1) % pts.size()];
    float len = std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y));
    if (len < 1e-3f)
      continue;
    float pos = 0.0f;
    if (drawing && run.empty())
      run.push_back(a);
    while (pos < len) {
      float limit = drawing ? on : off;
      float step = std::min(limit - phase, len - pos);
      pos += step;
      phase += step;
      ImVec2 p{a.x + (b.x - a.x) * pos / len, a.y + (b.y - a.y) * pos / len};
      if (drawing)
        run.push_back(p);
      if (phase >= limit - 1e-4f) {
        if (drawing && run.size() >= 2)
          dl->AddPolyline(run.data(), static_cast<int>(run.size()), color, ImDrawFlags_None, width_px);
        run.clear();
        drawing = !drawing;
        phase = 0.0f;
        if (drawing)
          run.push_back(p);
      }
    }
  }
  if (drawing && run.size() >= 2)
    dl->AddPolyline(run.data(), static_cast<int>(run.size()), color, ImDrawFlags_None, width_px);
}

/// @brief Draw primitives of @p e, cached per element: rebuilding the rough
///        geometry every frame made slider drags lag. The cache key is the
///        element's address plus a signature of every field that changes how it
///        looks, so an edit (a command swaps in a fresh element) rebuilds it.
const std::vector<sketch_prim>& cached_element_primitives(const sketch_element& e) {
  struct entry {
    std::size_t signature = 0;
    std::vector<sketch_prim> prims;
  };
  static std::unordered_map<const sketch_element*, entry> cache;
  std::size_t sig = 1469598103934665603ull;
  auto mix = [&sig](std::size_t v) { sig = (sig ^ v) * 1099511628211ull; };
  auto mix_f = [&](float v) { mix(std::hash<float>{}(v)); };
  const sketch_shape shape = e.to_shape();
  mix(static_cast<std::size_t>(shape.kind));
  mix_f(shape.origin.x);
  mix_f(shape.origin.y);
  mix_f(shape.angle);
  mix_f(shape.size.x);
  mix_f(shape.size.y);
  mix(shape.points.size());
  for (const vec2& p : shape.points) {
    mix_f(p.x);
    mix_f(p.y);
  }
  mix(shape.closed);
  mix_f(shape.cell_size);
  mix(shape.cells.count());
  for (const auto& c : shape.cells.chunks())
    for (int r = 0; r < 16; ++r)
      mix(c.rows[r] ^ (static_cast<std::size_t>(c.cx) << 20) ^ (static_cast<std::size_t>(c.cy) << 40));
  const sketch_style st = sketch_element_style(e);
  for (float v : {st.stroke_color.r, st.stroke_color.g, st.stroke_color.b, st.stroke_color.a, st.fill_color.r,
           st.fill_color.g, st.fill_color.b, st.fill_color.a, st.stroke_width, st.opacity, st.font_size})
    mix_f(v);
  mix(static_cast<std::size_t>(st.fill_style));
  mix(static_cast<std::size_t>(st.stroke_style));
  mix(static_cast<std::size_t>(st.roughness));
  mix(static_cast<std::size_t>(st.seed));
  mix(st.rounded_corners);
  mix(std::hash<std::string>{}(st.text));
  mix(std::hash<std::string>{}(e.get_as<std::string>("symbol"_key, std::string{})));
  mix(std::hash<std::string>{}(e.name()));
  mix(e.get_as<bool>("show_label"_key, false));
  if (cache.size() > 6000)
    cache.clear();
  entry& en = cache[&e];
  if (en.signature != sig || en.prims.empty()) {
    en.signature = sig;
    en.prims.clear();
    build_element_primitives(e, en.prims);
  }
  return en.prims;
}

/// @brief The screen box of the rectangle @p r drawn on @p plane.
rect sketch_screen_box(const sketch_plane& plane, const view_2d& view, const rect& r) {
  const vec2 first = plane.to_screen(view, r.min);
  rect out{first, first};
  for (const vec2 corner : {vec2{r.max.x, r.min.y}, r.max, vec2{r.min.x, r.max.y}}) {
    const vec2 p = plane.to_screen(view, corner);
    out.min = {std::min(out.min.x, p.x), std::min(out.min.y, p.y)};
    out.max = {std::max(out.max.x, p.x), std::max(out.max.y, p.y)};
  }
  return out;
}

void render_sketch_overlay(scene& sc, const view_2d& view, float inactive_alpha) {
  struct entry {
    sketch_layer* layer;
    bool active;
  };
  std::vector<entry> visible;
  const std::string active_name = sc.get_as<std::string>("active_sketch"_key, std::string{});
  for (auto& [name, sl] : sketch_layers(sc))
    if (sl->visible() && !sl->plane().edge_on(view))
      visible.push_back({sl, name == active_name});
  if (visible.empty())
    return;
  const bool onion = visible.size() > 1;
  std::stable_sort(visible.begin(), visible.end(), [](const entry& a, const entry& b) { return !a.active && b.active; });

  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(to_im(view.origin), to_im(view.origin + view.size), true);
  const rect vis{view.origin, view.origin + view.size};
  std::vector<ImVec2> pts;
  for (const entry& en : visible) {
    const sketch_plane plane = en.layer->plane();
    auto at = [&](vec2 p) { return to_im(plane.to_screen(view, p)); };
    const float layer_alpha = en.layer->opacity() * ((onion && !en.active) ? inactive_alpha : 1.0f);
    for (sketch_element* e : en.layer->elements()) {
      sketch_shape shape = e->to_shape();
      rect b = shape_bounds(shape);
      const float pad = e->get_as<float>("stroke_width"_key, 2.0f) + 40.0f;
      if (!vis.intersects(sketch_screen_box(plane, view, {{b.min.x - pad, b.min.y - pad}, {b.max.x + pad, b.max.y + pad}})))
        continue;
      const std::vector<sketch_prim>& cached = cached_element_primitives(*e);
      for (const sketch_prim& p : cached) {
        const ImU32 color = sketch_im_color(p.color, layer_alpha);
        switch (p.type) {
          case sketch_prim::kind::Fill:
            for (std::size_t i = 0; i + 2 < p.points.size(); i += 3)
              dl->AddTriangleFilled(at(p.points[i]), at(p.points[i + 1]), at(p.points[i + 2]), color);
            break;
          case sketch_prim::kind::Stroke:
            pts.clear();
            for (vec2 v : p.points)
              pts.push_back(at(v));
            draw_sketch_stroke(dl, pts, p.closed, color, std::max(1.0f, p.width * view.zoom), p.dash);
            break;
          case sketch_prim::kind::Text: {
            const float size_px = p.font_size * view.zoom;
            if (size_px < 4.0f || p.points.empty() || p.text.empty())
              break;
            ImVec2 pos = at(p.points[0]);
            if (p.centered) {
              ImVec2 ext = ImGui::GetFont()->CalcTextSizeA(size_px, FLT_MAX, 0.0f, p.text.c_str());
              pos.x -= ext.x * 0.5f;
              pos.y -= ext.y * 0.5f;
            }
            dl->AddText(ImGui::GetFont(), size_px, pos, color, p.text.c_str());
            break;
          }
        }
      }
    }
  }
  dl->PopClipRect();
}

void draw_and_handle_sketch_tool(const wish::ui_element& node, const wish::context& s, const view_2d& base) {
  auto& gs = const_cast<context&>(static_cast<const context&>(s));
  if (!gs.editor_manager)
    return;
  auto& em = *gs.editor_manager;
  auto& tool = em.sketch();
  ImGuiIO& io = ImGui::GetIO();
  const bool hovered = ImGui::IsItemHovered();
  auto& mut_node = const_cast<wish::ui_element&>(node);

  // Wheel zoom about the cursor.
  if (hovered && io.MouseWheel != 0.0f && !tool.gesture_active()) {
    const float new_zoom = std::clamp(base.zoom * std::pow(1.15f, io.MouseWheel), kMinCameraZoom, kMaxCameraZoom);
    zoom_view_at(mut_node, base, 1.0f, new_zoom, to_vec(ImGui::GetMousePos()));
  }
  // Pan: middle drag, Space + left drag, or the hand tool.
  const bool panning = (hovered || ImGui::IsMouseDown(ImGuiMouseButton_Middle)) &&
      (ImGui::IsMouseDown(ImGuiMouseButton_Middle) ||
          (ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
              (ImGui::IsKeyDown(ImGuiKey_Space) || tool.tool() == sketch_tool_kind::hand)));
  if (panning && base.zoom != 0.0f) {
    pan_view(mut_node, base, 1.0f, to_vec(io.MousePos), to_vec(io.MouseDelta));
    return;
  }

  // The sheet drawn on. A view that sees it edge on cannot draw on it: an
  // empty sketch then turns to the view when drawing starts, any other says so.
  scene_ptr sc = gs.scene_manager ? gs.scene_manager->find(em.active_scene()) : nullptr;
  sketch_layer* active =
      sc ? find_sketch_layer(*sc, sc->get_as<std::string>("active_sketch"_key, std::string{})) : nullptr;
  sketch_plane plane = active ? active->plane() : sketch_plane{};
  const bool drawing = tool.tool() != sketch_tool_kind::select && tool.tool() != sketch_tool_kind::eraser;
  if (active && drawing && hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !active->locked() &&
      active->visible() && active->element_count() == 0 && plane.edge_on(base) &&
      em.current_play_state(gs) == editor_manager::play_state::editing) {
    em.execute(gs, std::make_unique<set_sketch_plane_command>(
                       em.active_scene(), *sketch_layer_key(*sc, active),
                       sketch_plane_for(em, *sc, sketch_view_for(base.pitch, base.heading))));
    plane = active->plane();
  }
  if (active && active->visible() && active->element_count() != 0 && plane.edge_on(base)) {
    const std::string hint = std::string{"This sketch is drawn "} +
        (plane.standing() ? "from the side" : "on the ground") +
        ": change its View in the Sketch panel, or add a sketch for this view.";
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float wrap = std::max(80.0f, base.size.x - 40.0f);
    const ImVec2 extent = ImGui::CalcTextSize(hint.c_str(), nullptr, false, wrap);
    const ImVec2 at{base.origin.x + (base.size.x - extent.x) * 0.5f, base.origin.y + base.size.y - extent.y - 12.0f};
    dl->AddRectFilled({at.x - 8.0f, at.y - 4.0f}, {at.x + extent.x + 8.0f, at.y + extent.y + 4.0f},
        IM_COL32(20, 20, 20, 200), 4.0f);
    dl->AddText(nullptr, 0.0f, at, IM_COL32(255, 255, 255, 255), hint.c_str(), nullptr, wrap);
  }

  const std::optional<vec2> pointer = plane.from_screen(base, to_vec(io.MousePos));
  // The view turned away from the sheet, or the button came up off it.
  if (!pointer && tool.gesture_active() && (plane.edge_on(base) || ImGui::IsMouseReleased(ImGuiMouseButton_Left)))
    tool.cancel(gs, em);
  const vec2 world = pointer.value_or(vec2{});
  const sketch_modifiers mods{io.KeyShift, io.KeyCtrl, io.KeyAlt};
  auto notify = [&] {
    // Enqueue only: the render holds the session lock, and the panel's handler
    // takes it; the event pump thread dispatches once the lock is released.
    if (gs.event_manager)
      gs.event_manager->send("on_editor_sketch_changed"_key, key_t{0U}, nullptr);
  };

  if (pointer && (tool.gesture_active() || hovered)) {
    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
      tool.double_click(gs, em, world, base.zoom);
      notify();
    } else if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
      tool.pointer_down(gs, em, world, base.zoom, mods);
    }
    if (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f || hovered)
      tool.pointer_move(gs, em, world, base.zoom, mods);
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
      tool.pointer_up(gs, em, world, base.zoom, mods);
      notify();
    }
  }

  // Keys (only while the pointer is over the Scene view, like the tile tool).
  if (hovered && !io.WantTextInput) {
    auto key = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, false); };
    const struct {
      ImGuiKey key;
      sketch_tool_kind tool;
    } letters[] = {{ImGuiKey_V, sketch_tool_kind::select}, {ImGuiKey_H, sketch_tool_kind::hand},
        {ImGuiKey_P, sketch_tool_kind::pen}, {ImGuiKey_L, sketch_tool_kind::line},
        {ImGuiKey_A, sketch_tool_kind::arrow}, {ImGuiKey_R, sketch_tool_kind::rectangle},
        {ImGuiKey_O, sketch_tool_kind::ellipse}, {ImGuiKey_G, sketch_tool_kind::polygon},
        {ImGuiKey_C, sketch_tool_kind::cells}, {ImGuiKey_T, sketch_tool_kind::text},
        {ImGuiKey_S, sketch_tool_kind::symbol}, {ImGuiKey_X, sketch_tool_kind::eraser}};
    bool changed = false;
    if (!io.KeyCtrl) {
      for (const auto& l : letters)
        if (key(l.key)) {
          tool.set_tool(l.tool);
          changed = true;
        }
      for (int n = 1; n <= 5 && tool.tool() == sketch_tool_kind::cells; ++n)
        if (key(static_cast<ImGuiKey>(ImGuiKey_1 + n - 1))) {
          tool.set_brush_size(n);
          changed = true;
        }
    }
    if (key(ImGuiKey_Escape)) {
      if (tool.gesture_active())
        tool.cancel(gs, em);
      else
        em.set_sketch_selection(em.active_scene(), em.sketch_selection().layer_key, {});
      changed = true;
    }
    if (!tool.gesture_active()) {
      const float step = io.KeyShift ? 10.0f : 1.0f;
      if (key(ImGuiKey_Delete) || key(ImGuiKey_Backspace))
        changed = tool.delete_selection(gs, em) || changed;
      if (io.KeyCtrl && key(ImGuiKey_D))
        changed = tool.duplicate_selection(gs, em) || changed;
      if (io.KeyCtrl && key(ImGuiKey_A))
        changed = tool.select_all(gs, em) || changed;
      if (io.KeyCtrl && key(ImGuiKey_G))
        changed = tool.group_selection(gs, em, !io.KeyShift) || changed;
      if (key(ImGuiKey_RightBracket))
        changed = tool.reorder_selection(gs, em,
                      io.KeyCtrl ? sketch_tool::reorder::to_front : sketch_tool::reorder::forward) ||
            changed;
      if (key(ImGuiKey_LeftBracket))
        changed = tool.reorder_selection(gs, em,
                      io.KeyCtrl ? sketch_tool::reorder::to_back : sketch_tool::reorder::backward) ||
            changed;
      // Arrows move along the screen where the sheet's axes do.
      auto nudge = [&](vec2 dir) {
        if (is_diagonal(base.heading) || !pointer)
          return dir * step;
        const auto to = plane.from_screen(base, to_vec(io.MousePos) + dir);
        if (!to)
          return dir * step;
        const vec2 d = *to - *pointer;
        return std::abs(d.x) >= std::abs(d.y) ? vec2{d.x < 0.0f ? -step : step, 0.0f}
                                              : vec2{0.0f, d.y < 0.0f ? -step : step};
      };
      if (key(ImGuiKey_LeftArrow))
        changed = tool.nudge_selection(gs, em, nudge({-1.0f, 0.0f})) || changed;
      if (key(ImGuiKey_RightArrow))
        changed = tool.nudge_selection(gs, em, nudge({1.0f, 0.0f})) || changed;
      if (key(ImGuiKey_UpArrow))
        changed = tool.nudge_selection(gs, em, nudge({0.0f, -1.0f})) || changed;
      if (key(ImGuiKey_DownArrow))
        changed = tool.nudge_selection(gs, em, nudge({0.0f, 1.0f})) || changed;
    }
    if (changed)
      notify();
  }

  // Overlay: guides, the shape being made, and the selection.
  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(to_im(base.origin), to_im(base.origin + base.size), true);
  std::vector<ImVec2> pts;
  auto at = [&](vec2 p) { return to_im(plane.to_screen(base, p)); };
  for (const sketch_prim& p : pointer ? tool.preview() : std::vector<sketch_prim>{}) {
    const ImU32 color = sketch_im_color(p.color, 1.0f);
    if (p.type == sketch_prim::kind::Fill) {
      for (std::size_t i = 0; i + 2 < p.points.size(); i += 3)
        dl->AddTriangleFilled(at(p.points[i]), at(p.points[i + 1]), at(p.points[i + 2]), color);
    } else if (p.type == sketch_prim::kind::Stroke) {
      pts.clear();
      for (vec2 v : p.points)
        pts.push_back(at(v));
      draw_sketch_stroke(dl, pts, p.closed, color, std::max(1.0f, p.width * base.zoom), p.dash);
    }
  }
  auto sel = em.sketch_selection();
  scene_ptr selected_scene = !sel.ids.empty() && gs.scene_manager ? gs.scene_manager->find(sel.scene_name) : nullptr;
  auto* sl = selected_scene ? find_sketch_layer_by_key(*selected_scene, sel.layer_key) : nullptr;
  if (sl && !sl->plane().edge_on(base)) {
    const sketch_plane sheet = sl->plane();
    for (int32_t id : sel.ids)
      if (auto* e = sl->find_element(id)) {
        const rect b = shape_bounds(e->to_shape());
        const float pad = 4.0f / std::max(base.zoom, 1e-4f);
        const vec2 lo{b.min.x - pad, b.min.y - pad}, hi{b.max.x + pad, b.max.y + pad};
        auto corner = [&](vec2 p) { return to_im(sheet.to_screen(base, p)); };
        draw_sketch_stroke(dl, {corner(lo), corner({hi.x, lo.y}), corner(hi), corner({lo.x, hi.y})}, true,
            IM_COL32(60, 130, 255, 230), 1.5f, 1);
      }
  }
  dl->PopClipRect();
}

} // namespace bdg::genie::viewport

#endif // GENIE_PLAYER_ONLY

#endif // WISH_IMGUI_ENABLED
