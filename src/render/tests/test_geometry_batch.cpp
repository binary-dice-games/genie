// MIT License © 2026 Binary Dice Games
/**
 * @file test_geometry_batch.cpp
 * @brief frame_builder's batching rules (spec/28_unified_deferred_rendering/
 *        DESIGN.md section 3.1): consecutive quads whose textures fit one table
 *        share a run, nothing is reordered, an unchanged frame allocates
 *        nothing, and packing a vertex keeps what the shaders read.
 */
#include <gtest/gtest.h>

#include "src/imgui/tests/mock_deferred_renderer.hpp"
#include "src/render/geometry_batch.hpp"
#include "src/render/viewport_pipelines.hpp"

#include <array>

#if defined(GENIE_SDL3_GPU_ENABLED) || defined(GENIE_SDL3_GL_ENABLED)

namespace bdg::genie::viewport {
namespace {

gpu_pipeline_id pipeline(uintptr_t id) {
  return reinterpret_cast<gpu_pipeline_id>(id);
}

ImTextureID texture(uint64_t id) {
  return (ImTextureID)id;
}

struct quad {
  geometry_vertex v[4];
};

/// A small quad whose vertices carry @p tag in `x`.
quad tagged(float tag) {
  quad q;
  for (geometry_vertex& v : q.v)
    v = {tag, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f};
  return q;
}

class FrameBuilderTest : public ::testing::Test {
 protected:
  FrameBuilderTest() {
    start();
  }

  void start(int slots = kTextureSlots) {
    frame.begin(pipeline(1), texture(9), slots);
  }

  void add(const quad_material& material, float tag = 0.0f) {
    frame.append_quad(material, tagged(tag).v);
  }

  /// What quad @p quad of the main list says about its textures.
  vertex_material material_of(size_t quad) const {
    vertex_material out;
    unpack_vertex(frame.main.vertices[quad * 4], &out);
    return out;
  }

  frame_builder frame;
  const quad_material brick{texture(10), texture(11)};
};

// ── Joining and breaking ────────────────────────────────────────────────────

TEST_F(FrameBuilderTest, SameStateSharesARun) {
  add(brick, 1.0f);
  add(brick, 2.0f);
  ASSERT_EQ(frame.main.runs.size(), 1u);
  const geometry_run& run = frame.main.runs[0];
  EXPECT_EQ(run.pipeline, pipeline(1));
  EXPECT_EQ(run.quad_count, 2u);
  ASSERT_EQ(frame.main.textures_of(run).size(), 2u);
  EXPECT_EQ(frame.main.textures_of(run)[0], texture(10));
  EXPECT_EQ(frame.main.textures_of(run)[1], texture(11));
  EXPECT_TRUE(frame.main.uniforms_of(run).empty());
  EXPECT_FALSE(frame.main.scissor_of(run));
}

TEST_F(FrameBuilderTest, AListIsUnlitOnlyWhenEveryBuiltinQuadIsEmissive) {
  EXPECT_FALSE(frame.main.unlit()); // nothing to draw
  quad glow = tagged(0.0f);
  for (geometry_vertex& v : glow.v)
    v.emissive = 1.0f;
  frame.append_quad(brick, glow.v);
  EXPECT_TRUE(frame.main.unlit());
  glow.v[2].emissive = 0.0f;
  frame.append_quad(brick, glow.v);
  EXPECT_FALSE(frame.main.unlit());
}

TEST_F(FrameBuilderTest, AMissingNormalIsAFlagNotASlot) {
  add({texture(10)});
  ASSERT_EQ(frame.main.runs.size(), 1u);
  EXPECT_EQ(frame.main.textures_of(frame.main.runs[0]).size(), 1u);
  EXPECT_TRUE(material_of(0).flat_normal);
}

TEST_F(FrameBuilderTest, QuadsOfSixteenTexturesShareARun) {
  for (uint64_t i = 0; i < 16; ++i)
    add({texture(100 + i * 2 % 16), texture(100 + (i * 2 + 1) % 16)});
  ASSERT_EQ(frame.main.runs.size(), 1u);
  EXPECT_EQ(frame.main.textures_of(frame.main.runs[0]).size(), 16u);
  for (size_t i = 0; i < 16; ++i) {
    const vertex_material m = material_of(i);
    const std::span<const ImTextureID> table = frame.main.textures_of(frame.main.runs[0]);
    EXPECT_EQ(table[m.albedo_slot], texture(100 + i * 2 % 16));
    EXPECT_EQ(table[m.normal_slot], texture(100 + (i * 2 + 1) % 16));
  }
  add({texture(200)}); // the table is full
  ASSERT_EQ(frame.main.runs.size(), 2u);
  EXPECT_EQ(frame.main.textures_of(frame.main.runs[1]).size(), 1u);
  EXPECT_EQ(material_of(16).albedo_slot, 0u);
}

TEST_F(FrameBuilderTest, OneSlotKeepsOneTexturePairPerRun) {
  start(1);
  add(brick);
  add(brick);
  add({texture(20), texture(11)});
  add(brick);
  EXPECT_EQ(frame.main.runs.size(), 3u);
}

TEST_F(FrameBuilderTest, EveryStateDifferenceStartsARunAndOrderIsKept) {
  const std::array<uint8_t, 4> one{1, 0, 0, 0}, two{2, 0, 0, 0};
  const std::array<ImTextureID, 3> bound{texture(10), texture(11), texture(12)};
  const std::array<ImTextureID, 2> other{texture(10), texture(11)};
  const sprite_program first{pipeline(7), bound, one};
  const sprite_program second{pipeline(7), bound, two};
  const sprite_program third{pipeline(7), other, two};

  add(brick, 1.0f);
  add({texture(10), texture(11), &first}, 2.0f); // pipeline
  add({texture(10), texture(11), &second}, 3.0f); // uniforms
  add({texture(10), texture(11), &third}, 4.0f); // textures
  add(brick, 5.0f); // back again: not merged with 1
  frame.set_clip(rect{{-0.5f, -0.5f}, {0.5f, 0.5f}});
  add(brick, 6.0f); // scissor

  ASSERT_EQ(frame.main.runs.size(), 6u);
  for (size_t i = 0; i < 6; ++i) {
    EXPECT_EQ(frame.main.runs[i].first_quad, i);
    EXPECT_EQ(frame.main.vertices[i * 4].x, static_cast<float>(i + 1));
  }
  EXPECT_EQ(frame.main.textures_of(frame.main.runs[1]).size(), 3u);
  EXPECT_FALSE(frame.main.runs[1].builtin);
  ASSERT_TRUE(frame.main.scissor_of(frame.main.runs[5]));
  EXPECT_EQ(frame.main.scissor_of(frame.main.runs[5])->max.x, 0.5f);
  EXPECT_FALSE(frame.main.scissor_of(frame.main.runs[4]));
}

// ── Text ────────────────────────────────────────────────────────────────────

TEST_F(FrameBuilderTest, SpritesAndDifferentlyStyledTextShareARun) {
  text_style plain;
  text_style outlined;
  outlined.outline_width = 0.25f;

  add(brick);
  add({texture(30), {}, nullptr, &plain});
  add(brick);
  add({texture(30), {}, nullptr, &outlined});
  add({texture(30), {}, nullptr, &plain});

  ASSERT_EQ(frame.main.runs.size(), 1u);
  const geometry_run& run = frame.main.runs[0];
  ASSERT_EQ(frame.main.styles_of(run).size(), 2u);
  EXPECT_EQ(frame.main.styles_of(run)[1].outline_width, 0.25f);
  EXPECT_FALSE(material_of(0).text);
  EXPECT_TRUE(material_of(1).text);
  EXPECT_EQ(material_of(1).style, 0u);
  EXPECT_EQ(material_of(3).style, 1u);
  EXPECT_EQ(material_of(4).style, 0u);
}

TEST_F(FrameBuilderTest, ARunHoldsSixtyFourTextStyles) {
  for (int i = 0; i <= kTextStyles; ++i) {
    text_style style;
    style.outline_width = static_cast<float>(i);
    add({texture(30), {}, nullptr, &style});
  }
  ASSERT_EQ(frame.main.runs.size(), 2u);
  EXPECT_EQ(frame.main.styles_of(frame.main.runs[0]).size(), static_cast<size_t>(kTextStyles));
  EXPECT_EQ(frame.main.styles_of(frame.main.runs[1]).size(), 1u);
}

// A map or an object above the ground: what it draws knows its height, and what
// lies flat says so (spec/54_tilemap_levels DESIGN 3.6).
TEST_F(FrameBuilderTest, RaiseAddsToHeightsAndMarksFlatQuads) {
  quad card = tagged(0.0f);
  for (geometry_vertex& v : card.v)
    v.upright = 1.0f, v.height = 8.0f;
  frame.raise = 16.0f;
  add(brick);
  frame.append_quad(brick, card.v);
  frame.raise = 0.0f;
  add(brick);
  const auto vertex = [&](size_t quad) { return unpack_vertex(frame.main.vertices[quad * 4], nullptr); };
  EXPECT_NEAR(vertex(0).height, 16.0f, 0.1f);
  EXPECT_EQ(vertex(0).upright, kRaisedFlat);
  EXPECT_NEAR(vertex(1).height, 24.0f, 0.1f);
  EXPECT_EQ(vertex(1).upright, 1.0f);
  EXPECT_NEAR(vertex(2).height, 0.0f, 0.1f);
  EXPECT_EQ(vertex(2).upright, 0.0f);
}

// ── Packing ─────────────────────────────────────────────────────────────────

TEST(PackedVertexTest, KeepsWhatTheShadersRead) {
  for (const float upright :
       {0.0f, 1.0f, 2.0f + 128.0f / 255.0f, 2.0f + 199.5f / 255.0f, 253.0f / 255.0f, 252.0f / 255.0f,
           251.0f / 255.0f, kRaisedFlat}) {
    const geometry_vertex in{
        -0.5f, 0.75f, 0.25f, 1.0f, 0.5f, 1.0f, 0.5f, 3.0f, 1.0f, -37.5f, upright, -4.0f, 4.0f, 1.5f};
    vertex_material material{3, 14, false, true, 63};
    vertex_material read;
    const geometry_vertex out = unpack_vertex(pack_vertex(in, material), &read);
    EXPECT_EQ(out.x, in.x);
    EXPECT_EQ(out.y, in.y);
    EXPECT_EQ(out.w, in.w);
    EXPECT_EQ(out.u, in.u); // a quarter: a power-of-two page's texel boundary
    EXPECT_EQ(out.v, in.v);
    EXPECT_NEAR(out.emissive, in.emissive, 1.0f / 255.0f);
    EXPECT_NEAR(out.r, in.r, 4.0f / 255.0f); // stored a quarter: one tint is 3
    EXPECT_NEAR(out.b, in.b, 4.0f / 255.0f);
    EXPECT_NEAR(out.height, in.height, 1.0f / 16.0f);
    EXPECT_NEAR(out.upright, in.upright, 1.0f / (128.0f * 255.0f));
    EXPECT_EQ(out.normal_x, -4.0f);
    EXPECT_EQ(out.normal_y, 4.0f); // both axes carry the one turn
    EXPECT_EQ(read.albedo_slot, 3u);
    EXPECT_EQ(read.normal_slot, 14u);
    EXPECT_TRUE(read.text);
    EXPECT_FALSE(read.flat_normal);
    EXPECT_EQ(read.style, 63u);
  }
}

// ── Drawing ─────────────────────────────────────────────────────────────────

// ── Filtering (spec/73_texture_filtering) ───────────────────────────────────

TEST(PackedVertexTest, KeepsWhetherItIsPixelArt) {
  for (const bool pixel_art : {false, true}) {
    vertex_material in, out;
    in.pixel_art = pixel_art;
    unpack_vertex(pack_vertex({}, in), &out);
    EXPECT_EQ(out.pixel_art, pixel_art);
    EXPECT_EQ(out.style, 0u);
  }
  vertex_material glyph, out;
  glyph.text = true;
  glyph.style = 1;
  unpack_vertex(pack_vertex({}, glyph), &out);
  EXPECT_FALSE(out.pixel_art); // the same bits
}

TEST_F(FrameBuilderTest, QuadsGetTheSamplerOfTheSetFilterOrOfTheirTexture) {
  test::mock_deferred_renderer renderer;
  renderer.set_texture_filter(texture(10), texture_filter::Nearest, 2);
  frame.begin(pipeline(1), texture(9), kTextureSlots, &renderer);
  const gpu_sampler_state nearest{texture_filter::Nearest}, linear{texture_filter::Linear},
      mipmapped{texture_filter::Linear, texture_wrap::Clamp, 2};
  const auto sampler = [&](size_t quad) {
    return frame.main.samplers_of(frame.main.runs[0])[material_of(quad).albedo_slot];
  };
  text_style style;
  add({texture(10)});
  add({texture(20)});
  frame.set_filter(texture_filter::PixelArt);
  add({texture(10)});
  add({texture(30), {}, nullptr, &style}); // text has its own rules
  frame.set_filter(texture_filter::Linear);
  add({texture(10)});
  frame.set_filter(std::nullopt);
  add({texture(10)});
  ASSERT_EQ(frame.main.runs.size(), 1u); // a second sampler takes a slot, not a draw call
  EXPECT_EQ(frame.main.runs[0].texture_count, 4u);
  EXPECT_EQ(sampler(0), nearest);
  EXPECT_EQ(sampler(1), linear);
  EXPECT_EQ(sampler(2), mipmapped); // with the mipmaps the atlas asks for
  EXPECT_EQ(sampler(3), linear);
  EXPECT_EQ(sampler(4), mipmapped);
  EXPECT_EQ(sampler(5), nearest);
  for (size_t quad = 0; quad < 6; ++quad)
    EXPECT_EQ(material_of(quad).pixel_art, quad == 2) << quad;

  frame.set_filter(texture_filter::Nearest);
  frame.begin(pipeline(1), texture(9));
  add({texture(20)});
  EXPECT_EQ(sampler(0), linear); // begin() forgets it
}

TEST_F(FrameBuilderTest, AFullTableCountsASecondSamplerAsATexture) {
  frame.begin(pipeline(1), texture(9), 2);
  add({texture(10)});
  add({texture(11)});
  frame.set_filter(texture_filter::Nearest);
  add({texture(10)});
  EXPECT_EQ(frame.main.runs.size(), 2u);
}

TEST_F(FrameBuilderTest, ASpriteShadersRunHasOneSampler) {
  const ImTextureID own[] = {texture(10), texture(11)};
  const sprite_program glow{pipeline(2), own, {}};
  const quad_material shaded{texture(10), texture(11), &glow};
  frame.set_filter(texture_filter::PixelArt);
  add(shaded);
  add(shaded);
  frame.set_filter(texture_filter::Nearest);
  add(shaded);
  ASSERT_EQ(frame.main.runs.size(), 2u);
  EXPECT_TRUE(material_of(0).pixel_art);
  EXPECT_FALSE(material_of(2).pixel_art);
  EXPECT_EQ(frame.main.samplers_of(frame.main.runs[0])[0].filter, texture_filter::Linear);
  EXPECT_EQ(frame.main.samplers_of(frame.main.runs[1])[1].filter, texture_filter::Nearest);
}

TEST_F(FrameBuilderTest, ARunIsOneDrawOfOneUpload) {
  test::mock_deferred_renderer gpu;
  frame.begin(gpu.create_gpu_pipeline(geometry_pipeline_desc()), texture(9));
  for (uint64_t i = 0; i < 20000; ++i)
    add({texture(10 + i % 4)});
  draw_geometry(gpu, frame.main);

  EXPECT_EQ(gpu.uploads.size(), 1u);
  ASSERT_EQ(gpu.batches.size(), 1u);
  EXPECT_EQ(gpu.batches[0].quad_count, 20000u);
  ASSERT_EQ(gpu.batches[0].textures.size(), static_cast<size_t>(kTextureSlots));
  EXPECT_EQ(gpu.batches[0].textures[3], texture(13));
  EXPECT_EQ(gpu.batches[0].textures[4], texture(9)); // free samplers
  EXPECT_EQ(gpu.batches[0].uniform_bytes.size(), sizeof(geometry_uniforms));
}

// ── Cell state ──────────────────────────────────────────────────────────────

TEST_F(FrameBuilderTest, FadeScalesAlpha) {
  frame.set_fade(0.5f);
  add(brick);
  EXPECT_EQ(frame.main.vertices[0].a, 128);
  EXPECT_FLOAT_EQ(frame.last_quad()[3].a, 0.5f);
}

TEST_F(FrameBuilderTest, HazeIsInTheVerticesAndBreaksNoRun) {
  add(brick);
  frame.set_haze({0.0f, 0.2f, 1.0f, 0.6f});
  add(brick);
  ASSERT_EQ(frame.main.runs.size(), 1u);
  EXPECT_EQ(frame.main.vertices[3].haze[3], 0);
  const uint8_t expected[4] = {0, 51, 255, 153};
  for (size_t v = 4; v < 8; ++v)
    for (size_t i = 0; i < 4; ++i)
      EXPECT_EQ(frame.main.vertices[v].haze[i], expected[i]);
  start();
  add(brick);
  EXPECT_EQ(frame.main.vertices[0].haze[3], 0) << "begin() resets it";
}

TEST_F(FrameBuilderTest, OverlayQuadsGoApartWithoutAuxData) {
  frame.record_aux(true);
  add(brick);
  frame.set_overlay(true);
  EXPECT_FALSE(frame.recording_aux());
  add(brick);
  add(brick);
  frame.set_overlay(false);
  add(brick);
  EXPECT_EQ(frame.main.vertices.size(), 8u);
  EXPECT_EQ(frame.main.aux.size(), 8u);
  EXPECT_EQ(frame.overlay.vertices.size(), 8u);
  EXPECT_TRUE(frame.overlay.aux.empty());
}

TEST_F(FrameBuilderTest, BeginResetsTheCellState) {
  frame.set_fade(0.5f);
  frame.set_clip(rect{{0.0f, 0.0f}, {1.0f, 1.0f}});
  frame.set_overlay(true);
  start();
  add(brick);
  ASSERT_EQ(frame.main.runs.size(), 1u);
  EXPECT_FALSE(frame.main.scissor_of(frame.main.runs[0]));
  EXPECT_EQ(frame.main.vertices[0].a, 255);
}

// ── Storage ─────────────────────────────────────────────────────────────────

TEST_F(FrameBuilderTest, AFrameLikeTheLastOneReusesItsStorage) {
  auto fill = [&] {
    for (int i = 0; i < 64; ++i)
      add({texture(10 + static_cast<uint64_t>(i % 3)), texture(11)});
  };
  fill();
  const packed_vertex* vertices = frame.main.vertices.data();
  const geometry_run* runs = frame.main.runs.data();
  const ImTextureID* textures = frame.main.textures.data();
  start();
  EXPECT_TRUE(frame.main.runs.empty());
  fill();
  EXPECT_EQ(frame.main.vertices.data(), vertices);
  EXPECT_EQ(frame.main.runs.data(), runs);
  EXPECT_EQ(frame.main.textures.data(), textures);
}

} // namespace
} // namespace bdg::genie::viewport

#endif // GENIE_SDL3_GPU_ENABLED || GENIE_SDL3_GL_ENABLED
