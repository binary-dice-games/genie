// MIT License © 2026 Binary Dice Games
/// @file test_geometry_normal_gl.cpp
/// @brief Draws with the deferred geometry shaders on a real
///        `sdl3_gl_renderer` and reads the G-buffer's normal target back: a
///        mirrored tile's normal is mirrored with it
///        (spec/45_animated_tilemap/DESIGN.md section 3.3), and ground turned
///        by the view turns its normal (spec/53_view_directions). Skipped when no
///        OpenGL context can be created.
#include <gtest/gtest.h>

#include "src/render/geometry_batch.hpp"
#include "src/render/sdl3_gl_renderer.hpp"
#include "src/render/viewport_pipelines.hpp"

#include <memory>
#include <string>
#include <vector>

namespace genie = bdg::genie;

namespace {

constexpr int kSize = 8;

using vertex = genie::viewport::geometry_vertex;

/// The normal target's centre texel after a full-target quad whose normal map
/// is (200, 60), drawn with signs (@p sign_x, @p sign_y).
std::vector<uint8_t> drawn_normal(genie::sdl3_gl_renderer& r, float sign_x, float sign_y) {
  const ImTextureID albedo = r.create_solid_texture(255, 255, 255, 255);
  const ImTextureID normal = r.create_solid_texture(200, 60, 255, 255);
  const auto at = [&](float x, float y) {
    return vertex{x, y, 0.5f, 0.5f, 0, 1, 1, 1, 1, 0, 0, sign_x, sign_y, 1.0f};
  };
  const vertex quad[4] = {at(-1, -1), at(1, -1), at(1, 1), at(-1, 1)};
  genie::viewport::frame_builder frame;
  frame.begin(r.create_gpu_pipeline(genie::viewport::geometry_pipeline_desc()), albedo);
  frame.append_quad({albedo, normal}, quad);

  genie::gpu_pass_desc pass;
  pass.width = kSize;
  pass.height = kSize;
  pass.color_count = 3;
  const genie::gpu_target_group group = r.begin_gpu_pass(pass);
  genie::viewport::draw_geometry(r, frame.main);
  r.end_gpu_pass();
  std::vector<uint8_t> rgba;
  EXPECT_TRUE(r.read_gpu_target(group, 1, rgba));
  if (rgba.size() < kSize * kSize * 4)
    return {0, 0};
  const size_t centre = (kSize / 2 * kSize + kSize / 2) * 4;
  return {rgba[centre], rgba[centre + 1]};
}

} // namespace

TEST(GeometryNormalGlTest, MirroredSignsMirrorTheNormal) {
  auto renderer = std::make_unique<genie::sdl3_gl_renderer>("geometry normal test", 320, 240, 16);
  try {
    renderer->setup();
  } catch (const std::exception& e) {
    GTEST_SKIP() << "No usable OpenGL context in this environment: " << e.what();
  }
  renderer->begin_frame();
  const auto plain = drawn_normal(*renderer, 1.0f, 1.0f);
  const auto mirrored_x = drawn_normal(*renderer, -1.0f, 1.0f);
  const auto mirrored_y = drawn_normal(*renderer, 1.0f, -1.0f);
  // Magnitude 2 swaps x and y first: the east and west views.
  const auto east = drawn_normal(*renderer, 2.0f, -2.0f);
  const auto west = drawn_normal(*renderer, -2.0f, 2.0f);
  // Two more turn the result an eighth: the isometric views (spec/61).
  const auto isometric = drawn_normal(*renderer, 3.0f, 3.0f);
  const auto isometric_east = drawn_normal(*renderer, 4.0f, -4.0f);
  renderer->end_frame();
  renderer->teardown();

  EXPECT_NEAR(plain[0], 200, 1);
  EXPECT_NEAR(plain[1], 60, 1);
  EXPECT_NEAR(mirrored_x[0], 55, 1);
  EXPECT_NEAR(mirrored_x[1], 60, 1);
  EXPECT_NEAR(mirrored_y[0], 200, 1);
  EXPECT_NEAR(mirrored_y[1], 195, 1);
  EXPECT_NEAR(east[0], 60, 1);
  EXPECT_NEAR(east[1], 55, 1);
  EXPECT_NEAR(west[0], 195, 1);
  EXPECT_NEAR(west[1], 200, 1);
  // (0.284, -0.265) about the middle, turned 45 degrees: right becomes down-right.
  EXPECT_NEAR(isometric[0], 226, 1);
  EXPECT_NEAR(isometric[1], 131, 1);
  // The east view's (-0.265, -0.284), turned.
  EXPECT_NEAR(isometric_east[0], 131, 1);
  EXPECT_NEAR(isometric_east[1], 28, 1);
}
