// MIT License © 2026 Binary Dice Games
/// @file test_tilemap_ao_gl.cpp
/// @brief Draws a tile and an ambient occlusion band with the deferred geometry
///        shaders on a real `sdl3_gl_renderer`: the band darkens the albedo
///        toward its edge and leaves the other targets and transparent texels
///        alone (spec/60_tilemap_ambient_occlusion/DESIGN.md section 3.5).
///        Also the haze of a layer (spec/25_camera_parallax/DESIGN.md 3.5).
///        Skipped when no OpenGL context can be created.
#include <gtest/gtest.h>

#include "src/render/geometry_batch.hpp"
#include "src/render/sdl3_gl_renderer.hpp"
#include "src/render/viewport_pipelines.hpp"
#include "src/scene/tilemap_ao.hpp"

#include <algorithm>
#include <array>
#include <memory>
#include <string>
#include <vector>

namespace genie = bdg::genie;

namespace {

constexpr int kSize = 32;

using vertex = genie::viewport::geometry_vertex;

using targets = std::vector<std::vector<uint8_t>>;

/// The three G-buffer targets after a full-target tile of @p albedo_alpha,
/// darkened along the edges of @p mask at strength 0.5 and radius 0.5.
targets draw(genie::sdl3_gl_renderer& r, uint8_t albedo_alpha, genie::ao_mask mask, const genie::color4& haze = {}) {
  const ImTextureID albedo = r.create_solid_texture(200, 100, 200, albedo_alpha);
  const ImTextureID normal = r.create_solid_texture(200, 60, 255, 255);
  genie::viewport::frame_builder frame;
  frame.begin(r.create_gpu_pipeline(genie::viewport::geometry_pipeline_desc()), albedo);
  frame.set_haze(haze);
  const auto quad = [&](const std::array<genie::vec2, 4>& at, const std::array<float, 4>& alpha, float tint) {
    vertex verts[4];
    for (size_t i = 0; i < 4; ++i)
      verts[i] = {at[i].x * 2 - 1, at[i].y * 2 - 1, at[i].x, at[i].y, 0, tint, tint, tint, alpha[i], 0, 0, 1, 1, 1};
    frame.append_quad({albedo, normal}, verts);
  };
  quad({{{0, 0}, {1, 0}, {1, 1}, {0, 1}}}, {1, 1, 1, 1}, 1.0f);
  std::array<genie::ao_band, 8> bands;
  const size_t count = genie::ao_bands(mask, 0.5f, 0.5f, bands);
  for (size_t b = 0; b < count; ++b)
    quad(bands[b].at, bands[b].occlusion, 0.0f);

  genie::gpu_pass_desc pass;
  pass.width = kSize;
  pass.height = kSize;
  pass.color_count = 3;
  const genie::gpu_target_group group = r.begin_gpu_pass(pass);
  genie::viewport::draw_geometry(r, frame.main);
  r.end_gpu_pass();
  targets out(3);
  for (int i = 0; i < 3; ++i) {
    EXPECT_TRUE(r.read_gpu_target(group, i, out[static_cast<size_t>(i)]));
    out[static_cast<size_t>(i)].resize(kSize * kSize * 4);
  }
  return out;
}

} // namespace

TEST(TilemapAoGlTest, BandsDarkenTheAlbedoOnly) {
  auto renderer = std::make_unique<genie::sdl3_gl_renderer>("tilemap ao test", 320, 240, 16);
  try {
    renderer->setup();
  } catch (const std::exception& e) {
    GTEST_SKIP() << "No usable OpenGL context in this environment: " << e.what();
  }
  renderer->begin_frame();
  const targets plain = draw(*renderer, 255, 0);
  const targets dark = draw(*renderer, 255, genie::kAoUp);
  const targets clear_plain = draw(*renderer, 0, 0);
  const targets clear_dark = draw(*renderer, 0, genie::kAoUp);
  renderer->end_frame();
  renderer->teardown();

  // Rows from the darkened edge: the loss falls from half to none at the middle.
  // Which end of the readback is the edge depends on the backend's origin.
  std::vector<int> red;
  for (int y = 0; y < kSize; ++y)
    red.push_back(dark[0][static_cast<size_t>((y * kSize + kSize / 2) * 4)]);
  if (red.front() > red.back())
    std::reverse(red.begin(), red.end());
  EXPECT_NEAR(red.front(), 100, 6);
  EXPECT_NEAR(red[kSize / 4], 150, 6);
  EXPECT_NEAR(red[kSize / 2 + 1], 200, 1);
  EXPECT_NEAR(red.back(), 200, 1);
  for (size_t i = 1; i < red.size(); ++i)
    EXPECT_GE(red[i], red[i - 1]);
  for (const size_t target : {1u, 2u})
    for (size_t i = 0; i < plain[target].size(); ++i)
      ASSERT_NEAR(dark[target][i], plain[target][i], 1) << target;
  for (size_t i = 3; i < plain[0].size(); i += 4)
    ASSERT_NEAR(dark[0][i], plain[0][i], 1);
  EXPECT_EQ(clear_dark, clear_plain);
}

TEST(LayerHazeGlTest, MixesTheAlbedoTowardsItsColorAndKeepsTheRest) {
  auto renderer = std::make_unique<genie::sdl3_gl_renderer>("layer haze test", 320, 240, 16);
  try {
    renderer->setup();
  } catch (const std::exception& e) {
    GTEST_SKIP() << "No usable OpenGL context in this environment: " << e.what();
  }
  renderer->begin_frame();
  const targets plain = draw(*renderer, 255, 0);
  const targets hazy = draw(*renderer, 255, 0, {0.0f, 1.0f, 200.0f / 255.0f, 0.5f});
  const targets clear_plain = draw(*renderer, 0, 0);
  const targets clear_hazy = draw(*renderer, 0, 0, {0.0f, 1.0f, 1.0f, 1.0f});
  renderer->end_frame();
  renderer->teardown();

  // (200, 100, 200) half way to (0, 255, 200), and still opaque.
  const size_t middle = (kSize / 2 * kSize + kSize / 2) * 4;
  EXPECT_NEAR(hazy[0][middle], 100, 2);
  EXPECT_NEAR(hazy[0][middle + 1], 178, 2);
  EXPECT_NEAR(hazy[0][middle + 2], 200, 2);
  EXPECT_EQ(hazy[0][middle + 3], plain[0][middle + 3]);
  EXPECT_EQ(hazy[1], plain[1]);
  EXPECT_EQ(hazy[2], plain[2]);
  EXPECT_EQ(clear_hazy, clear_plain) << "nothing where the image is empty";
}
