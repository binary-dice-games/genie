// MIT License © 2026 Binary Dice Games
/**
 * @file persistent_target_tests.hpp
 * @brief Backend-agnostic checks of the post-processing renderer primitives
 *        (spec/34_post_processing/DESIGN.md section 5.5): persistent target
 *        groups, RGBA16F targets and per-binding sampler state. Included by
 *        each backend's test file, which supplies the pipelines.
 */
#pragma once

#include <gtest/gtest.h>

#include "src/render/deferred_renderer.hpp"

#include <cstdint>
#include <functional>
#include <vector>

namespace bdg::genie::test {

/// @brief The test pipelines, built by the backend's test file.
enum class test_pipeline { color, sample };

/// @brief Builds a test pipeline: `color` writes `TestUniforms.color`;
///        `sample` writes `texture(binding 0, v_uv + params.xy) * params.z`.
using test_pipeline_factory =
    std::function<gpu_pipeline_desc(test_pipeline kind, gpu_target_format format, std::vector<gpu_sampler_state>)>;

struct test_uniforms {
  float color[4];
  float params[4];
};

/// @brief One full-screen quad (clip position, uv; v = 0 at the top).
inline void draw_fullscreen(deferred_capable_renderer& r, gpu_pipeline_id pipeline,
    const std::vector<ImTextureID>& textures, const test_uniforms& u) {
  static const float kVerts[] = {
      -1.0f, -1.0f, 0.0f, 0.0f, 1.0f, -1.0f, 1.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, -1.0f, 1.0f, 0.0f, 1.0f};
  static const uint16_t kIndices[] = {0, 1, 2, 0, 2, 3};
  r.draw_gpu(pipeline, kVerts, 4, kIndices, 6, textures, &u, sizeof(u));
}

/// @brief Fills @p desc's target (a new pass) with @p rgba.
inline gpu_target_group fill_target(deferred_capable_renderer& r, const test_pipeline_factory& make,
    const gpu_pass_desc& desc, float red, float green, float blue, float alpha) {
  gpu_target_group group = r.begin_gpu_pass(desc);
  gpu_pipeline_id pipeline = r.create_gpu_pipeline(make(test_pipeline::color, desc.format, {}));
  draw_fullscreen(r, pipeline, {}, test_uniforms{{red, green, blue, alpha}, {0, 0, 1, 0}});
  r.end_gpu_pass();
  return group;
}

/// @brief Two ids with the same shape are distinct groups, and a group keeps
///        its contents until its next pass (across a frame boundary).
inline void check_persistent_targets(deferred_capable_renderer& r, const std::function<void()>& next_frame,
    const test_pipeline_factory& make) {
  gpu_pass_desc a{8, 8, 1};
  a.target_id = 1001;
  gpu_pass_desc b = a;
  b.target_id = 1002;
  gpu_target_group group_a = fill_target(r, make, a, 1, 0, 0, 1);
  gpu_target_group group_b = fill_target(r, make, b, 0, 1, 0, 1);
  EXPECT_NE(group_a, group_b);
  // A shape-keyed pass of the same shape is a third group.
  gpu_target_group shared = fill_target(r, make, gpu_pass_desc{8, 8, 1}, 0, 0, 1, 1);
  EXPECT_NE(shared, group_a);

  next_frame();
  std::vector<uint8_t> rgba;
  ASSERT_TRUE(r.read_gpu_target(group_a, 0, rgba));
  EXPECT_EQ(rgba[0], 255);
  EXPECT_EQ(rgba[1], 0);
  ASSERT_TRUE(r.read_gpu_target(group_b, 0, rgba));
  EXPECT_EQ(rgba[0], 0);
  EXPECT_EQ(rgba[1], 255);

  r.release_gpu_targets(1001);
  r.release_gpu_targets(1001); // unknown id: no-op
  // Re-creating the released id gives a working (cleared, refilled) group.
  gpu_target_group again = fill_target(r, make, a, 0, 0, 1, 1);
  ASSERT_TRUE(r.read_gpu_target(again, 0, rgba));
  EXPECT_EQ(rgba[2], 255);
}

/// @brief An RGBA16F target holds values above 1: write 2.0, sample it at a
///        quarter into an RGBA8 target, expect 0.5.
inline void check_hdr_target(deferred_capable_renderer& r, const test_pipeline_factory& make) {
  if (!r.supports_target_format(gpu_target_format::RGBA16F))
    GTEST_SKIP() << "RGBA16F targets unsupported";
  gpu_pass_desc hdr{4, 4, 1, gpu_target_format::RGBA16F, 2001};
  gpu_target_group hdr_group = fill_target(r, make, hdr, 2.0f, 4.0f, 0.0f, 1.0f);

  gpu_pass_desc ldr{4, 4, 1};
  ldr.target_id = 2002;
  gpu_target_group ldr_group = r.begin_gpu_pass(ldr);
  gpu_pipeline_id sample = r.create_gpu_pipeline(make(test_pipeline::sample, gpu_target_format::RGBA8, {}));
  draw_fullscreen(r, sample, {r.gpu_target_texture(hdr_group, 0)}, test_uniforms{{0, 0, 0, 0}, {0, 0, 0.25f, 0}});
  r.end_gpu_pass();

  std::vector<uint8_t> rgba;
  ASSERT_TRUE(r.read_gpu_target(ldr_group, 0, rgba));
  EXPECT_NEAR(rgba[0], 128, 2);
  EXPECT_NEAR(rgba[1], 255, 1);
  // Reading the float target back clamps to [0, 1].
  ASSERT_TRUE(r.read_gpu_target(hdr_group, 0, rgba));
  EXPECT_EQ(rgba[0], 255);

  r.force_rgba8_targets(true);
  EXPECT_FALSE(r.supports_target_format(gpu_target_format::RGBA16F));
  EXPECT_TRUE(r.supports_target_format(gpu_target_format::RGBA8));
  r.force_rgba8_targets(false);
}

/// @brief A `Repeat` sampler wraps uv 1.25 to 0.25; `Clamp` does not.
inline void check_sampler_wrap(deferred_capable_renderer& r, const test_pipeline_factory& make) {
  // Source: 4x1, left half red, right half green (two half-screen quads).
  gpu_pass_desc src{4, 1, 1};
  src.target_id = 3001;
  gpu_target_group src_group = r.begin_gpu_pass(src);
  gpu_pipeline_id color = r.create_gpu_pipeline(make(test_pipeline::color, gpu_target_format::RGBA8, {}));
  const float left[] = {-1, -1, 0, 0, 0, -1, 0, 0, 0, 1, 0, 0, -1, 1, 0, 0};
  const float right[] = {0, -1, 0, 0, 1, -1, 0, 0, 1, 1, 0, 0, 0, 1, 0, 0};
  const uint16_t idx[] = {0, 1, 2, 0, 2, 3};
  test_uniforms red{{1, 0, 0, 1}, {0, 0, 1, 0}};
  test_uniforms green{{0, 1, 0, 1}, {0, 0, 1, 0}};
  r.draw_gpu(color, left, 4, idx, 6, {}, &red, sizeof(red));
  r.draw_gpu(color, right, 4, idx, 6, {}, &green, sizeof(green));
  r.end_gpu_pass();
  ImTextureID src_tex = r.gpu_target_texture(src_group, 0);

  auto sample_at_offset = [&](texture_wrap wrap, uint64_t id) {
    gpu_pass_desc dst{1, 1, 1};
    dst.target_id = id;
    gpu_target_group dst_group = r.begin_gpu_pass(dst);
    gpu_pipeline_id sample = r.create_gpu_pipeline(
        make(test_pipeline::sample, gpu_target_format::RGBA8, {gpu_sampler_state{texture_filter::Nearest, wrap}}));
    // The single pixel's uv is 0.5; + 0.75 = 1.25.
    draw_fullscreen(r, sample, {src_tex}, test_uniforms{{0, 0, 0, 0}, {0.75f, 0, 1, 0}});
    r.end_gpu_pass();
    std::vector<uint8_t> rgba;
    EXPECT_TRUE(r.read_gpu_target(dst_group, 0, rgba));
    return rgba;
  };
  std::vector<uint8_t> repeat = sample_at_offset(texture_wrap::Repeat, 3002);
  ASSERT_EQ(repeat.size(), 4u);
  EXPECT_EQ(repeat[0], 255); // wrapped into the red half
  EXPECT_EQ(repeat[1], 0);
  std::vector<uint8_t> clamp = sample_at_offset(texture_wrap::Clamp, 3003);
  ASSERT_EQ(clamp.size(), 4u);
  EXPECT_EQ(clamp[0], 0); // clamped to the green edge
  EXPECT_EQ(clamp[1], 255);
}

} // namespace bdg::genie::test
