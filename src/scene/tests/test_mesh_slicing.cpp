// MIT License © 2026 Binary Dice Games
//
// Nine-slice, tiled and fill pieces of SpriteComponent
// (spec/44_game_ui/DESIGN.md sections 9.1, 9.2).
#include <gtest/gtest.h>

#include "src/scene/layer.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/mesh_slicing.hpp"
#include "src/scene/object.hpp"
#include "src/server/genie_registry.hpp"

#include <cmath>

using namespace bdg::genie;
using namespace bdg::bison;

namespace {

/// A 100 x 50 mesh with its top-left at the origin over a 30 x 30 image
/// with 10-pixel borders.
mesh_slice_params sliced_params() {
  mesh_slice_params m;
  m.mode = mesh_draw_mode::sliced;
  m.width = 100.0f;
  m.height = 50.0f;
  m.pivot = {0.0f, 0.0f};
  m.border = {10.0f, 10.0f, 10.0f, 10.0f};
  m.image_size = {30.0f, 30.0f};
  return m;
}

float area(const std::vector<mesh_piece>& pieces) {
  float a = 0.0f;
  for (const auto& q : pieces) {
    // Shoelace over the four corners (triangles repeat a corner).
    float s = 0.0f;
    for (size_t i = 0; i < 4; ++i) {
      const vec2 p = q.p[i];
      const vec2 n = q.p[(i + 1) % 4];
      s += p.x * n.y - n.x * p.y;
    }
    a += std::abs(s) * 0.5f;
  }
  return a;
}

} // namespace

TEST(MeshSlicing, SimpleIsTheGrid) {
  mesh_slice_params m;
  m.width = 40.0f;
  m.height = 20.0f;
  m.grid_cols = 2;
  const auto pieces = build_mesh_pieces(m);
  ASSERT_EQ(pieces.size(), 2u);
  EXPECT_FLOAT_EQ(pieces[0].p[0].x, -20.0f);
  EXPECT_FLOAT_EQ(pieces[0].uv[1].x, 0.5f);
  EXPECT_FLOAT_EQ(pieces[1].uv[1].x, 1.0f);
}

TEST(MeshSlicing, SlicedHasNineCellsWithNativeCorners) {
  const auto pieces = build_mesh_pieces(sliced_params());
  ASSERT_EQ(pieces.size(), 9u);
  // Top-left corner: 10 x 10 units over the image's first third.
  EXPECT_FLOAT_EQ(pieces[0].p[2].x, 10.0f);
  EXPECT_FLOAT_EQ(pieces[0].p[2].y, 10.0f);
  EXPECT_NEAR(pieces[0].uv[2].x, 1.0f / 3.0f, 1e-5f);
  EXPECT_NEAR(area(pieces), 100.0f * 50.0f, 1e-2f);
}

TEST(MeshSlicing, BorderScaleAndZeroBorders) {
  auto m = sliced_params();
  m.border_scale = 2.0f;
  auto pieces = build_mesh_pieces(m);
  EXPECT_FLOAT_EQ(pieces[0].p[2].x, 20.0f);
  m.border = {10.0f, 0.0f, 10.0f, 0.0f}; // only left/right: three columns
  pieces = build_mesh_pieces(m);
  EXPECT_EQ(pieces.size(), 3u);
}

TEST(MeshSlicing, CornersShrinkWhenTheMeshIsSmallerThanTwoBorders) {
  auto m = sliced_params();
  m.width = 10.0f; // two 10-unit borders do not fit
  const auto pieces = build_mesh_pieces(m);
  for (const auto& q : pieces) {
    EXPECT_GE(q.bounds().min.x, -1e-4f);
    EXPECT_LE(q.bounds().max.x, 10.0f + 1e-4f);
  }
  EXPECT_NEAR(area(pieces), 10.0f * 50.0f, 1e-2f);
}

TEST(MeshSlicing, HiddenCenterMakesAFrame) {
  auto m = sliced_params();
  m.center = slice_span::hidden;
  const auto pieces = build_mesh_pieces(m);
  EXPECT_EQ(pieces.size(), 8u);
  EXPECT_NEAR(area(pieces), 100.0f * 50.0f - 80.0f * 30.0f, 1e-2f);
}

TEST(MeshSlicing, TiledRepeatsAndCropsTheLastTile) {
  mesh_slice_params m;
  m.mode = mesh_draw_mode::tiled;
  m.width = 25.0f;
  m.height = 10.0f;
  m.pivot = {0.0f, 0.0f};
  m.image_size = {10.0f, 10.0f};
  const auto pieces = build_mesh_pieces(m);
  ASSERT_EQ(pieces.size(), 3u);
  EXPECT_FLOAT_EQ(pieces[2].p[1].x, 25.0f);
  EXPECT_NEAR(pieces[2].uv[1].x, 0.5f, 1e-5f); // half a tile
}

TEST(MeshSlicing, TooManyTilesStretch) {
  mesh_slice_params m;
  m.mode = mesh_draw_mode::tiled;
  m.width = 100000.0f;
  m.height = 100000.0f;
  m.image_size = {1.0f, 1.0f};
  EXPECT_EQ(build_mesh_pieces(m).size(), 1u);
}

TEST(MeshSlicing, UnknownImageDrawsAsSimple) {
  auto m = sliced_params();
  m.image_size = {0.0f, 0.0f};
  EXPECT_EQ(build_mesh_pieces(m).size(), 1u);
}

TEST(MeshSlicing, HorizontalAndVerticalFillCrop) {
  mesh_slice_params m;
  m.width = 100.0f;
  m.height = 10.0f;
  m.pivot = {0.0f, 0.0f};
  m.fill = fill_method::horizontal;
  m.amount = 0.25f;
  auto pieces = build_mesh_pieces(m);
  ASSERT_EQ(pieces.size(), 1u);
  EXPECT_FLOAT_EQ(pieces[0].p[1].x, 25.0f);
  EXPECT_FLOAT_EQ(pieces[0].uv[1].x, 0.25f);
  m.origin = fill_origin::right;
  pieces = build_mesh_pieces(m);
  EXPECT_FLOAT_EQ(pieces[0].p[0].x, 75.0f);
  EXPECT_FLOAT_EQ(pieces[0].uv[0].x, 0.75f);
  m.fill = fill_method::vertical;
  m.origin = fill_origin::bottom;
  m.amount = 0.5f;
  pieces = build_mesh_pieces(m);
  EXPECT_FLOAT_EQ(pieces[0].p[0].y, 5.0f);
  // A sliced fill crops every piece.
  auto s = sliced_params();
  s.fill = fill_method::horizontal;
  s.amount = 0.05f; // 5 of 100: inside the left border column
  EXPECT_EQ(build_mesh_pieces(s).size(), 3u);
  s.amount = 0.0f;
  EXPECT_TRUE(build_mesh_pieces(s).empty());
}

TEST(MeshSlicing, RadialFillCoversItsShare) {
  mesh_slice_params m;
  m.width = 10.0f;
  m.height = 10.0f;
  for (auto method : {fill_method::radial360, fill_method::radial180, fill_method::radial90}) {
    m.fill = method;
    m.origin = method == fill_method::radial90 ? fill_origin::bottom_left : fill_origin::bottom;
    for (float amount : {0.25f, 0.5f, 0.9f}) {
      m.amount = amount;
      for (bool cw : {true, false}) {
        m.clockwise = cw;
        // The swept share of a square from its centre (360), an edge
        // midpoint (180) or a corner (90) is not linear in the angle, but
        // half the sweep is always half the square by symmetry.
        const float a = area(build_mesh_pieces(m));
        if (amount == 0.5f)
          EXPECT_NEAR(a, 50.0f, 1e-3f);
        EXPECT_GT(a, 0.0f);
        EXPECT_LT(a, 100.0f);
      }
    }
  }
  m.amount = 1.0f;
  EXPECT_NEAR(area(build_mesh_pieces(m)), 100.0f, 1e-3f);
}

TEST(MeshSlicing, RadialQuarterFromTheTopIsTheTopRightQuadrant) {
  mesh_slice_params m;
  m.width = 10.0f;
  m.height = 10.0f;
  m.fill = fill_method::radial360;
  m.origin = fill_origin::top;
  m.amount = 0.25f;
  const auto pieces = build_mesh_pieces(m);
  rect b = pieces.front().bounds();
  for (const auto& q : pieces) {
    const rect r = q.bounds();
    b.min.x = std::min(b.min.x, r.min.x);
    b.min.y = std::min(b.min.y, r.min.y);
    b.max.x = std::max(b.max.x, r.max.x);
    b.max.y = std::max(b.max.y, r.max.y);
  }
  EXPECT_NEAR(b.min.x, 0.0f, 1e-4f);
  EXPECT_NEAR(b.max.x, 5.0f, 1e-4f);
  EXPECT_NEAR(b.min.y, -5.0f, 1e-4f);
  EXPECT_NEAR(b.max.y, 0.0f, 1e-4f);
}

TEST(MeshSlicing, SpriteComponentCellsFollowTheDrawMode) {
  register_engine_classes();
  auto lyr = dynamic::instantiate<layer>("genie"_key, "Layer"_key);
  auto obj = object::create("Panel");
  auto mesh = dynamic::instantiate<sprite_component>("genie"_key, "SpriteComponent"_key);
  (*mesh)["width"_key] = 100.0f;
  (*mesh)["height"_key] = 50.0f;
  obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
  lyr->add_object("Panel"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  EXPECT_EQ(mesh->cell_count(), 1);
  EXPECT_FALSE(mesh->uses_pieces());
  lyr->rebuild_quad_tree(); // indexed before the draw mode changes
  EXPECT_EQ(lyr->query(rect{{-1000.0f, -1000.0f}, {1000.0f, 1000.0f}}).size(), 1u);

  (*mesh)["draw_mode"_key] = "Sliced"_key;
  mesh->set_image_metrics({30.0f, 30.0f}, {10.0f, 10.0f, 10.0f, 10.0f});
  mesh->refresh_pieces();
  ASSERT_TRUE(mesh->uses_pieces());
  EXPECT_EQ(mesh->cell_count(), 9);
  // refresh_pieces() re-indexed the object: one entry per piece.
  EXPECT_EQ(lyr->query(rect{{-1000.0f, -1000.0f}, {1000.0f, 1000.0f}}).size(), 9u);
  // A component border overrides the atlas one.
  (*mesh)["border"_key] = std::vector<float>{5.0f, 0.0f, 5.0f, 0.0f};
  mesh->refresh_pieces();
  EXPECT_EQ(mesh->cell_count(), 3);
  EXPECT_EQ(lyr->query(rect{{-1000.0f, -1000.0f}, {1000.0f, 1000.0f}}).size(), 3u);
  // A stale index past the pieces is harmless.
  EXPECT_FLOAT_EQ(mesh->local_cell_rect(8).max.x - mesh->local_cell_rect(8).min.x, 0.0f);
}
