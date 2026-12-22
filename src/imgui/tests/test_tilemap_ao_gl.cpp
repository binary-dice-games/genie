// MIT License © 2026 Binary Dice Games
/// @file test_tilemap_ao_gl.cpp
/// @brief Draws a tile and an ambient occlusion band with the deferred geometry
///        shaders on a real `sdl3_gl_renderer`: the band darkens the albedo
///        toward its edge and leaves the other targets and transparent texels
///        alone (spec/60_tilemap_ambient_occlusion/DESIGN.md section 3.5).
///        Skipped when no OpenGL context can be created.
#include <gtest/gtest.h>

#include "src/render/gl_gbuffer_shaders.hpp"
#include "src/render/sdl3_gl_renderer.hpp"
#include "src/scene/tilemap_ao.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace genie = bdg::genie;

namespace {

constexpr int kSize = 32;

/// The geometry pass's vertex layout (genie_ui_renderer.cpp).
struct vertex {
  float x, y, u, v, emissive, r, g, b, a, height, upright, normal_x, normal_y, w;
};

using targets = std::vector<std::vector<uint8_t>>;

/// The three G-buffer targets after a full-target tile of @p albedo_alpha,
/// darkened along the edges of @p mask at strength 0.5 and radius 0.5.
targets draw(genie::sdl3_gl_renderer& r, uint8_t albedo_alpha, genie::ao_mask mask) {
  genie::gpu_pipeline_desc desc;
  desc.vertex_shader.glsl_desktop_source = std::string(genie::gl_gbuffer_shaders::kGeometryVertSrc);
  desc.fragment_shader.stage = genie::gpu_shader_desc::shader_stage::fragment;
  desc.fragment_shader.glsl_desktop_source = std::string(genie::gl_gbuffer_shaders::kGeometryFragSrc);
  desc.fragment_shader.sampler_count = 2;
  using format = genie::gpu_vertex_attr::format;
  desc.vertex_layout = {
      {format::float2, static_cast<uint32_t>(offsetof(vertex, x))},
      {format::float3, static_cast<uint32_t>(offsetof(vertex, u))},
      {format::float4, static_cast<uint32_t>(offsetof(vertex, r))},
      {format::float2, static_cast<uint32_t>(offsetof(vertex, height))},
      {format::float3, static_cast<uint32_t>(offsetof(vertex, normal_x))}, // + clip w
  };
  desc.vertex_stride = sizeof(vertex);
  desc.color_target_count = 3;
  desc.blend_enabled = true;

  std::vector<vertex> verts;
  std::vector<uint16_t> indices;
  const auto quad = [&](const std::array<genie::vec2, 4>& at, const std::array<float, 4>& alpha, float tint) {
    const auto base = static_cast<uint16_t>(verts.size());
    for (size_t i = 0; i < 4; ++i)
      verts.push_back({at[i].x * 2 - 1, at[i].y * 2 - 1, at[i].x, at[i].y, 0, tint, tint, tint, alpha[i], 0, 0, 1, 1, 1});
    for (const uint16_t i : {0, 1, 2, 0, 2, 3})
      indices.push_back(static_cast<uint16_t>(base + i));
  };
  quad({{{0, 0}, {1, 0}, {1, 1}, {0, 1}}}, {1, 1, 1, 1}, 1.0f);
  std::array<genie::ao_band, 8> bands;
  const size_t count = genie::ao_bands(mask, 0.5f, 0.5f, bands);
  for (size_t b = 0; b < count; ++b)
    quad(bands[b].at, bands[b].occlusion, 0.0f);

  const ImTextureID albedo = r.create_solid_texture(200, 100, 200, albedo_alpha);
  const ImTextureID normal = r.create_solid_texture(200, 60, 255, 255);
  genie::gpu_pass_desc pass;
  pass.width = kSize;
  pass.height = kSize;
  pass.color_count = 3;
  const genie::gpu_target_group group = r.begin_gpu_pass(pass);
  r.draw_gpu(r.create_gpu_pipeline(desc), verts.data(), static_cast<int>(verts.size()), indices.data(),
      static_cast<int>(indices.size()), {albedo, normal});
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
