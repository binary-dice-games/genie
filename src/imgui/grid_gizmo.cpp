// MIT License © 2026 Binary Dice Games
/**
 * @file grid_gizmo.cpp
 * @brief The Scene view's grid gizmo: knobs that pick the floor, depth row and
 *        column, and slice the scene around them, each on an arm pointing the
 *        way the view draws its axis (spec/21_editor_ux/DESIGN.md section 4.2).
 */
#include "src/imgui/viewport_editor.hpp"
#include "src/imgui/ui_scale.hpp"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <utility>

#ifdef WISH_IMGUI_ENABLED

#ifndef GENIE_PLAYER_ONLY

namespace bdg::genie::viewport {

namespace {

// Layout pixels, scaled by ui_px().
constexpr float kMargin = 8.0f;    ///< From the view's edges to the gizmo's.
constexpr float kKnobAt = 44.0f;   ///< Along an arm.
constexpr float kKnobRadius = 11.0f;
constexpr float kTick = 9.0f;      ///< Drag distance of one slice.
constexpr float kEndGap = 17.0f;   ///< From the knob to a range handle of 0.
constexpr float kEndTravel = 24.0f; ///< Longer ranges stop here (the number says how long).
constexpr float kInnerEnd = 24.0f;
constexpr float kHandleRadius = 6.0f;
constexpr float kToggleAt = 100.0f;
constexpr float kToggleHalf = 8.0f;
constexpr float kModeHalfWidth = 17.0f;
constexpr float kModeHalfHeight = 9.0f;
constexpr float kSameWay = 0.82f;   ///< cos 35: arms closer than this would overlap.
constexpr float kProbeAt = 100.0f;  ///< From the corner to where the directions are taken.

struct axis_style {
  tile_axis axis;
  ImU32 color;
  const char* letter;
  const char* name;
};

constexpr axis_style kAxes[] = {
    {tile_axis::level, IM_COL32(70, 130, 250, 255), "Z", "Floor"},
    {tile_axis::row, IM_COL32(70, 200, 90, 255), "Y", "Depth row"},
    {tile_axis::column, IM_COL32(220, 60, 60, 255), "X", "Column"},
};

const axis_style& style_of(tile_axis axis) {
  return kAxes[static_cast<size_t>(axis)];
}

/// @brief The screen directions of the three axes toward larger indices, as
///        @p view draws them near its bottom-left corner: in the order of
///        `kAxes`, unit vectors.
std::array<vec2, 3> axis_directions(const view_2d& view) {
  const vec2 probe = view.origin + vec2{ui_px(kProbeAt), view.size.y - ui_px(kProbeAt)};
  vec2 floor{};
  float height = 0.0f;
  if (view.pitch == view_pitch::side) {
    const float row = view.turn(view.camera).y;
    const vec2 on_row = view.point_on_row(probe, row);
    floor = view.unturn({on_row.x, row});
    height = on_row.y;
  } else if (const auto hit = view.point_on_floor(probe, 0.0f)) {
    floor = *hit;
  } else {
    floor = view.camera;
  }
  auto screen = [&](vec2 at, float z) { return view.to_screen_raised(at, {at.x, at.y - z}); };
  constexpr float kStep = 4.0f;
  const vec2 from = screen(floor, height);
  auto direction = [&](vec2 to, vec2 ground) {
    const vec2 d = to - from;
    if (d.length() > 0.05f * kStep * view.zoom)
      return d * (1.0f / d.length());
    // An axis into the screen (a flat side view): drawn obliquely, down to the
    // left when it comes toward the viewer.
    return view.turn_vector(ground).y > 0.0f ? vec2{-0.70710678f, 0.70710678f} : vec2{0.70710678f, -0.70710678f};
  };
  return {direction(screen(floor, height + kStep), {0.0f, -1.0f}),
      direction(screen(floor + vec2{0.0f, kStep}, height), {0.0f, 1.0f}),
      direction(screen(floor + vec2{kStep, 0.0f}, height), {1.0f, 0.0f})};
}

/// @brief @p dir, or when it would overlap the arm along @p a or @p b, the
///        direction 45 degrees from that arm: on the side @p dir already is,
///        else away from the other arm. All are unit vectors.
vec2 clear_of(vec2 dir, vec2 a, vec2 b) {
  if (dir.dot(b) > dir.dot(a))
    std::swap(a, b);
  if (dir.dot(a) <= kSameWay)
    return dir;
  const vec2 across{-a.y, a.x};
  float side = dir.dot(across);
  if (std::abs(side) < 0.1f)
    side = -b.dot(across);
  auto leaning = [&](float sign) { return (a + across * sign) * 0.70710678f; };
  const float sign = side < 0.0f ? -1.0f : 1.0f;
  const vec2 out = leaning(sign);
  return out.dot(b) > kSameWay ? leaning(-sign) : out;
}

/// @brief One axis of a view's gizmo on screen.
struct arm {
  vec2 base{}; ///< The gizmo's origin, where all arms meet.
  vec2 dir{};

  vec2 along(float distance) const { return base + dir * ui_px(distance); }
  vec2 knob() const { return along(kKnobAt); }
  vec2 toggle() const { return along(kToggleAt); }
  vec2 above(const slice_range& r) const {
    return along(kKnobAt + kEndGap + std::min(static_cast<float>(r.above) * kTick, kEndTravel));
  }
  vec2 below(const slice_range& r) const {
    return along(std::max(kKnobAt - kEndGap - static_cast<float>(r.below) * kTick, kInnerEnd));
  }
};

/// @brief Screen places of one view's gizmo.
struct layout {
  vec2 origin{};
  std::array<arm, 3> arms{}; ///< In the order of `kAxes`.

  const arm& of(tile_axis axis) const { return arms[static_cast<size_t>(axis)]; }
};

/// @brief The gizmo of @p view, when it is shown: with the grid on, a tile
///        tool selected or the grid sliced, and the view large enough.
std::optional<layout> gizmo_layout(const editor_manager& em, const view_2d& view) {
  if (!em.show_grid() && em.current_tile_tool() == tile_tool::none && !em.slicing())
    return std::nullopt;
  // Arms about an origin at (0, 0) first, then into the view's corner.
  layout out;
  auto directions = axis_directions(view);
  // The axis out of the view's plane has no direction of its own on screen (a
  // floor's height is drawn up, as is +X or +Y in some headings): it gives way.
  const auto depth = static_cast<size_t>(slice_axis(view.pitch, view.heading));
  directions[depth] = clear_of(directions[depth], directions[(depth + 1) % 3], directions[(depth + 2) % 3]);
  for (size_t i = 0; i < out.arms.size(); ++i)
    out.arms[i].dir = directions[i];
  vec2 lo{-ui_px(kModeHalfWidth), -ui_px(kModeHalfHeight)};
  vec2 hi = lo * -1.0f;
  auto include = [&](vec2 at, float radius) {
    const float r = ui_px(radius);
    lo = {std::min(lo.x, at.x - r), std::min(lo.y, at.y - r)};
    hi = {std::max(hi.x, at.x + r), std::max(hi.y, at.y + r)};
  };
  for (const arm& a : out.arms) {
    include(a.knob(), kKnobRadius + 1.0f);
    include(a.toggle(), kToggleHalf);
  }
  const float margin = ui_px(kMargin);
  if (hi.x - lo.x + margin * 2.0f > view.size.x || hi.y - lo.y + margin * 2.0f > view.size.y)
    return std::nullopt;
  out.origin = view.origin + vec2{margin - lo.x, view.size.y - margin - hi.y};
  for (arm& a : out.arms)
    a.base = out.origin;
  return out;
}

bool near_point(vec2 mouse, vec2 at, float radius) {
  return (mouse - at).length() <= ui_px(radius);
}

struct hit {
  grid_knob part = grid_knob::none;
  tile_axis axis = tile_axis::level;
};

hit hit_test(const editor_manager& em, const layout& l, vec2 mouse) {
  if (std::abs(mouse.x - l.origin.x) <= ui_px(kModeHalfWidth) && std::abs(mouse.y - l.origin.y) <= ui_px(kModeHalfHeight))
    return {grid_knob::mode, tile_axis::level};
  for (const axis_style& a : kAxes) {
    const arm& on = l.of(a.axis);
    if (near_point(mouse, on.knob(), kKnobRadius))
      return {grid_knob::slice, a.axis};
    if (near_point(mouse, on.toggle(), kToggleHalf + 1.0f))
      return {grid_knob::toggle, a.axis};
    const slice_range range = em.slice_range_of(a.axis);
    if (!range.on)
      continue;
    if (near_point(mouse, on.above(range), kHandleRadius))
      return {grid_knob::above, a.axis};
    if (near_point(mouse, on.below(range), kHandleRadius))
      return {grid_knob::below, a.axis};
  }
  return {};
}

void show_tooltip(const editor_manager& em, const hit& h) {
  const axis_style& a = style_of(h.axis);
  const slice_range range = em.slice_range_of(h.axis);
  switch (h.part) {
  case grid_knob::slice:
    ImGui::SetTooltip("%s %d: drag or scroll (PgUp/PgDn)", a.name, em.tile_slice(h.axis));
    break;
  case grid_knob::toggle:
    ImGui::SetTooltip("Slice along %s: %s (H)", a.letter, range.on ? "on" : "off");
    break;
  case grid_knob::above:
    ImGui::SetTooltip("%d more shown after %s %d: drag", range.above, a.name, em.tile_slice(h.axis));
    break;
  case grid_knob::below:
    ImGui::SetTooltip("%d more shown before %s %d: drag", range.below, a.name, em.tile_slice(h.axis));
    break;
  case grid_knob::mode:
    ImGui::SetTooltip(em.current_slice_mode() == slice_mode::hide ? "Outside the slices: hidden (click to fade)"
                                                                  : "Outside the slices: faded (click to hide)");
    break;
  case grid_knob::none:
    break;
  }
}

void toggle_slicing(editor_manager& em, tile_axis axis) {
  slice_range range = em.slice_range_of(axis);
  range.on = !range.on;
  em.set_slice_range(axis, range);
}

/// @brief The value the knob @p part of @p axis drags.
int32_t knob_value(const editor_manager& em, grid_knob part, tile_axis axis) {
  if (part == grid_knob::slice)
    return em.tile_slice(axis);
  const slice_range range = em.slice_range_of(axis);
  return part == grid_knob::above ? range.above : range.below;
}

void set_knob_value(editor_manager& em, grid_knob part, tile_axis axis, int32_t value) {
  const int32_t before = knob_value(em, part, axis);
  if (part == grid_knob::slice) {
    em.set_tile_slice(axis, value);
  } else {
    slice_range range = em.slice_range_of(axis);
    (part == grid_knob::above ? range.above : range.below) = value;
    em.set_slice_range(axis, range);
  }
  if (knob_value(em, part, axis) != before)
    em.notify_view_changed();
}

/// @brief `,`-like keys of the hovered view: PgUp/PgDn move its slice and H
///        slices along its axis.
void handle_keys(context& gs, const view_2d& view) {
  editor_manager& em = *gs.editor_manager;
  const ImGuiIO& io = ImGui::GetIO();
  if (io.WantTextInput || io.KeyCtrl || !ImGui::IsItemHovered())
    return;
  if (!gizmo_layout(em, view)) {
    // Without the gizmo only a map with levels shows which slice is meant.
    const auto target = selected_tilemap(gs);
    if (!target || !target->map->takes_structure(target->ts))
      return;
  }
  const tile_axis axis = slice_axis(view.pitch, view.heading);
  const int rise = (ImGui::IsKeyPressed(ImGuiKey_PageUp, false) ? 1 : 0) -
      (ImGui::IsKeyPressed(ImGuiKey_PageDown, false) ? 1 : 0);
  if (rise)
    set_knob_value(em, grid_knob::slice, axis, em.tile_slice(axis) + rise);
  if (ImGui::IsKeyPressed(ImGuiKey_H, false)) {
    toggle_slicing(em, axis);
    em.notify_view_changed();
  }
}

} // namespace

void handle_grid_gizmo(gizmo_drag_state& state, context& gs, const view_2d& view) {
  state.grid_hovered = false;
  if (!gs.editor_manager)
    return;
  editor_manager& em = *gs.editor_manager;
  // A stroke or an object drag keeps the pointer, wherever it goes.
  if (state.tile_stroke || state.handle != gizmo_handle::none)
    return;
  handle_keys(gs, view);
  const vec2 mouse = to_vec(ImGui::GetIO().MousePos);
  if (state.grid_part != grid_knob::none) {
    state.grid_hovered = true;
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      state.grid_part = grid_knob::none;
      return;
    }
    const float moved = (mouse - state.grid_press).dot(state.grid_dir) / ui_px(kTick);
    const int32_t steps = static_cast<int32_t>(std::lround(moved));
    // Dragging the lower handle away from the knob shows more.
    set_knob_value(em, state.grid_part, state.grid_axis,
        state.grid_start + (state.grid_part == grid_knob::below ? -steps : steps));
    return;
  }
  const auto l = gizmo_layout(em, view);
  if (!l || !ImGui::IsItemHovered())
    return;
  const hit h = hit_test(em, *l, mouse);
  if (h.part == grid_knob::none)
    return;
  state.grid_hovered = true;
  show_tooltip(em, h);
  const float wheel = ImGui::GetIO().MouseWheel;
  if (wheel != 0.0f && (h.part == grid_knob::slice || h.part == grid_knob::above || h.part == grid_knob::below))
    set_knob_value(em, h.part, h.axis, knob_value(em, h.part, h.axis) + (wheel > 0.0f ? 1 : -1));
  if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    return;
  if (h.part == grid_knob::toggle) {
    toggle_slicing(em, h.axis);
    em.notify_view_changed();
  } else if (h.part == grid_knob::mode) {
    em.set_slice_mode(em.current_slice_mode() == slice_mode::hide ? slice_mode::fade : slice_mode::hide);
    em.notify_view_changed();
  } else {
    state.grid_part = h.part;
    state.grid_axis = h.axis;
    state.grid_start = knob_value(em, h.part, h.axis);
    state.grid_press = mouse;
    state.grid_dir = l->of(h.axis).dir;
  }
}

void draw_grid_gizmo(const gizmo_drag_state& state, context& gs, const view_2d& view) {
  if (!gs.editor_manager)
    return;
  const editor_manager& em = *gs.editor_manager;
  const auto l = gizmo_layout(em, view);
  if (!l)
    return;
  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(to_im(view.origin), to_im(view.origin + view.size), true);
  constexpr ImU32 kDark = IM_COL32(20, 22, 28, 220);
  auto label = [&](vec2 at, const char* text, ImU32 color) {
    const ImVec2 extent = ImGui::CalcTextSize(text);
    dl->AddText(ImVec2(std::floor(at.x - extent.x * 0.5f), std::floor(at.y - extent.y * 0.5f)), color, text);
  };
  for (const axis_style& a : kAxes) {
    const slice_range range = em.slice_range_of(a.axis);
    const arm& on = l->of(a.axis);
    const vec2 side{-on.dir.y, on.dir.x};
    const ImU32 faint = (a.color & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 160);
    dl->AddLine(to_im(on.along(18.0f)), to_im(on.toggle()), kDark, ui_px(4.0f));
    dl->AddLine(to_im(on.along(18.0f)), to_im(on.toggle()), faint, ui_px(2.0f));
    // A ruler about the knob: one mark per slice dragged.
    for (int i = -3; i <= 3; ++i) {
      const vec2 at = on.along(kKnobAt + static_cast<float>(i) * kTick);
      dl->AddLine(to_im(at - side * ui_px(3.0f)), to_im(at + side * ui_px(3.0f)), faint, 1.0f);
    }
    if (range.on) {
      const vec2 lo = on.below(range), hi = on.above(range);
      dl->AddLine(to_im(lo), to_im(hi), (a.color & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 90), ui_px(12.0f));
      for (const vec2 at : {lo, hi}) {
        dl->AddLine(to_im(at - side * ui_px(8.0f)), to_im(at + side * ui_px(8.0f)), kDark, ui_px(6.0f));
        dl->AddLine(to_im(at - side * ui_px(7.0f)), to_im(at + side * ui_px(7.0f)), a.color, ui_px(3.0f));
      }
    }
    const vec2 knob = on.knob();
    const bool dragged = state.grid_part == grid_knob::slice && state.grid_axis == a.axis;
    dl->AddCircleFilled(to_im(knob), ui_px(kKnobRadius + 1.5f), dragged ? IM_COL32(255, 220, 60, 255) : kDark);
    dl->AddCircleFilled(to_im(knob), ui_px(kKnobRadius), a.color);
    char number[16];
    std::snprintf(number, sizeof(number), "%d", em.tile_slice(a.axis));
    label(knob, number, IM_COL32_WHITE);
    const vec2 toggle = on.toggle();
    const ImVec2 half(ui_px(kToggleHalf), ui_px(kToggleHalf));
    const ImVec2 min(toggle.x - half.x, toggle.y - half.y), max(toggle.x + half.x, toggle.y + half.y);
    dl->AddRectFilled(min, max, range.on ? a.color : kDark, ui_px(3.0f));
    dl->AddRect(min, max, a.color, ui_px(3.0f), 0, 1.5f);
    label(toggle, a.letter, IM_COL32_WHITE);
  }
  const bool hide = em.current_slice_mode() == slice_mode::hide;
  const ImVec2 min(l->origin.x - ui_px(kModeHalfWidth), l->origin.y - ui_px(kModeHalfHeight));
  const ImVec2 max(l->origin.x + ui_px(kModeHalfWidth), l->origin.y + ui_px(kModeHalfHeight));
  dl->AddRectFilled(min, max, kDark, ui_px(4.0f));
  dl->AddRect(min, max, IM_COL32(170, 180, 200, 200), ui_px(4.0f));
  label(l->origin, hide ? "Hide" : "Fade", IM_COL32_WHITE);
  dl->PopClipRect();
}

} // namespace bdg::genie::viewport

#endif // GENIE_PLAYER_ONLY

#endif // WISH_IMGUI_ENABLED
