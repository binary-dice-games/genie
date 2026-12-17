// MIT License © 2026 Binary Dice Games
/// @file test_sprite_pivot_editor.cpp
/// @brief The shape edits of the sprite preview's collider and light
///        occluder handles (spec/50_light_occlusion/DESIGN.md section 3.2.1).
#include <gtest/gtest.h>

#include "src/imgui/sprite_pivot_editor.hpp"

namespace genie = bdg::genie;
using kind = genie::sprite_handle::kind;

namespace {

genie::atlas_collider box(float x0, float y0, float x1, float y1) {
  genie::atlas_collider c;
  c.box = {{x0, y0}, {x1, y1}};
  return c;
}

genie::atlas_collider circle(float cx, float cy, float r) {
  genie::atlas_collider c;
  c.shape = genie::atlas_collider::kind::Circle;
  c.centre = {cx, cy};
  c.radius = r;
  return c;
}

} // namespace

TEST(SpritePivotEditorShapes, DraggingABoxCornerKeepsItNormalised) {
  const auto moved = genie::dragged_sprite_shape(box(0, 8, 16, 16), kind::occluder_min, {4, 10});
  ASSERT_TRUE(moved);
  EXPECT_FLOAT_EQ(moved->box.min.x, 4.0f);
  EXPECT_FLOAT_EQ(moved->box.min.y, 10.0f);
  EXPECT_FLOAT_EQ(moved->box.max.x, 16.0f);
  // Dragging a corner past the opposite one flips the box instead of inverting it.
  const auto flipped = genie::dragged_sprite_shape(box(0, 8, 16, 16), kind::box_max, {-4, 2});
  ASSERT_TRUE(flipped);
  EXPECT_FLOAT_EQ(flipped->box.min.x, -4.0f);
  EXPECT_FLOAT_EQ(flipped->box.max.x, 0.0f);
  EXPECT_FLOAT_EQ(flipped->box.min.y, 2.0f);
  EXPECT_FLOAT_EQ(flipped->box.max.y, 8.0f);
}

TEST(SpritePivotEditorShapes, ACollapsedBoxOrCircleIsRefused) {
  EXPECT_FALSE(genie::dragged_sprite_shape(box(0, 0, 16, 16), kind::occluder_max, {0, 16}));
  EXPECT_FALSE(genie::dragged_sprite_shape(circle(8, 8, 4), kind::occluder_radius, {8, 8}));
}

TEST(SpritePivotEditorShapes, CircleCentreMovesAndRimSetsTheRadius) {
  const auto moved = genie::dragged_sprite_shape(circle(8, 8, 4), kind::occluder_centre, {10, 12});
  ASSERT_TRUE(moved);
  EXPECT_FLOAT_EQ(moved->centre.x, 10.0f);
  EXPECT_FLOAT_EQ(moved->radius, 4.0f);
  const auto grown = genie::dragged_sprite_shape(circle(8, 8, 4), kind::circle_radius, {8, 16});
  ASSERT_TRUE(grown);
  EXPECT_FLOAT_EQ(grown->radius, 8.0f);
}
