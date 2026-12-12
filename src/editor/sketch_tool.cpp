// MIT License © 2026 Binary Dice Games
/// @file sketch_tool.cpp
/// @brief Sketch-mode tools (spec/32_sketch_layer/DESIGN.md section 6.2).
#include "src/editor/sketch_tool.hpp"
#include "src/server/scene_manager.hpp"

#include "src/editor/editor_manager.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/sketch/sketch_geometry.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

constexpr float kHitPixels = 6.0f;

float snap_value(float v, float grid) {
  return std::round(v / grid) * grid;
}

/// Lower-case, charset a-z 0-9 _ - : /, whitespace to '-', deduplicated,
/// at most 32 tags of 48 chars (spec 31 section 3 rules).
std::string normalize_tags(const std::string& csv) {
  std::vector<std::string> out;
  std::string cur;
  auto flush = [&] {
    std::string t;
    for (char c : cur) {
      char l = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      if (std::isspace(static_cast<unsigned char>(c)))
        t += '-';
      else if (std::isalnum(static_cast<unsigned char>(l)) || l == '_' || l == '-' || l == ':' || l == '/')
        t += l;
    }
    if (t.size() > 48)
      t.resize(48);
    while (!t.empty() && t.front() == '-')
      t.erase(t.begin());
    while (!t.empty() && t.back() == '-')
      t.pop_back();
    if (!t.empty() && std::find(out.begin(), out.end(), t) == out.end() && out.size() < 32)
      out.push_back(t);
    cur.clear();
  };
  for (char c : csv) {
    if (c == ',')
      flush();
    else
      cur += c;
  }
  flush();
  std::string joined;
  for (std::size_t i = 0; i < out.size(); ++i)
    joined += (i ? ", " : "") + out[i];
  return joined;
}

vec2 text_box(const std::string& text, float font) {
  std::size_t longest = 0;
  std::size_t line = 0;
  std::size_t lines = 1;
  for (char c : text) {
    if (c == '\n') {
      ++lines;
      line = 0;
    } else {
      longest = std::max(longest, ++line);
    }
  }
  return {std::max(font, static_cast<float>(longest) * font * 0.5f), static_cast<float>(lines) * font * 1.25f};
}

rect rect_of(vec2 a, vec2 b) {
  return {{std::min(a.x, b.x), std::min(a.y, b.y)}, {std::max(a.x, b.x), std::max(a.y, b.y)}};
}

std::vector<sketch_prim> outline_prims(const std::vector<vec2>& pts, bool closed, color4 color, float width, int dash) {
  sketch_prim p;
  p.type = sketch_prim::kind::Stroke;
  p.points = pts;
  p.closed = closed;
  p.color = color;
  p.width = width;
  p.dash = dash;
  return {p};
}

} // namespace

void sketch_tool::set_tool(sketch_tool_kind t) {
  tool_ = t;
  mode_ = gesture_mode::none;
  points_.clear();
  erase_ids_.clear();
  before_.clear();
  status_.clear();
}

// ── target resolution ────────────────────────────────────────────────────────

std::optional<sketch_tool::target> sketch_tool::resolve(context& ctx, editor_manager& em) {
  if (!ctx.scene_manager)
    return std::nullopt;
  if (em.ui_attached() && em.current_play_state(ctx) != editor_manager::play_state::editing) {
    status_ = "sketching is disabled while the game is playing";
    return std::nullopt;
  }
  key_t scene_name = em.active_scene();
  scene_ptr sc = scene_name.id ? ctx.scene_manager->find(scene_name) : nullptr;
  if (!sc) {
    status_ = "no scene is open";
    return std::nullopt;
  }
  std::string active = sc->get_as<std::string>("active_sketch"_key, std::string{});
  sketch_layer* layer = active.empty() ? nullptr : find_sketch_layer(*sc, active);
  if (!layer) {
    status_ = "there is no active sketch";
    return std::nullopt;
  }
  if (!layer->visible()) {
    status_ = "the active sketch is hidden";
    return std::nullopt;
  }
  if (layer->locked()) {
    status_ = "the active sketch is locked";
    return std::nullopt;
  }
  target t;
  t.sc = sc.get();
  t.layer = layer;
  if (auto k = sketch_layer_key(*sc, layer))
    t.layer_key = *k;
  t.scene_name = scene_name;
  return t;
}

std::vector<sketch_element*> sketch_tool::selected(context&, editor_manager& em, const target& t) {
  std::vector<sketch_element*> out;
  auto sel = em.sketch_selection();
  if (sel.scene_name.id != t.scene_name.id || sel.layer_key.id != t.layer_key.id)
    return out;
  for (int32_t id : sel.ids)
    if (auto* e = t.layer->find_element(id))
      out.push_back(e);
  return out;
}

void sketch_tool::select_ids(editor_manager& em, const target& t, std::vector<int32_t> ids) {
  // Elements of a group are selected together.
  std::set<int32_t> groups;
  for (int32_t id : ids)
    if (auto* e = t.layer->find_element(id); e && e->group() != 0)
      groups.insert(e->group());
  if (!groups.empty())
    for (auto* e : t.layer->elements())
      if (groups.count(e->group()) && std::find(ids.begin(), ids.end(), e->id()) == ids.end())
        ids.push_back(e->id());
  em.set_sketch_selection(t.scene_name, t.layer_key, std::move(ids));
}

// ── element creation ────────────────────────────────────────────────────────

std::shared_ptr<sketch_element> sketch_tool::make_element(const target&, sketch_kind kind) {
  auto e = dynamic::instantiate<sketch_element>("genie"_key, "SketchElement"_key);
  e->set_kind(kind);
  apply_style_to(*e);
  return e;
}

void sketch_tool::apply_style_to(sketch_element& e) const {
  e.set_stroke_color(style_.stroke_color);
  e.set_fill_color(style_.fill_color);
  e["fill_style"_key] = style_.fill_style == sketch_fill_style::Solid        ? "Solid"_key
                        : style_.fill_style == sketch_fill_style::Hachure    ? "Hachure"_key
                        : style_.fill_style == sketch_fill_style::CrossHatch ? "CrossHatch"_key
                                                                              : "None"_key;
  e["stroke_width"_key] = style_.stroke_width;
  e["stroke_style"_key] = style_.stroke_style == sketch_stroke_style::Dashed   ? "Dashed"_key
                          : style_.stroke_style == sketch_stroke_style::Dotted ? "Dotted"_key
                                                                                : "Solid"_key;
  e["roughness"_key] = style_.roughness == 0 ? "Architect"_key : style_.roughness == 2 ? "Cartoonist"_key : "Artist"_key;
  e["opacity"_key] = style_.opacity;
}

bool sketch_tool::commit_new(context& ctx, editor_manager& em, const target& t, std::shared_ptr<sketch_element> e,
    const std::string& label) {
  int32_t id = t.layer->allocate_id();
  (*e)["id"_key] = id;
  (*e)["order"_key] = t.layer->top_order() + 1;
  (*e)["seed"_key] = static_cast<int32_t>((static_cast<uint32_t>(id) * 2654435761u + 17u) & 0x7fffffff);
  e->clamp_limits();
  std::vector<sketch_edit_command::change> ch(1);
  ch[0].id = id;
  ch[0].after = e;
  if (!em.execute(ctx, std::make_unique<sketch_edit_command>(t.scene_name, t.layer_key, std::move(ch), label)))
    return false;
  select_ids(em, t, {id});
  return true;
}

void sketch_tool::finish_use(editor_manager&) {
  if (keep_tool_)
    return;
  if (tool_ != sketch_tool_kind::cells && tool_ != sketch_tool_kind::eraser && tool_ != sketch_tool_kind::hand)
    tool_ = sketch_tool_kind::select;
}

vec2 sketch_tool::snap(vec2 p, const sketch_modifiers& mods) const {
  if (!mods.ctrl)
    return p;
  return {snap_value(p.x, kGridSize), snap_value(p.y, kGridSize)};
}

sketch_element* sketch_tool::hit_test(const target& t, vec2 p, float tol) const {
  auto all = t.layer->elements();
  for (auto it = all.rbegin(); it != all.rend(); ++it) {
    sketch_element* e = *it;
    sketch_shape shape = e->to_shape();
    const bool box = shape.kind == sketch_kind::Text || shape.kind == sketch_kind::Symbol;
    const bool filled = e->fill_color().a > 0.0f && e->fill_style() != sketch_fill_style::None;
    if (box || filled || shape.kind == sketch_kind::CellShape) {
      if (shape_contains(shape, p))
        return e;
    }
    if (shape_outline_distance(shape, p) <= tol)
      return e;
  }
  return nullptr;
}

std::vector<sketch_prim> sketch_tool::shape_preview(
    sketch_kind kind, const std::vector<vec2>& pts, vec2 a, vec2 b) const {
  sketch_shape shape;
  shape.kind = kind;
  sketch_style st;
  st.stroke_color = style_.stroke_color;
  st.stroke_color.a *= 0.8f;
  st.fill_color = style_.fill_color;
  st.fill_style = static_cast<int>(style_.fill_style);
  st.stroke_width = style_.stroke_width;
  st.stroke_style = static_cast<int>(style_.stroke_style);
  st.roughness = 0; // a stable, clean preview while dragging
  st.opacity = style_.opacity;
  std::vector<sketch_prim> out;
  switch (kind) {
  case sketch_kind::Rectangle:
  case sketch_kind::Ellipse:
  case sketch_kind::Symbol: {
    rect r = rect_of(a, b);
    shape.origin = r.min;
    shape.size = r.max - r.min;
    break;
  }
  case sketch_kind::Line:
  case sketch_kind::Arrow:
  case sketch_kind::Polygon:
  case sketch_kind::Freehand:
    shape.origin = pts.empty() ? vec2{} : pts[0];
    for (const auto& p : pts)
      shape.points.push_back(p - shape.origin);
    break;
  default:
    return out;
  }
  build_sketch_primitives(shape, st, out);
  return out;
}

// ── pointer events ───────────────────────────────────────────────────────────

void sketch_tool::pointer_down(context& ctx, editor_manager& em, vec2 world, float zoom, sketch_modifiers mods) {
  zoom_ = std::max(zoom, 1e-4f);
  status_.clear();
  auto t = resolve(ctx, em);
  if (!t || tool_ == sketch_tool_kind::hand)
    return;
  // Polygon / polyline-in-progress: vertices are added on release.
  if (mode_ == gesture_mode::poly)
    return;
  const float tol = kHitPixels / zoom_;
  start_ = current_ = snap(world, mods);
  drag_moved_ = false;

  switch (tool_) {
  case sketch_tool_kind::select: {
    auto sel = selected(ctx, em, *t);
    sketch_element* hit = hit_test(*t, world, tol);
    shift_select_ = mods.shift;
    if (hit) {
      bool already = std::any_of(sel.begin(), sel.end(), [&](sketch_element* e) { return e == hit; });
      std::vector<int32_t> ids;
      if (mods.shift) {
        for (auto* e : sel)
          if (e != hit)
            ids.push_back(e->id());
        if (!already)
          ids.push_back(hit->id());
        select_ids(em, *t, ids);
        sel = selected(ctx, em, *t);
        if (already)
          return; // shift-click on a selected element only deselects it
      } else if (!already) {
        select_ids(em, *t, {hit->id()});
        sel = selected(ctx, em, *t);
      }
      before_.clear();
      moving_ids_.clear();
      for (auto* e : sel) {
        before_.push_back(snapshot_sketch_element(e));
        moving_ids_.push_back(e->id());
      }
      moved_total_ = {};
      start_ = world;
      mode_ = gesture_mode::move;
    } else {
      mode_ = gesture_mode::rubber;
      start_ = world;
      if (!mods.shift)
        select_ids(em, *t, {});
    }
    break;
  }
  case sketch_tool_kind::pen:
    mode_ = gesture_mode::pen;
    points_ = {world};
    break;
  case sketch_tool_kind::rectangle:
  case sketch_tool_kind::ellipse:
  case sketch_tool_kind::line:
  case sketch_tool_kind::arrow:
  case sketch_tool_kind::symbol:
    mode_ = gesture_mode::drag_shape;
    break;
  case sketch_tool_kind::polygon:
    mode_ = gesture_mode::drag_shape; // a click adds the first vertex on release
    break;
  case sketch_tool_kind::text:
    mode_ = gesture_mode::drag_shape;
    break;
  case sketch_tool_kind::eraser:
    mode_ = gesture_mode::erase;
    erase_ids_.clear();
    if (auto* hit = hit_test(*t, world, tol))
      erase_ids_.insert(hit->id());
    break;
  case sketch_tool_kind::cells:
    start_cells(ctx, em, *t, world, mods);
    break;
  case sketch_tool_kind::hand:
    break;
  }
}

void sketch_tool::pointer_move(context& ctx, editor_manager& em, vec2 world, float zoom, sketch_modifiers mods) {
  zoom_ = std::max(zoom, 1e-4f);
  hover_ = world;
  has_hover_ = true;
  if (mode_ == gesture_mode::none)
    return;
  auto t = resolve(ctx, em);
  if (!t)
    return;
  const float tol = kHitPixels / zoom_;
  current_ = snap(world, mods);
  switch (mode_) {
  case gesture_mode::move: {
    vec2 delta = world - start_;
    if (mods.ctrl)
      delta = {snap_value(delta.x, kGridSize), snap_value(delta.y, kGridSize)};
    if (delta.length() * zoom_ > 2.0f)
      drag_moved_ = true;
    moved_total_ = delta;
    for (std::size_t i = 0; i < moving_ids_.size(); ++i)
      if (auto* e = t->layer->find_element(moving_ids_[i]))
        e->set_origin(before_[i]->origin() + delta);
    break;
  }
  case gesture_mode::pen:
    if ((world - points_.back()).length() * zoom_ >= 1.5f)
      points_.push_back(world);
    break;
  case gesture_mode::erase:
    if (auto* hit = hit_test(*t, world, tol))
      erase_ids_.insert(hit->id());
    break;
  case gesture_mode::cells:
    if (auto* e = t->layer->find_element(cells_id_)) {
      if (cell_mode_ == sketch_cell_mode::brush || cell_mode_ == sketch_cell_mode::erase || cells_erasing_)
        paint_cells(*e, world, cells_erasing_);
    }
    break;
  default:
    break;
  }
}

void sketch_tool::pointer_up(context& ctx, editor_manager& em, vec2 world, float zoom, sketch_modifiers mods) {
  zoom_ = std::max(zoom, 1e-4f);
  auto t = resolve(ctx, em);
  const gesture_mode mode = mode_;
  if (!t) {
    if (mode != gesture_mode::poly)
      mode_ = gesture_mode::none;
    return;
  }
  const float tol = kHitPixels / zoom_;
  vec2 end = snap(world, mods);

  auto create_polyline = [&](sketch_kind kind, bool closed, const std::string& label) {
    std::vector<vec2> pts = points_;
    if (pts.size() >= 2 && (pts.back() - pts[pts.size() - 2]).length() * zoom_ < 3.0f)
      pts.pop_back();
    const std::size_t need = kind == sketch_kind::Polygon ? 3 : 2;
    points_.clear();
    mode_ = gesture_mode::none;
    if (pts.size() < need)
      return;
    auto e = make_element(*t, kind);
    e->set_origin(pts[0]);
    std::vector<vec2> rel;
    for (const auto& p : pts)
      rel.push_back(p - pts[0]);
    e->set_points(rel);
    (*e)["closed"_key] = closed;
    if (commit_new(ctx, em, *t, e, label))
      finish_use(em);
  };

  switch (mode) {
  case gesture_mode::move: {
    mode_ = gesture_mode::none;
    if (!drag_moved_ || moved_total_.length() * zoom_ <= 2.0f) {
      // A click: restore (no change) in case of jitter.
      for (std::size_t i = 0; i < moving_ids_.size(); ++i)
        if (auto* e = t->layer->find_element(moving_ids_[i]))
          e->set_origin(before_[i]->origin());
      break;
    }
    std::vector<sketch_edit_command::change> ch;
    for (std::size_t i = 0; i < moving_ids_.size(); ++i)
      if (auto* e = t->layer->find_element(moving_ids_[i]))
        ch.push_back({moving_ids_[i], before_[i], snapshot_sketch_element(e)});
    const std::size_t n = ch.size();
    em.execute(ctx, std::make_unique<sketch_edit_command>(t->scene_name, t->layer_key, std::move(ch),
                        n == 1 ? "Sketch: move element" : "Sketch: move " + std::to_string(n) + " elements"));
    break;
  }
  case gesture_mode::rubber: {
    mode_ = gesture_mode::none;
    rect band = rect_of(start_, world);
    std::vector<int32_t> ids;
    if (shift_select_)
      for (auto* e : selected(ctx, em, *t))
        ids.push_back(e->id());
    if ((band.max - band.min).length() * zoom_ > 3.0f)
      for (auto* e : t->layer->elements()) {
        if (!shape_intersects(e->to_shape(), band))
          continue;
        if (std::find(ids.begin(), ids.end(), e->id()) == ids.end())
          ids.push_back(e->id());
      }
    select_ids(em, *t, ids);
    break;
  }
  case gesture_mode::pen: {
    mode_ = gesture_mode::none;
    if (points_.size() < 2) {
      points_.clear();
      break;
    }
    // Thin the dense pointer samples; the tolerance is about two screen pixels.
    auto kept = simplify_polyline_tolerance(points_, 2.0f / zoom_);
    if (kept.size() > sketch_limits::kMaxPoints)
      kept = simplify_polyline(kept, sketch_limits::kMaxPoints);
    bool closed = kept.size() >= 4 && (kept.front() - kept.back()).length() * zoom_ < 12.0f;
    if (closed)
      kept.pop_back();
    points_.clear();
    auto e = make_element(*t, sketch_kind::Freehand);
    e->set_origin(kept[0]);
    std::vector<vec2> rel;
    for (const auto& p : kept)
      rel.push_back(p - kept[0]);
    e->set_points(rel);
    (*e)["closed"_key] = closed;
    if (commit_new(ctx, em, *t, e, "Sketch: draw freehand"))
      finish_use(em);
    break;
  }
  case gesture_mode::drag_shape: {
    const float drag_px = (end - start_).length() * zoom_;
    if (tool_ == sketch_tool_kind::polygon) {
      mode_ = gesture_mode::poly;
      points_ = {start_};
      break;
    }
    if ((tool_ == sketch_tool_kind::line || tool_ == sketch_tool_kind::arrow) && drag_px < 4.0f) {
      mode_ = gesture_mode::poly; // clicked: continue as a polyline
      points_ = {start_};
      break;
    }
    mode_ = gesture_mode::none;
    if (tool_ == sketch_tool_kind::text) {
      auto e = make_element(*t, sketch_kind::Text);
      e->set_origin(start_);
      (*e)["text"_key] = std::string{"Text"};
      (*e)["font_size"_key] = 24.0f;
      e->set_size(text_box("Text", 24.0f));
      if (commit_new(ctx, em, *t, e, "Sketch: add text"))
        finish_use(em);
      break;
    }
    if (tool_ == sketch_tool_kind::line || tool_ == sketch_tool_kind::arrow) {
      vec2 d = end - start_;
      if (mods.shift) {
        float ang = std::round(std::atan2(d.y, d.x) / 0.261799f) * 0.261799f; // 15 degrees
        float len = d.length();
        d = {std::cos(ang) * len, std::sin(ang) * len};
      }
      auto e = make_element(*t, tool_ == sketch_tool_kind::line ? sketch_kind::Line : sketch_kind::Arrow);
      e->set_origin(start_);
      e->set_points({{0, 0}, d});
      if (commit_new(ctx, em, *t, e, tool_ == sketch_tool_kind::line ? "Sketch: draw line" : "Sketch: draw arrow"))
        finish_use(em);
      break;
    }
    if (tool_ == sketch_tool_kind::symbol) {
      if (symbol_.id.empty())
        break;
      auto e = make_element(*t, sketch_kind::Symbol);
      vec2 size = symbol_.size;
      vec2 origin;
      if (drag_px < 4.0f) {
        origin = start_ - size * 0.5f;
      } else {
        rect r = rect_of(start_, end);
        origin = r.min;
        size = r.max - r.min;
      }
      e->set_origin(origin);
      e->set_size(size);
      (*e)["symbol"_key] = symbol_.id;
      (*e)["name"_key] = symbol_.name;
      (*e)["role"_key] = symbol_.role;
      (*e)["tags"_key] = symbol_.tags;
      (*e)["description"_key] = symbol_.description;
      if (commit_new(ctx, em, *t, e, "Sketch: place " + (symbol_.name.empty() ? std::string{"symbol"} : "\"" + symbol_.name + "\"")))
        finish_use(em);
      break;
    }
    // Rectangle / Ellipse.
    vec2 a = start_;
    vec2 b = end;
    if (mods.shift) {
      float side = std::max(std::fabs(b.x - a.x), std::fabs(b.y - a.y));
      b = {a.x + (b.x >= a.x ? side : -side), a.y + (b.y >= a.y ? side : -side)};
    }
    rect r = rect_of(a, b);
    if ((r.max.x - r.min.x) * zoom_ < 3.0f && (r.max.y - r.min.y) * zoom_ < 3.0f)
      break;
    auto e = make_element(*t, tool_ == sketch_tool_kind::ellipse ? sketch_kind::Ellipse : sketch_kind::Rectangle);
    e->set_origin(r.min);
    e->set_size(r.max - r.min);
    if (commit_new(ctx, em, *t, e, tool_ == sketch_tool_kind::ellipse ? "Sketch: draw ellipse" : "Sketch: draw rectangle"))
      finish_use(em);
    break;
  }
  case gesture_mode::poly: {
    // A release adds a vertex; a click on the first vertex closes a polygon.
    if (tool_ == sketch_tool_kind::polygon && points_.size() >= 3 && (end - points_[0]).length() * zoom_ < 10.0f) {
      create_polyline(sketch_kind::Polygon, true, "Sketch: draw polygon");
      break;
    }
    if (points_.empty() || (end - points_.back()).length() * zoom_ >= 1.0f || points_.size() < 2)
      points_.push_back(end);
    break;
  }
  case gesture_mode::erase: {
    mode_ = gesture_mode::none;
    if (auto* hit = hit_test(*t, world, tol))
      erase_ids_.insert(hit->id());
    if (erase_ids_.empty())
      break;
    std::vector<sketch_edit_command::change> ch;
    std::vector<int32_t> sel_after;
    for (int32_t id : erase_ids_)
      if (auto* e = t->layer->find_element(id))
        ch.push_back({id, snapshot_sketch_element(e), nullptr});
    erase_ids_.clear();
    const std::size_t n = ch.size();
    if (n && em.execute(ctx, std::make_unique<sketch_edit_command>(t->scene_name, t->layer_key, std::move(ch),
                                   "Sketch: erase " + std::to_string(n) + (n == 1 ? " element" : " elements"))))
      select_ids(em, *t, {});
    break;
  }
  case gesture_mode::cells:
    if (cell_mode_ == sketch_cell_mode::rect && !cells_erasing_) {
      // Apply the dragged block.
      if (auto* e = t->layer->find_element(cells_id_)) {
        cell_set cs = e->cells();
        sketch_shape sh = e->to_shape();
        auto cell_of = [&](vec2 w) {
          vec2 l = (w - sh.origin) / sh.cell_size;
          return cell_coord{static_cast<int>(std::floor(l.x)), static_cast<int>(std::floor(l.y))};
        };
        cell_coord a = cell_of(start_), b = cell_of(world);
        for (int y = std::min(a.y, b.y); y <= std::max(a.y, b.y); ++y)
          for (int x = std::min(a.x, b.x); x <= std::max(a.x, b.x); ++x)
            if (cs.count() < sketch_limits::kMaxCells)
              cs.set(x, y, true);
        e->set_cells(cs);
      }
    } else if (cell_mode_ == sketch_cell_mode::rect && cells_erasing_) {
      if (auto* e = t->layer->find_element(cells_id_)) {
        cell_set cs = e->cells();
        sketch_shape sh = e->to_shape();
        auto cell_of = [&](vec2 w) {
          vec2 l = (w - sh.origin) / sh.cell_size;
          return cell_coord{static_cast<int>(std::floor(l.x)), static_cast<int>(std::floor(l.y))};
        };
        cell_coord a = cell_of(start_), b = cell_of(world);
        for (int y = std::min(a.y, b.y); y <= std::max(a.y, b.y); ++y)
          for (int x = std::min(a.x, b.x); x <= std::max(a.x, b.x); ++x)
            cs.set(x, y, false);
        e->set_cells(cs);
      }
    }
    end_cells(ctx, em, *t);
    mode_ = gesture_mode::none;
    break;
  case gesture_mode::none:
    break;
  }
}

void sketch_tool::double_click(context& ctx, editor_manager& em, vec2 world, float zoom) {
  zoom_ = std::max(zoom, 1e-4f);
  auto t = resolve(ctx, em);
  if (!t)
    return;
  if (mode_ == gesture_mode::poly) {
    std::vector<vec2> pts = points_;
    // The second click of the double-click already added a near-duplicate vertex.
    if (pts.size() >= 2 && (pts.back() - pts[pts.size() - 2]).length() * zoom_ < 3.0f)
      pts.pop_back();
    const bool polygon = tool_ == sketch_tool_kind::polygon;
    const std::size_t need = polygon ? 3 : 2;
    points_.clear();
    mode_ = gesture_mode::none;
    if (pts.size() < need)
      return;
    auto e = make_element(*t, polygon ? sketch_kind::Polygon : (tool_ == sketch_tool_kind::arrow ? sketch_kind::Arrow : sketch_kind::Line));
    e->set_origin(pts[0]);
    std::vector<vec2> rel;
    for (const auto& p : pts)
      rel.push_back(p - pts[0]);
    e->set_points(rel);
    (*e)["closed"_key] = polygon;
    if (commit_new(ctx, em, *t, e,
            polygon ? "Sketch: draw polygon" : (tool_ == sketch_tool_kind::arrow ? "Sketch: draw arrow" : "Sketch: draw line")))
      finish_use(em);
    return;
  }
  // Double-click on a text element in Select mode keeps it selected (the
  // panel's text field edits it).
  if (tool_ == sketch_tool_kind::select)
    if (auto* hit = hit_test(*t, world, kHitPixels / zoom_))
      select_ids(em, *t, {hit->id()});
}

void sketch_tool::cancel(context& ctx, editor_manager& em) {
  auto t = resolve(ctx, em);
  if (t) {
    if (mode_ == gesture_mode::move) {
      for (std::size_t i = 0; i < moving_ids_.size(); ++i)
        if (auto* e = t->layer->find_element(moving_ids_[i]))
          e->set_origin(before_[i]->origin());
    } else if (mode_ == gesture_mode::cells) {
      if (cells_created_)
        t->layer->remove_element(cells_id_);
      else if (!before_.empty())
        t->layer->put_element(snapshot_sketch_element(before_[0].get()));
    }
  }
  mode_ = gesture_mode::none;
  points_.clear();
  erase_ids_.clear();
  before_.clear();
  status_.clear();
}

// ── cells ────────────────────────────────────────────────────────────────────

bool sketch_tool::paint_cells(sketch_element& e, vec2 world, bool erase) {
  sketch_shape sh = e.to_shape();
  cell_set cs = e.cells();
  vec2 l = (world - sh.origin) / sh.cell_size;
  cell_coord c{static_cast<int>(std::floor(l.x)), static_cast<int>(std::floor(l.y))};
  // Fill the gap since the last cell so fast strokes leave no holes.
  std::vector<cell_coord> path;
  int dx = c.x - cells_last_.x, dy = c.y - cells_last_.y;
  int steps = std::max(std::abs(dx), std::abs(dy));
  for (int i = 1; i <= std::max(1, steps); ++i)
    path.push_back({cells_last_.x + (steps ? dx * i / steps : 0), cells_last_.y + (steps ? dy * i / steps : 0)});
  cells_last_ = c;
  bool changed = false;
  const int half = (brush_size_ - 1) / 2;
  for (const auto& p : path)
    for (int oy = 0; oy < brush_size_; ++oy)
      for (int ox = 0; ox < brush_size_; ++ox) {
        if (!erase && cs.count() >= sketch_limits::kMaxCells) {
          status_ = "cell limit reached";
          continue;
        }
        changed = cs.set(p.x - half + ox, p.y - half + oy, !erase) || changed;
      }
  if (changed)
    e.set_cells(cs);
  return changed;
}

void sketch_tool::start_cells(context& ctx, editor_manager& em, const target& t, vec2 world, sketch_modifiers mods) {
  cells_erasing_ = mods.alt || cell_mode_ == sketch_cell_mode::erase;
  before_.clear();
  cells_created_ = false;
  sketch_element* e = nullptr;
  auto sel = selected(ctx, em, t);
  if (sel.size() == 1 && sel[0]->kind() == sketch_kind::CellShape)
    e = sel[0];
  if (!e) {
    if (cells_erasing_)
      return; // nothing to erase from
    auto fresh = make_element(t, sketch_kind::CellShape);
    float cs = cell_size_;
    fresh->set_origin({snap_value(world.x - cs * 0.5f, cs), snap_value(world.y - cs * 0.5f, cs)});
    (*fresh)["cell_size"_key] = cs;
    (*fresh)["corners"_key] = rounded_ ? "Rounded"_key : "Sharp"_key;
    if (style_.fill_style == sketch_fill_style::None) {
      // A painted area reads best with a see-through fill by default.
      color4 c = style_.stroke_color;
      fresh->set_fill_color({c.r, c.g, c.b, 0.3f});
      (*fresh)["fill_style"_key] = "Solid"_key;
    }
    int32_t id = t.layer->allocate_id();
    (*fresh)["id"_key] = id;
    (*fresh)["order"_key] = t.layer->top_order() + 1;
    (*fresh)["seed"_key] = static_cast<int32_t>((static_cast<uint32_t>(id) * 2654435761u + 17u) & 0x7fffffff);
    e = t.layer->put_element(fresh);
    cells_created_ = true;
  } else {
    before_.push_back(snapshot_sketch_element(e));
  }
  if (!e)
    return;
  cells_id_ = e->id();
  sketch_shape sh = e->to_shape();
  vec2 l = (world - sh.origin) / sh.cell_size;
  cells_last_ = {static_cast<int>(std::floor(l.x)), static_cast<int>(std::floor(l.y))};
  start_ = world;
  mode_ = gesture_mode::cells;
  if (cell_mode_ == sketch_cell_mode::bucket && !cells_erasing_) {
    cell_set cs = e->cells();
    auto region = cs.flood_fill(cells_last_.x, cells_last_.y, sketch_limits::kMaxCells - std::min(cs.count(), sketch_limits::kMaxCells));
    if (!region) {
      status_ = "area is not enclosed";
    } else {
      for (const auto& c : *region)
        cs.set(c.x, c.y, true);
      e->set_cells(cs);
    }
    return;
  }
  if (cell_mode_ == sketch_cell_mode::brush || cell_mode_ == sketch_cell_mode::erase || cells_erasing_) {
    if (cell_mode_ != sketch_cell_mode::rect)
      paint_cells(*e, world, cells_erasing_);
  }
}

void sketch_tool::end_cells(context& ctx, editor_manager& em, const target& t) {
  sketch_element* e = t.layer->find_element(cells_id_);
  if (!e)
    return;
  const bool created = cells_created_;
  cells_created_ = false;
  const std::size_t after_count = e->cells().count();
  const std::size_t before_count = before_.empty() ? 0 : before_[0]->cells().count();
  if (created && after_count == 0) {
    t.layer->remove_element(cells_id_); // nothing was painted
    before_.clear();
    return;
  }
  std::vector<sketch_edit_command::change> ch(1);
  ch[0].id = cells_id_;
  ch[0].before = created ? nullptr : (before_.empty() ? nullptr : before_[0]);
  ch[0].after = after_count == 0 ? nullptr : snapshot_sketch_element(e);
  std::string label;
  if (after_count == 0)
    label = "Sketch: erase cell shape";
  else if (after_count >= before_count)
    label = "Sketch: paint " + std::to_string(after_count - before_count) + " cells";
  else
    label = "Sketch: erase " + std::to_string(before_count - after_count) + " cells";
  const bool unchanged = !created && after_count == before_count && before_.size() == 1 && before_[0]->cells() == e->cells();
  before_.clear();
  if (unchanged)
    return;
  const int32_t id = cells_id_;
  if (after_count == 0) {
    // The shape was emptied: leaving it removes it (the command restores it on undo).
    em.execute(ctx, std::make_unique<sketch_edit_command>(t.scene_name, t.layer_key, std::move(ch), label));
    select_ids(em, t, {});
    return;
  }
  if (em.execute(ctx, std::make_unique<sketch_edit_command>(t.scene_name, t.layer_key, std::move(ch), label)))
    select_ids(em, t, {id});
}

// ── previews ─────────────────────────────────────────────────────────────────

std::vector<sketch_prim> sketch_tool::preview() const {
  std::vector<sketch_prim> out;
  const color4 guide{0.2f, 0.45f, 0.95f, 0.9f};
  auto stroke_px = [&](float px) { return px / zoom_; };
  switch (mode_) {
  case gesture_mode::drag_shape:
    switch (tool_) {
    case sketch_tool_kind::rectangle:
      return shape_preview(sketch_kind::Rectangle, {}, start_, current_);
    case sketch_tool_kind::ellipse:
      return shape_preview(sketch_kind::Ellipse, {}, start_, current_);
    case sketch_tool_kind::symbol:
      return shape_preview(sketch_kind::Symbol, {}, start_, current_);
    case sketch_tool_kind::line:
      return shape_preview(sketch_kind::Line, {start_, current_}, start_, current_);
    case sketch_tool_kind::arrow:
      return shape_preview(sketch_kind::Arrow, {start_, current_}, start_, current_);
    default:
      break;
    }
    break;
  case gesture_mode::poly: {
    std::vector<vec2> pts = points_;
    pts.push_back(has_hover_ ? hover_ : current_);
    return shape_preview(tool_ == sketch_tool_kind::polygon ? sketch_kind::Polygon : sketch_kind::Line, pts, start_, current_);
  }
  case gesture_mode::pen:
    return shape_preview(sketch_kind::Freehand, points_, start_, current_);
  case gesture_mode::rubber: {
    rect r = rect_of(start_, current_.length() == 0 && has_hover_ ? hover_ : (has_hover_ ? hover_ : current_));
    return outline_prims({r.min, {r.max.x, r.min.y}, r.max, {r.min.x, r.max.y}}, true, guide, stroke_px(1.0f), 1);
  }
  case gesture_mode::cells:
    if (cell_mode_ == sketch_cell_mode::rect && has_hover_) {
      rect r = rect_of(start_, hover_);
      return outline_prims({r.min, {r.max.x, r.min.y}, r.max, {r.min.x, r.max.y}}, true, guide, stroke_px(1.5f), 1);
    }
    break;
  default:
    break;
  }
  if (tool_ == sketch_tool_kind::cells && has_hover_ && mode_ == gesture_mode::none) {
    // Brush ghost on the default grid.
    float cs = cell_size_;
    vec2 base{std::floor(hover_.x / cs) * cs, std::floor(hover_.y / cs) * cs};
    float half = static_cast<float>((brush_size_ - 1) / 2) * cs;
    vec2 lo = base - vec2{half, half};
    vec2 hi = lo + vec2{cs * brush_size_, cs * brush_size_};
    return outline_prims({lo, {hi.x, lo.y}, hi, {lo.x, hi.y}}, true, guide, stroke_px(1.5f), 0);
  }
  return out;
}

// ── actions ──────────────────────────────────────────────────────────────────

bool sketch_tool::delete_selection(context& ctx, editor_manager& em) {
  auto t = resolve(ctx, em);
  if (!t)
    return false;
  auto sel = selected(ctx, em, *t);
  if (sel.empty())
    return false;
  std::vector<sketch_edit_command::change> ch;
  for (auto* e : sel)
    ch.push_back({e->id(), snapshot_sketch_element(e), nullptr});
  const std::size_t n = ch.size();
  bool ok = em.execute(ctx, std::make_unique<sketch_edit_command>(t->scene_name, t->layer_key, std::move(ch),
                                "Sketch: delete " + std::to_string(n) + (n == 1 ? " element" : " elements")));
  if (ok)
    select_ids(em, *t, {});
  return ok;
}

bool sketch_tool::duplicate_selection(context& ctx, editor_manager& em) {
  auto t = resolve(ctx, em);
  if (!t)
    return false;
  auto sel = selected(ctx, em, *t);
  if (sel.empty())
    return false;
  std::vector<sketch_edit_command::change> ch;
  std::vector<int32_t> new_ids;
  int32_t order = t->layer->top_order();
  std::map<int32_t, int32_t> group_map;
  int32_t next_group = 0;
  for (auto* e : t->layer->elements())
    next_group = std::max(next_group, e->group());
  for (auto* src : sel) {
    auto copy = snapshot_sketch_element(src);
    int32_t id = t->layer->allocate_id();
    (*copy)["id"_key] = id;
    (*copy)["order"_key] = ++order;
    (*copy)["seed"_key] = static_cast<int32_t>((static_cast<uint32_t>(id) * 2654435761u + 17u) & 0x7fffffff);
    copy->set_origin(copy->origin() + vec2{20.0f, 20.0f});
    if (copy->group() != 0) {
      auto it = group_map.find(copy->group());
      if (it == group_map.end())
        it = group_map.emplace(copy->group(), ++next_group).first;
      (*copy)["group"_key] = it->second;
    }
    ch.push_back({id, nullptr, copy});
    new_ids.push_back(id);
  }
  const std::size_t n = ch.size();
  bool ok = em.execute(ctx, std::make_unique<sketch_edit_command>(t->scene_name, t->layer_key, std::move(ch),
                                "Sketch: duplicate " + std::to_string(n) + (n == 1 ? " element" : " elements")));
  if (ok)
    select_ids(em, *t, new_ids);
  return ok;
}

bool sketch_tool::nudge_selection(context& ctx, editor_manager& em, vec2 delta) {
  auto t = resolve(ctx, em);
  if (!t)
    return false;
  auto sel = selected(ctx, em, *t);
  if (sel.empty())
    return false;
  std::vector<sketch_edit_command::change> ch;
  for (auto* e : sel) {
    auto before = snapshot_sketch_element(e);
    auto after = snapshot_sketch_element(e);
    after->set_origin(after->origin() + delta);
    ch.push_back({e->id(), before, after});
  }
  const std::size_t n = ch.size();
  return em.execute(ctx, std::make_unique<sketch_edit_command>(t->scene_name, t->layer_key, std::move(ch),
                            "Sketch: nudge " + std::to_string(n) + (n == 1 ? " element" : " elements")),
      /*merge_id=*/0);
}

bool sketch_tool::reorder_selection(context& ctx, editor_manager& em, reorder how) {
  auto t = resolve(ctx, em);
  if (!t)
    return false;
  auto sel = selected(ctx, em, *t);
  if (sel.empty())
    return false;
  auto all = t->layer->elements();
  std::set<int32_t> chosen;
  for (auto* e : sel)
    chosen.insert(e->id());
  // Rebuild the draw order as a list, move the chosen ones, renumber.
  std::vector<sketch_element*> order = all;
  auto is_chosen = [&](sketch_element* e) { return chosen.count(e->id()) > 0; };
  if (how == reorder::to_front) {
    std::stable_partition(order.begin(), order.end(), [&](sketch_element* e) { return !is_chosen(e); });
  } else if (how == reorder::to_back) {
    std::stable_partition(order.begin(), order.end(), is_chosen);
  } else if (how == reorder::forward) {
    for (std::size_t i = order.size(); i-- > 0;)
      if (is_chosen(order[i]) && i + 1 < order.size() && !is_chosen(order[i + 1]))
        std::swap(order[i], order[i + 1]);
  } else {
    for (std::size_t i = 0; i < order.size(); ++i)
      if (is_chosen(order[i]) && i > 0 && !is_chosen(order[i - 1]))
        std::swap(order[i], order[i - 1]);
  }
  std::vector<sketch_edit_command::change> ch;
  for (std::size_t i = 0; i < order.size(); ++i) {
    int32_t want = static_cast<int32_t>(i) + 1;
    if (order[i]->order() == want)
      continue;
    auto before = snapshot_sketch_element(order[i]);
    auto after = snapshot_sketch_element(order[i]);
    (*after)["order"_key] = want;
    ch.push_back({order[i]->id(), before, after});
  }
  if (ch.empty())
    return false;
  static const char* names[] = {"bring to front", "send to back", "bring forward", "send backward"};
  return em.execute(ctx, std::make_unique<sketch_edit_command>(t->scene_name, t->layer_key, std::move(ch),
                            std::string{"Sketch: "} + names[static_cast<int>(how)]));
}

bool sketch_tool::group_selection(context& ctx, editor_manager& em, bool group) {
  auto t = resolve(ctx, em);
  if (!t)
    return false;
  auto sel = selected(ctx, em, *t);
  if (sel.size() < (group ? 2u : 1u))
    return false;
  int32_t gid = 0;
  if (group)
    for (auto* e : t->layer->elements())
      gid = std::max(gid, e->group());
  ++gid;
  std::vector<sketch_edit_command::change> ch;
  for (auto* e : sel) {
    auto before = snapshot_sketch_element(e);
    auto after = snapshot_sketch_element(e);
    (*after)["group"_key] = group ? gid : int32_t{0};
    ch.push_back({e->id(), before, after});
  }
  return em.execute(ctx, std::make_unique<sketch_edit_command>(t->scene_name, t->layer_key, std::move(ch),
      group ? "Sketch: group elements" : "Sketch: ungroup elements"));
}

void sketch_tool::mutate_style(sketch_element* after_ptr, const sketch_style_change& c) {
  sketch_element* after = after_ptr;
    if (c.stroke_color)
      after->set_stroke_color(*c.stroke_color);
    if (c.fill_color) {
      after->set_fill_color(*c.fill_color);
      if (c.fill_color->a > 0.0f && after->fill_style() == sketch_fill_style::None && !c.fill_style)
        (*after)["fill_style"_key] = "Solid"_key;
    }
    if (c.fill_style)
      (*after)["fill_style"_key] = *c.fill_style == sketch_fill_style::Solid        ? "Solid"_key
                                   : *c.fill_style == sketch_fill_style::Hachure    ? "Hachure"_key
                                   : *c.fill_style == sketch_fill_style::CrossHatch ? "CrossHatch"_key
                                                                                    : "None"_key;
    if (c.stroke_width)
      (*after)["stroke_width"_key] = *c.stroke_width;
    if (c.stroke_style)
      (*after)["stroke_style"_key] = *c.stroke_style == sketch_stroke_style::Dashed   ? "Dashed"_key
                                     : *c.stroke_style == sketch_stroke_style::Dotted ? "Dotted"_key
                                                                                      : "Solid"_key;
    if (c.roughness)
      (*after)["roughness"_key] = *c.roughness == 0 ? "Architect"_key : *c.roughness == 2 ? "Cartoonist"_key : "Artist"_key;
    if (c.opacity)
      (*after)["opacity"_key] = *c.opacity;
    if (c.rounded_corners && after->kind() == sketch_kind::CellShape)
      (*after)["corners"_key] = *c.rounded_corners ? "Rounded"_key : "Sharp"_key;
}

bool sketch_tool::apply_style(context& ctx, editor_manager& em, const sketch_style_change& c, uint64_t merge_id) {
  // Defaults always follow, so the next element picks the choice up too.
  if (c.stroke_color) style_.stroke_color = *c.stroke_color;
  if (c.fill_color) style_.fill_color = *c.fill_color;
  if (c.fill_style) style_.fill_style = *c.fill_style;
  if (c.stroke_width) style_.stroke_width = *c.stroke_width;
  if (c.stroke_style) style_.stroke_style = *c.stroke_style;
  if (c.roughness) style_.roughness = *c.roughness;
  if (c.opacity) style_.opacity = *c.opacity;
  if (c.rounded_corners) rounded_ = *c.rounded_corners;
  auto t = resolve(ctx, em);
  if (!t)
    return false;
  auto sel = selected(ctx, em, *t);
  if (sel.empty())
    return true; // only the defaults changed
  std::vector<sketch_edit_command::change> ch;
  for (auto* e : sel) {
    auto before = snapshot_sketch_element(e);
    auto after = snapshot_sketch_element(e);
    mutate_style(after.get(), c);
    ch.push_back({e->id(), before, after});
  }
  const bool recolor = c.stroke_color || c.fill_color;
  return em.execute(ctx, std::make_unique<sketch_edit_command>(t->scene_name, t->layer_key, std::move(ch),
      recolor ? "Sketch: recolor" : "Sketch: change style"), merge_id);
}

bool sketch_tool::apply_style_live(context& ctx, editor_manager& em, const sketch_style_change& c) {
  if (c.stroke_color) style_.stroke_color = *c.stroke_color;
  if (c.fill_color) style_.fill_color = *c.fill_color;
  if (c.fill_style) style_.fill_style = *c.fill_style;
  if (c.stroke_width) style_.stroke_width = *c.stroke_width;
  if (c.stroke_style) style_.stroke_style = *c.stroke_style;
  if (c.roughness) style_.roughness = *c.roughness;
  if (c.opacity) style_.opacity = *c.opacity;
  if (c.rounded_corners) rounded_ = *c.rounded_corners;
  auto t = resolve(ctx, em);
  if (!t)
    return false;
  auto sel = selected(ctx, em, *t);
  if (sel.empty())
    return true;
  if (!live_active_) {
    // First tick of a drag: remember how everything looked.
    live_before_.clear();
    for (auto* e : sel)
      live_before_.push_back(snapshot_sketch_element(e));
    live_active_ = true;
    live_scene_ = t->scene_name;
    live_layer_ = t->layer_key;
  }
  // Cheap in-place edit: no command, no history, no events. The overlay redraws
  // the changed elements next frame.
  for (auto* e : sel)
    mutate_style(e, c);
  return true;
}

bool sketch_tool::commit_style_live(context& ctx, editor_manager& em) {
  if (!live_active_)
    return false;
  live_active_ = false;
  std::vector<std::shared_ptr<sketch_element>> before = std::move(live_before_);
  live_before_.clear();
  scene_ptr sc = ctx.scene_manager ? ctx.scene_manager->find(live_scene_) : nullptr;
  sketch_layer* lyr = sc ? find_sketch_layer_by_key(*sc, live_layer_) : nullptr;
  if (!lyr)
    return false;
  std::vector<sketch_edit_command::change> ch;
  for (auto& b : before) {
    auto* now = lyr->find_element(b->id());
    if (now)
      ch.push_back({b->id(), b, snapshot_sketch_element(now)});
  }
  if (ch.empty())
    return false;
  // The live edits already changed the elements; the command re-applies the
  // same "after" and records the "before" for undo.
  return em.execute(ctx, std::make_unique<sketch_edit_command>(live_scene_, live_layer_, std::move(ch), "Sketch: change style"));
}


bool sketch_tool::set_text_field(context& ctx, editor_manager& em, const std::string& field, const std::string& value) {
  static const std::set<std::string> allowed{"name", "description", "tags", "role", "notes", "text", "show_label", "font_size"};
  if (!allowed.count(field))
    return false;
  auto t = resolve(ctx, em);
  if (!t)
    return false;
  auto sel = selected(ctx, em, *t);
  if (sel.empty())
    return false;
  std::vector<sketch_edit_command::change> ch;
  for (auto* e : sel) {
    auto before = snapshot_sketch_element(e);
    auto after = snapshot_sketch_element(e);
    if (field == "tags")
      (*after)["tags"_key] = normalize_tags(value);
    else if (field == "show_label")
      (*after)["show_label"_key] = value == "true";
    else if (field == "font_size")
      (*after)["font_size"_key] = std::clamp(static_cast<float>(std::atof(value.c_str())), 4.0f, 400.0f);
    else
      (*after)[key_t{field}] = value;
    after->clamp_limits();
    if (after->kind() == sketch_kind::Text && (field == "text" || field == "font_size"))
      after->set_size(text_box(after->get_as<std::string>("text"_key, std::string{}), after->get_as<float>("font_size"_key, 20.0f)));
    ch.push_back({e->id(), before, after});
  }
  std::string label = field == "text" ? "Sketch: edit text" : "Sketch: describe \"" + (sel[0]->name().empty() ? field : sel[0]->name()) + "\"";
  return em.execute(ctx, std::make_unique<sketch_edit_command>(t->scene_name, t->layer_key, std::move(ch), label));
}

bool sketch_tool::select_all(context& ctx, editor_manager& em) {
  auto t = resolve(ctx, em);
  if (!t)
    return false;
  std::vector<int32_t> ids;
  for (auto* e : t->layer->elements())
    ids.push_back(e->id());
  select_ids(em, *t, ids);
  return true;
}

} // namespace bdg::genie
