// MIT License © 2026 Binary Dice Games
/// @file test_cull_volume_gizmo.cpp
/// @brief The cull volume gizmo's geometry in every view.
#include <gtest/gtest.h>

#include "src/imgui/cull_volume_gizmo.hpp"

#include <cmath>

namespace genie = bdg::genie;
using genie::box_face;
using genie::vec2;
using genie::vec3;
using genie::view_heading;
using genie::view_pitch;

namespace {

const genie::cull_box kBox{{0.0f, 0.0f, 0.0f}, {64.0f, 96.0f, 48.0f}};

genie::view_2d view_of(view_pitch pitch, view_heading direction = view_heading::north) {
  genie::view_2d v{{32.0f, 48.0f}, 2.0f, {400.0f, 400.0f}, {0.0f, 0.0f}};
  v.pitch = pitch;
  v.heading = genie::heading_for(direction, pitch);
  return v;
}

float bound(const genie::cull_box& b, box_face f) {
  const vec3 c = genie::box_face_centre(b, f);
  return f == box_face::min_x || f == box_face::max_x ? c.x : f == box_face::min_y || f == box_face::max_y ? c.y : c.z;
}

} // namespace

TEST(CullVolumeGizmo, ADraggedFaceFollowsTheMouseAndTheOppositeOneStays) {
  for (const view_pitch pitch : {view_pitch::top, view_pitch::isometric, view_pitch::side}) {
    for (const view_heading direction : {view_heading::north, view_heading::east, view_heading::south}) {
      const genie::view_2d view = view_of(pitch, direction);
      int handles = 0;
      for (const box_face face : genie::kBoxFaces) {
        const auto travel = genie::box_face_travel(view, kBox, face);
        if (!travel)
          continue;
        ++handles;
        const float amount = genie::box_drag_amount(*travel, *travel * 10.0f);
        EXPECT_NEAR(amount, 10.0f, 1e-3f);
        const genie::cull_box now = genie::drag_box_face(kBox, face, amount);
        EXPECT_NEAR(bound(now, face), bound(kBox, face) + 10.0f, 1e-3f);
        for (const box_face other : genie::kBoxFaces)
          if (other != face)
            EXPECT_EQ(bound(now, other), bound(kBox, other));
        // The handle is under the mouse again.
        const vec2 was = genie::box_point_on_screen(view, genie::box_face_centre(kBox, face));
        const vec2 is = genie::box_point_on_screen(view, genie::box_face_centre(now, face));
        EXPECT_NEAR(is.x - was.x, travel->x * 10.0f, 0.01f);
        EXPECT_NEAR(is.y - was.y, travel->y * 10.0f, 0.01f);
      }
      // From the side, depth does not show.
      EXPECT_EQ(handles, pitch == view_pitch::side ? 4 : 6);
    }
  }
}

TEST(CullVolumeGizmo, HeightIsScreenUp) {
  for (const view_pitch pitch : {view_pitch::top, view_pitch::isometric, view_pitch::side}) {
    const auto travel = genie::box_face_travel(view_of(pitch), kBox, box_face::max_z);
    ASSERT_TRUE(travel);
    EXPECT_NEAR(travel->x, 0.0f, 1e-3f);
    EXPECT_NEAR(travel->y, -2.0f, 1e-3f);
  }
}

TEST(CullVolumeGizmo, SnapsToCellsAndHeightsToQuarters) {
  EXPECT_FLOAT_EQ(genie::drag_box_face(kBox, box_face::max_x, 20.0f, 32.0f).max.x, 96.0f);
  EXPECT_FLOAT_EQ(genie::drag_box_face(kBox, box_face::min_y, -10.0f, 32.0f).min.y, 0.0f);
  EXPECT_FLOAT_EQ(genie::drag_box_face(kBox, box_face::min_z, 7.0f, 32.0f).min.z, 8.0f);
  EXPECT_FLOAT_EQ(genie::drag_box_face(kBox, box_face::max_z, -3.0f, 32.0f).max.z, 48.0f);
}

TEST(CullVolumeGizmo, ABoxNeverTurnsInsideOut) {
  EXPECT_FLOAT_EQ(genie::drag_box_face(kBox, box_face::max_x, -500.0f).max.x, 1.0f);
  EXPECT_FLOAT_EQ(genie::drag_box_face(kBox, box_face::min_x, 500.0f).min.x, 63.0f);
  EXPECT_FLOAT_EQ(genie::drag_box_face(kBox, box_face::max_y, -500.0f, 32.0f).max.y, 32.0f);
  EXPECT_FLOAT_EQ(genie::drag_box_face(kBox, box_face::min_z, 500.0f, 32.0f).min.z, 40.0f);
}

TEST(CullVolumeGizmo, EdgesJoinTheCornersOnce) {
  const auto edges = genie::box_edges_on_screen(view_of(view_pitch::top), kBox);
  float across = 0.0f, along = 0.0f;
  for (const auto& [a, b] : edges) {
    EXPECT_TRUE(a.x == b.x || a.y == b.y);
    across += std::abs(a.x - b.x);
    along += std::abs(a.y - b.y);
  }
  EXPECT_FLOAT_EQ(across, 4.0f * 64.0f * 2.0f);
  EXPECT_FLOAT_EQ(along, 4.0f * (96.0f + 48.0f) * 2.0f);
}
