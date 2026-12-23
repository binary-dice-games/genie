// MIT License © 2026 Binary Dice Games
/// @file ui_layout.cpp
/// @brief Anchors, canvas scaling and layout arrangements
///        (spec/44_game_ui/DESIGN.md sections 5.1-5.3).
#include "src/game_ui/ui_layout.hpp"

#include <algorithm>
#include <cmath>

namespace bdg::genie::ui {

namespace {

float axis_of(vec2 v, int axis) {
  return axis == 0 ? v.x : v.y;
}

float& axis_ref(vec2& v, int axis) {
  return axis == 0 ? v.x : v.y;
}

/// Margin before / after an item on @p axis.
float margin_lo(const edges4& m, int axis) {
  return axis == 0 ? m[0] : m[1];
}
float margin_hi(const edges4& m, int axis) {
  return axis == 0 ? m[2] : m[3];
}

bool controls(const layout_spec& s, int axis) {
  return axis == 0 ? s.control_width : s.control_height;
}
bool expands(const layout_spec& s, int axis) {
  return axis == 0 ? s.expand_width : s.expand_height;
}

float pref_of(const layout_item& it, int axis) {
  return std::max(axis_of(it.min, axis), axis_of(it.preferred, axis));
}

} // namespace

const std::vector<anchor_preset>& anchor_presets() {
  static const std::vector<anchor_preset> presets{
      {"Top Left", {0.0f, 0.0f}, {0.0f, 0.0f}},
      {"Top", {0.5f, 0.0f}, {0.5f, 0.0f}},
      {"Top Right", {1.0f, 0.0f}, {1.0f, 0.0f}},
      {"Left", {0.0f, 0.5f}, {0.0f, 0.5f}},
      {"Center", {0.5f, 0.5f}, {0.5f, 0.5f}},
      {"Right", {1.0f, 0.5f}, {1.0f, 0.5f}},
      {"Bottom Left", {0.0f, 1.0f}, {0.0f, 1.0f}},
      {"Bottom", {0.5f, 1.0f}, {0.5f, 1.0f}},
      {"Bottom Right", {1.0f, 1.0f}, {1.0f, 1.0f}},
      {"Stretch Top", {0.0f, 0.0f}, {1.0f, 0.0f}},
      {"Stretch Middle", {0.0f, 0.5f}, {1.0f, 0.5f}},
      {"Stretch Bottom", {0.0f, 1.0f}, {1.0f, 1.0f}},
      {"Stretch Left", {0.0f, 0.0f}, {0.0f, 1.0f}},
      {"Stretch Center", {0.5f, 0.0f}, {0.5f, 1.0f}},
      {"Stretch Right", {1.0f, 0.0f}, {1.0f, 1.0f}},
      {"Stretch", {0.0f, 0.0f}, {1.0f, 1.0f}},
  };
  return presets;
}

std::optional<std::size_t> find_anchor_preset(vec2 anchor_min, vec2 anchor_max) {
  const auto& presets = anchor_presets();
  auto same = [](vec2 a, vec2 b) { return std::abs(a.x - b.x) < 1e-4f && std::abs(a.y - b.y) < 1e-4f; };
  for (std::size_t i = 0; i < presets.size(); ++i)
    if (same(presets[i].anchor_min, anchor_min) && same(presets[i].anchor_max, anchor_max))
      return i;
  return std::nullopt;
}

rect_spec rebase_anchors(const rect& parent, const rect_spec& spec, vec2 anchor_min, vec2 anchor_max,
                         bool set_pivot) {
  const rect edges = anchored_rect(parent, spec);
  rect_spec out = spec;
  out.anchor_min = anchor_min;
  out.anchor_max = anchor_max;
  const vec2 size{parent.max.x - parent.min.x, parent.max.y - parent.min.y};
  const vec2 a0{parent.min.x + size.x * anchor_min.x, parent.min.y + size.y * anchor_min.y};
  const vec2 a1{parent.min.x + size.x * anchor_max.x, parent.min.y + size.y * anchor_max.y};
  out.offset_min = edges.min - a0;
  out.offset_max = edges.max - a1;
  if (set_pivot)
    for (int axis = 0; axis < 2; ++axis) {
      const float lo = axis_of(anchor_min, axis), hi = axis_of(anchor_max, axis);
      axis_ref(out.pivot, axis) = lo == hi ? lo : 0.5f;
    }
  return out;
}

rect_spec drag_rect_handle(const rect_spec& start, rect_handle handle, vec2 delta, bool snap) {
  bool lo_x = false, hi_x = false, lo_y = false, hi_y = false;
  switch (handle) {
  case rect_handle::none:
    return start;
  case rect_handle::body:
    lo_x = hi_x = lo_y = hi_y = true;
    break;
  case rect_handle::left:
    lo_x = true;
    break;
  case rect_handle::right:
    hi_x = true;
    break;
  case rect_handle::top:
    lo_y = true;
    break;
  case rect_handle::bottom:
    hi_y = true;
    break;
  case rect_handle::top_left:
    lo_x = lo_y = true;
    break;
  case rect_handle::top_right:
    hi_x = lo_y = true;
    break;
  case rect_handle::bottom_left:
    lo_x = hi_y = true;
    break;
  case rect_handle::bottom_right:
    hi_x = hi_y = true;
    break;
  }
  auto move = [snap](float v, float d) { return snap ? std::round(v + d) : v + d; };
  rect_spec out = start;
  if (lo_x)
    out.offset_min.x = move(start.offset_min.x, delta.x);
  if (hi_x)
    out.offset_max.x = move(start.offset_max.x, delta.x);
  if (lo_y)
    out.offset_min.y = move(start.offset_min.y, delta.y);
  if (hi_y)
    out.offset_max.y = move(start.offset_max.y, delta.y);
  return out;
}

bool handle_resizes(rect_handle handle, int axis) {
  switch (handle) {
  case rect_handle::none:
  case rect_handle::body:
    return false;
  case rect_handle::left:
  case rect_handle::right:
    return axis == 0;
  case rect_handle::top:
  case rect_handle::bottom:
    return axis == 1;
  default:
    return true;
  }
}

rect_spec with_fixed_size(const rect& parent, const rect_spec& spec, int axis, float size) {
  const rect edges = resize_about_pivot(anchored_rect(parent, spec), axis, size, spec.pivot);
  const float lo = axis_of(parent.min, axis);
  const float extent = axis_of(parent.max, axis) - lo;
  rect_spec out = spec;
  axis_ref(out.offset_min, axis) = axis_of(edges.min, axis) - (lo + extent * axis_of(spec.anchor_min, axis));
  axis_ref(out.offset_max, axis) = axis_of(edges.max, axis) - (lo + extent * axis_of(spec.anchor_max, axis));
  return out;
}

rect_handle hit_rect_handle(const std::array<vec2, 4>& corners, vec2 point, float radius) {
  auto dist2 = [](vec2 a, vec2 b) { return (a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y); };
  const float r2 = radius * radius;
  static constexpr rect_handle kCorners[4] = {
      rect_handle::top_left, rect_handle::top_right, rect_handle::bottom_right, rect_handle::bottom_left};
  static constexpr rect_handle kEdges[4] = {
      rect_handle::top, rect_handle::right, rect_handle::bottom, rect_handle::left};
  for (int i = 0; i < 4; ++i)
    if (dist2(corners[i], point) <= r2)
      return kCorners[i];
  bool inside = true;
  float sign = 0.0f;
  for (int i = 0; i < 4; ++i) {
    const vec2 a = corners[i], b = corners[(i + 1) % 4];
    const vec2 ab{b.x - a.x, b.y - a.y}, ap{point.x - a.x, point.y - a.y};
    const float len2 = ab.x * ab.x + ab.y * ab.y;
    const float t = len2 > 0.0f ? std::clamp((ap.x * ab.x + ap.y * ab.y) / len2, 0.0f, 1.0f) : 0.0f;
    if (dist2({a.x + ab.x * t, a.y + ab.y * t}, point) <= r2)
      return kEdges[i];
    const float cross = ab.x * ap.y - ab.y * ap.x;
    if (cross != 0.0f) {
      if (sign == 0.0f)
        sign = cross;
      else if ((cross > 0.0f) != (sign > 0.0f))
        inside = false;
    }
  }
  return inside && sign != 0.0f ? rect_handle::body : rect_handle::none;
}

rect anchored_rect(const rect& parent, const rect_spec& s) {
  const vec2 size{parent.max.x - parent.min.x, parent.max.y - parent.min.y};
  const vec2 a0{parent.min.x + size.x * s.anchor_min.x, parent.min.y + size.y * s.anchor_min.y};
  const vec2 a1{parent.min.x + size.x * s.anchor_max.x, parent.min.y + size.y * s.anchor_max.y};
  rect r{a0 + s.offset_min, a1 + s.offset_max};
  for (int axis = 0; axis < 2; ++axis) {
    float& lo = axis_ref(r.min, axis);
    float& hi = axis_ref(r.max, axis);
    if (hi < lo) {
      const float p = lo + (hi - lo) * axis_of(s.pivot, axis);
      lo = hi = p;
    }
  }
  return r;
}

rect resize_about_pivot(const rect& r, int axis, float size, vec2 pivot) {
  rect out = r;
  const float lo = axis_of(r.min, axis);
  const float hi = axis_of(r.max, axis);
  const float p = axis_of(pivot, axis);
  const float at = lo + (hi - lo) * p;
  axis_ref(out.min, axis) = at - size * p;
  axis_ref(out.max, axis) = at + size * (1.0f - p);
  return out;
}

float canvas_scale(scale_mode mode, vec2 view, vec2 reference, float match, float scale, float zoom) {
  const float extra = scale > 0.0f ? scale : 1.0f;
  switch (mode) {
  case scale_mode::constant_layer_units:
    return extra;
  case scale_mode::constant_pixels:
    return extra / (zoom > 0.0f ? zoom : 1.0f);
  case scale_mode::reference_resolution:
  default: {
    if (reference.x <= 0.0f || reference.y <= 0.0f || view.x <= 0.0f || view.y <= 0.0f)
      return extra;
    // The reference resolution is in window pixels; the view in layer
    // units. Compare like with like: the view in pixels is view * zoom.
    const float z = zoom > 0.0f ? zoom : 1.0f;
    const float wx = std::log2(view.x * z / reference.x);
    const float wy = std::log2(view.y * z / reference.y);
    const float m = std::clamp(match, 0.0f, 1.0f);
    const float pixels_per_ref_unit = std::exp2(wx + (wy - wx) * m);
    return extra * pixels_per_ref_unit / z;
  }
  }
}

std::vector<rect> arrange(const layout_spec& s, const rect& area, const std::vector<layout_item>& items) {
  std::vector<rect> out(items.size());
  if (items.empty())
    return out;
  const rect content{{area.min.x + s.padding[0], area.min.y + s.padding[1]},
      {area.max.x - s.padding[2], area.max.y - s.padding[3]}};
  const vec2 avail{std::max(0.0f, content.max.x - content.min.x), std::max(0.0f, content.max.y - content.min.y)};
  const size_t n = items.size();
  auto order = [&](size_t i) { return s.reverse ? n - 1 - i : i; };

  if (s.kind == layout_kind::grid) {
    const vec2 cell{std::max(0.0f, s.cell.x), std::max(0.0f, s.cell.y)};
    const int count = std::max(1, s.count);
    int cols = 1;
    if (s.constraint == grid_constraint::fixed_columns)
      cols = count;
    else if (s.constraint == grid_constraint::fixed_rows)
      cols = static_cast<int>((n + static_cast<size_t>(count) - 1) / static_cast<size_t>(count));
    else
      cols = std::max(1, static_cast<int>(std::floor((avail.x + s.spacing.x) / std::max(1e-3f, cell.x + s.spacing.x))));
    cols = std::max(1, std::min(cols, static_cast<int>(n)));
    const int rows = static_cast<int>((n + static_cast<size_t>(cols) - 1) / static_cast<size_t>(cols));
    const vec2 block{static_cast<float>(cols) * cell.x + static_cast<float>(cols - 1) * s.spacing.x,
        static_cast<float>(rows) * cell.y + static_cast<float>(rows - 1) * s.spacing.y};
    const vec2 start{content.min.x + (avail.x - block.x) * s.align.x, content.min.y + (avail.y - block.y) * s.align.y};
    for (size_t i = 0; i < n; ++i) {
      const size_t slot = order(i);
      const float x = start.x + static_cast<float>(slot % static_cast<size_t>(cols)) * (cell.x + s.spacing.x);
      const float y = start.y + static_cast<float>(slot / static_cast<size_t>(cols)) * (cell.y + s.spacing.y);
      out[i] = rect{{x, y}, {x + cell.x, y + cell.y}};
    }
    return out;
  }

  const int main = s.kind == layout_kind::horizontal ? 0 : 1;
  const int cross = 1 - main;
  const float spacing = axis_of(s.spacing, main);

  // Main-axis sizes.
  std::vector<float> size(n);
  float used = 0.0f;
  for (size_t i = 0; i < n; ++i) {
    const layout_item& it = items[i];
    size[i] = controls(s, main) ? pref_of(it, main) : axis_of(it.own, main);
    used += size[i] + margin_lo(it.margin, main) + margin_hi(it.margin, main);
  }
  used += spacing * static_cast<float>(n - 1);
  const float avail_main = axis_of(avail, main);
  float extra = avail_main - used;
  if (extra > 0.0f && controls(s, main) && expands(s, main)) {
    float weight = 0.0f;
    for (const layout_item& it : items)
      weight += std::max(0.0f, axis_of(it.flexible, main));
    for (size_t i = 0; i < n; ++i) {
      const float w = weight > 0.0f ? std::max(0.0f, axis_of(items[i].flexible, main)) / weight
                                    : 1.0f / static_cast<float>(n);
      size[i] += extra * w;
    }
    extra = 0.0f;
  }
  float pos = axis_of(content.min, main) + std::max(0.0f, extra) * axis_of(s.align, main);

  for (size_t k = 0; k < n; ++k) {
    const size_t i = s.reverse ? n - 1 - k : k;
    const layout_item& it = items[i];
    pos += margin_lo(it.margin, main);
    // Cross axis.
    const float cross_room =
        axis_of(avail, cross) - margin_lo(it.margin, cross) - margin_hi(it.margin, cross);
    float cross_size = axis_of(it.own, cross);
    if (controls(s, cross))
      cross_size = expands(s, cross) ? std::max(0.0f, cross_room) : pref_of(it, cross);
    const float cross_pos = axis_of(content.min, cross) + margin_lo(it.margin, cross) +
        (cross_room - cross_size) * axis_of(s.align, cross);
    rect r;
    axis_ref(r.min, main) = pos;
    axis_ref(r.max, main) = pos + size[i];
    axis_ref(r.min, cross) = cross_pos;
    axis_ref(r.max, cross) = cross_pos + cross_size;
    out[i] = r;
    pos += size[i] + margin_hi(it.margin, main) + spacing;
  }
  return out;
}

vec2 preferred_size(const layout_spec& s, const std::vector<layout_item>& items) {
  vec2 out{s.padding[0] + s.padding[2], s.padding[1] + s.padding[3]};
  const size_t n = items.size();
  if (n == 0)
    return out;
  if (s.kind == layout_kind::grid) {
    const int count = std::max(1, s.count);
    int cols = static_cast<int>(n);
    if (s.constraint == grid_constraint::fixed_columns)
      cols = count;
    else if (s.constraint == grid_constraint::fixed_rows)
      cols = static_cast<int>((n + static_cast<size_t>(count) - 1) / static_cast<size_t>(count));
    cols = std::max(1, std::min(cols, static_cast<int>(n)));
    const int rows = static_cast<int>((n + static_cast<size_t>(cols) - 1) / static_cast<size_t>(cols));
    out.x += static_cast<float>(cols) * s.cell.x + static_cast<float>(cols - 1) * s.spacing.x;
    out.y += static_cast<float>(rows) * s.cell.y + static_cast<float>(rows - 1) * s.spacing.y;
    return out;
  }
  const int main = s.kind == layout_kind::horizontal ? 0 : 1;
  const int cross = 1 - main;
  float sum = axis_of(s.spacing, main) * static_cast<float>(n - 1);
  float widest = 0.0f;
  for (const layout_item& it : items) {
    const float m = controls(s, main) ? pref_of(it, main) : axis_of(it.own, main);
    const float c = controls(s, cross) ? pref_of(it, cross) : axis_of(it.own, cross);
    sum += m + margin_lo(it.margin, main) + margin_hi(it.margin, main);
    widest = std::max(widest, c + margin_lo(it.margin, cross) + margin_hi(it.margin, cross));
  }
  axis_ref(out, main) += sum;
  axis_ref(out, cross) += widest;
  return out;
}

} // namespace bdg::genie::ui
