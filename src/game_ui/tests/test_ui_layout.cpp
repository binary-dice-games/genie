// MIT License © 2026 Binary Dice Games
//
// Anchored rects, canvas scaling and layouts (spec/44_game_ui/DESIGN.md
// sections 5.1-5.3).
#include <gtest/gtest.h>

#include "src/game_ui/ui_layout.hpp"

#include <cmath>

using namespace bdg::genie;
using namespace bdg::genie::ui;

namespace {

void expect_rect(const rect& r, float x0, float y0, float x1, float y1) {
  EXPECT_NEAR(r.min.x, x0, 1e-4f);
  EXPECT_NEAR(r.min.y, y0, 1e-4f);
  EXPECT_NEAR(r.max.x, x1, 1e-4f);
  EXPECT_NEAR(r.max.y, y1, 1e-4f);
}

const rect kParent{{0.0f, 0.0f}, {200.0f, 100.0f}};

} // namespace

// ── Anchors ─────────────────────────────────────────────────────────────────

TEST(UiAnchors, PointAnchorsKeepTheOffsetSize) {
  rect_spec s; // centre, 100 x 30
  expect_rect(anchored_rect(kParent, s), 50.0f, 35.0f, 150.0f, 65.0f);
  s.anchor_min = s.anchor_max = {1.0f, 0.0f}; // top-right corner
  s.offset_min = {-40.0f, 10.0f};
  s.offset_max = {-10.0f, 30.0f};
  expect_rect(anchored_rect(kParent, s), 160.0f, 10.0f, 190.0f, 30.0f);
}

TEST(UiAnchors, SplitAnchorsStretchWithTheParent) {
  rect_spec s;
  s.anchor_min = {0.0f, 0.0f};
  s.anchor_max = {1.0f, 1.0f};
  s.offset_min = {10.0f, 5.0f};
  s.offset_max = {-10.0f, -5.0f};
  expect_rect(anchored_rect(kParent, s), 10.0f, 5.0f, 190.0f, 95.0f);
  expect_rect(anchored_rect(rect{{0, 0}, {400, 100}}, s), 10.0f, 5.0f, 390.0f, 95.0f);
}

TEST(UiAnchors, NegativeExtentCollapsesAtThePivot) {
  rect_spec s;
  s.anchor_min = {0.0f, 0.0f};
  s.anchor_max = {1.0f, 1.0f};
  s.offset_min = {150.0f, 0.0f};
  s.offset_max = {-150.0f, 0.0f}; // 200 - 300 < 0
  const rect r = anchored_rect(kParent, s);
  EXPECT_NEAR(r.max.x - r.min.x, 0.0f, 1e-4f);
}

TEST(UiAnchors, ResizeAboutPivotKeepsThePivotPoint) {
  const rect r{{0.0f, 0.0f}, {100.0f, 20.0f}};
  expect_rect(resize_about_pivot(r, 0, 60.0f, {0.5f, 0.5f}), 20.0f, 0.0f, 80.0f, 20.0f);
  expect_rect(resize_about_pivot(r, 0, 60.0f, {0.0f, 0.5f}), 0.0f, 0.0f, 60.0f, 20.0f);
  expect_rect(resize_about_pivot(r, 1, 40.0f, {0.5f, 1.0f}), 0.0f, -20.0f, 100.0f, 20.0f);
}

// ── Canvas scale ────────────────────────────────────────────────────────────

TEST(UiCanvasScale, ReferenceResolutionAcrossAspectRatios) {
  const vec2 ref{1920.0f, 1080.0f};
  const float zoom = 2.0f; // pixels per layer unit
  auto scale_for = [&](vec2 px, float match) {
    return canvas_scale(scale_mode::reference_resolution, px / zoom, ref, match, 1.0f, zoom);
  };
  // 16:9 at the reference size: one reference unit is one pixel.
  EXPECT_NEAR(scale_for({1920, 1080}, 0.5f) * zoom, 1.0f, 1e-5f);
  // Half the size: half a pixel per unit, whatever the match.
  EXPECT_NEAR(scale_for({960, 540}, 0.0f) * zoom, 0.5f, 1e-5f);
  EXPECT_NEAR(scale_for({960, 540}, 1.0f) * zoom, 0.5f, 1e-5f);
  // 21:9 matched on height keeps the height; on width, the width.
  EXPECT_NEAR(scale_for({2520, 1080}, 1.0f) * zoom, 1.0f, 1e-5f);
  EXPECT_NEAR(scale_for({2520, 1080}, 0.0f) * zoom, 2520.0f / 1920.0f, 1e-5f);
  // 4:3 matched half-way: the geometric mean of both ratios.
  EXPECT_NEAR(scale_for({1440, 1080}, 0.5f) * zoom, std::sqrt(1440.0f / 1920.0f), 1e-5f);
  // 9:16 portrait matched on width fits the reference width.
  const float portrait = scale_for({1080, 1920}, 0.0f) * zoom;
  EXPECT_NEAR(1920.0f * portrait, 1080.0f, 1e-2f);
}

TEST(UiCanvasScale, ConstantModes) {
  EXPECT_FLOAT_EQ(canvas_scale(scale_mode::constant_layer_units, {100, 100}, {1920, 1080}, 0.5f, 2.0f, 4.0f), 2.0f);
  EXPECT_FLOAT_EQ(canvas_scale(scale_mode::constant_pixels, {100, 100}, {1920, 1080}, 0.5f, 1.0f, 4.0f), 0.25f);
}

// ── Layouts ─────────────────────────────────────────────────────────────────

TEST(UiLayouts, VerticalStacksWithPaddingAndSpacing) {
  layout_spec s;
  s.kind = layout_kind::vertical;
  s.padding = {10.0f, 10.0f, 10.0f, 10.0f};
  s.spacing = {0.0f, 5.0f};
  s.control_width = true;
  s.expand_width = true;
  s.control_height = true;
  std::vector<layout_item> items(3);
  for (auto& it : items)
    it.preferred = {50.0f, 20.0f};
  const auto rects = arrange(s, rect{{0, 0}, {200, 200}}, items);
  ASSERT_EQ(rects.size(), 3u);
  expect_rect(rects[0], 10.0f, 10.0f, 190.0f, 30.0f);
  expect_rect(rects[1], 10.0f, 35.0f, 190.0f, 55.0f);
  expect_rect(rects[2], 10.0f, 60.0f, 190.0f, 80.0f);
  const vec2 pref = preferred_size(s, items);
  EXPECT_FLOAT_EQ(pref.x, 70.0f);
  EXPECT_FLOAT_EQ(pref.y, 90.0f);
}

TEST(UiLayouts, HorizontalExpandSharesByFlexibleWeight) {
  layout_spec s;
  s.kind = layout_kind::horizontal;
  s.control_width = true;
  s.expand_width = true;
  std::vector<layout_item> items(2);
  items[0].preferred = {10.0f, 10.0f};
  items[0].flexible = {1.0f, 0.0f};
  items[1].preferred = {10.0f, 10.0f};
  items[1].flexible = {3.0f, 0.0f};
  items[0].own = items[1].own = {10.0f, 10.0f};
  const auto rects = arrange(s, rect{{0, 0}, {100, 10}}, items);
  EXPECT_NEAR(rects[0].max.x - rects[0].min.x, 30.0f, 1e-4f);
  EXPECT_NEAR(rects[1].max.x - rects[1].min.x, 70.0f, 1e-4f);
}

TEST(UiLayouts, ReverseAndAlignment) {
  layout_spec s;
  s.kind = layout_kind::horizontal;
  s.control_width = true;
  s.reverse = true;
  s.align = {1.0f, 0.0f};
  std::vector<layout_item> items(2);
  items[0].preferred = items[0].own = {20.0f, 10.0f};
  items[1].preferred = items[1].own = {30.0f, 10.0f};
  const auto rects = arrange(s, rect{{0, 0}, {100, 10}}, items);
  // Right-aligned, last child first: [50,80) holds item 1, [80,100) item 0.
  expect_rect(rects[1], 50.0f, 0.0f, 80.0f, 10.0f);
  expect_rect(rects[0], 80.0f, 0.0f, 100.0f, 10.0f);
}

TEST(UiLayouts, GridFlexibleColumnsFitTheWidth) {
  layout_spec s;
  s.kind = layout_kind::grid;
  s.cell = {30.0f, 20.0f};
  s.spacing = {10.0f, 5.0f};
  std::vector<layout_item> items(5);
  const auto rects = arrange(s, rect{{0, 0}, {110, 100}}, items); // 3 columns
  expect_rect(rects[2], 80.0f, 0.0f, 110.0f, 20.0f);
  expect_rect(rects[3], 0.0f, 25.0f, 30.0f, 45.0f);
  s.constraint = grid_constraint::fixed_columns;
  s.count = 2;
  const vec2 pref = preferred_size(s, items); // 2 x 3
  EXPECT_FLOAT_EQ(pref.x, 70.0f);
  EXPECT_FLOAT_EQ(pref.y, 70.0f);
}
