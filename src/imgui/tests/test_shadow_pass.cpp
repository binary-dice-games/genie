// MIT License © 2026 Binary Dice Games
/// @file test_shadow_pass.cpp
/// @brief How much work the shadow pass does for the faces of blocks
///        (spec/72_block_shapes_performance), counted over a mock renderer.
///        What it draws: test_shadow_pass_gl.cpp.
#include "src/imgui/shadow_pass.hpp"
#include "src/imgui/tests/mock_deferred_renderer.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <vector>

namespace genie = bdg::genie;

using genie::vec2;

namespace {

constexpr float kCell = 16.0f;
constexpr float kHeight = 12.0f;
constexpr ImTextureID kWhite{1};
const int kOwner = 0; ///< The map's object: only its address counts.

genie::view_2d view_of(float extent) {
  genie::view_2d v;
  v.camera = {extent * 0.5f, extent * 0.5f};
  v.size = {extent, extent};
  return v;
}

/// Adds a block at cell (@p x, @p y) with four sides at 45 degrees to the
/// view, as a cube has in Isometric: all four cast, the two near ones receive.
void add_block(genie::shadow_layer& layer, int x, int y) {
  const vec2 centre{(static_cast<float>(x) + 0.5f) * kCell, (static_cast<float>(y) + 0.5f) * kCell};
  const uint64_t part = genie::block_shadow_part({x, y}, 0);
  const std::array<vec2, 4> corners{
      centre + vec2{0, 5}, centre + vec2{5, 0}, centre + vec2{0, -5}, centre + vec2{-5, 0}};
  for (size_t i = 0; i < 4; ++i) {
    const vec2 left = corners[i], right = corners[(i + 1) % 4];
    const vec2 along = (right - left) / (right - left).length();
    layer.casters.push_back(genie::make_block_shadow_caster(
        {left, right, right, left},
        {kHeight, kHeight, 0.0f, 0.0f},
        {-along.y, along.x, 0.0f},
        centre,
        &kOwner,
        part,
        kWhite));
    if (along.x <= 0.0f)
      continue;
    genie::shadow_receiver face;
    face.owner = &kOwner;
    face.part = part;
    face.albedo = kWhite;
    face.axis = along;
    const vec2 middle = (left + right) * 0.5f;
    face.world.tx = middle.x;
    face.world.ty = middle.y;
    const float half = (right - left).length() * 0.5f;
    face.local = {{-half, -kHeight}, {half, 0.0f}};
    face.quad = true;
    const std::array<vec2, 4> quad{left - vec2{0, kHeight}, right - vec2{0, kHeight}, right, left};
    for (size_t k = 0; k < 4; ++k)
      face.quad_clip[k] = layer.view.to_clip(quad[k]);
    layer.cells.push_back(face);
  }
}

genie::shadow_layer field(int side) {
  genie::shadow_layer layer;
  layer.view = view_of(static_cast<float>(side) * kCell);
  for (int y = 0; y < side; ++y)
    for (int x = 0; x < side; ++x)
      add_block(layer, x, y);
  return layer;
}

genie::shadow_light sun() {
  genie::shadow_light l;
  l.desc.directional = true;
  l.desc.travel = {0.6f, 0.8f};
  l.desc.elevation = 0.6f;
  l.desc.max_length = 64.0f;
  return l;
}

genie::shadow_light lamp(vec2 position) {
  // So low that nearly every shadow has the full length, near it or far away.
  genie::shadow_light l;
  l.desc.position = position;
  l.desc.height = 10.0f;
  l.desc.range = 0.0f; // everywhere
  l.desc.max_length = 32.0f;
  return l;
}

genie::shadow_pass_params params(int max_casters = 100000) {
  genie::shadow_pass_params p;
  p.width = p.height = 256;
  p.quality = genie::shadow_quality::Hard;
  p.max_casters = max_casters;
  return p;
}

/// Quads drawn with a blend mode, on the ground or on receivers.
uint32_t quads_drawn(const genie::test::mock_deferred_renderer& r, bool on_receivers) {
  uint32_t n = 0;
  for (const auto& b : r.batches) {
    const genie::gpu_pipeline_desc* desc = r.pipeline_desc(b.pipeline);
    if (desc && desc->blend_mode == genie::gpu_blend_mode::Max && r.stamps_receivers(*desc) == on_receivers)
      n += b.quad_count;
  }
  return n;
}

} // namespace

TEST(ShadowPassWork, GrowsWithTheBlocksNotWithTheirSquare) {
  for (const bool directional : {true, false}) {
    std::array<genie::shadow_pass_result, 2> results;
    for (const size_t i : {0u, 1u}) {
      genie::test::mock_deferred_renderer renderer;
      const int side = i ? 32 : 16;
      const float middle = static_cast<float>(side) * kCell * 0.5f;
      results[i] =
          genie::render_shadow_pass(renderer, {field(side)}, {directional ? sun() : lamp({middle, middle})}, params());
    }
    EXPECT_GT(results[0].stamps, 500);
    // Four times the blocks, with a margin for those at the edges.
    EXPECT_LT(results[1].tested, results[0].tested * 6) << (directional ? "sun" : "lamp");
    // At most some dozen casters are near a receiver, of 1,000 and more.
    EXPECT_LT(results[1].tested, 2 * 32 * 32 * 60) << (directional ? "sun" : "lamp");
  }
}

TEST(ShadowPassWork, OneStripWhereTheShadowDoesNotFade) {
  // Two blocks, the first throwing its shadow on the second.
  genie::shadow_layer layer;
  layer.view = view_of(64.0f);
  add_block(layer, 0, 0);
  add_block(layer, 1, 1);
  genie::shadow_light light = sun();
  light.desc.elevation = 0.4f;
  const auto stamped = [&] {
    genie::test::mock_deferred_renderer renderer;
    const auto result = genie::render_shadow_pass(renderer, {layer}, {light}, params());
    const uint32_t ground = quads_drawn(renderer, false), received = quads_drawn(renderer, true);
    EXPECT_GT(received, 0u);
    return std::pair{static_cast<int>(ground + received), result.stamps};
  };
  auto [quads, stamps] = stamped();
  EXPECT_EQ(quads, stamps);
  // The second block is where the shadow fades out: its strips are needed.
  light.desc.max_length = 24.0f;
  std::tie(quads, stamps) = stamped();
  EXPECT_GT(quads, stamps);
}

TEST(ShadowPassWork, NeighboursShareTheirDraws) {
  // Every block hides a part of the one behind it, so they cannot all be drawn
  // together, but those of one diagonal can.
  genie::test::mock_deferred_renderer renderer;
  const auto result = genie::render_shadow_pass(renderer, {field(16)}, {sun()}, params());
  EXPECT_GT(result.erases, 400);
  EXPECT_LT(result.draws, 16 * 2 * 2 * 2);
}

TEST(ShadowPassWork, CellsThatMeetAreDrawnInOrder) {
  // A later card erases what the earlier one got where they overlap or only
  // touch: a stamp also covers the pixels on its receiver's edge.
  const auto draws_of_cards = [](float distance) {
    const int owners[3] = {};
    genie::shadow_layer layer;
    layer.view = view_of(128.0f);
    genie::shadow_caster caster;
    caster.owner = &owners[2];
    caster.albedo = kWhite;
    caster.base = {64.0f, 40.0f};
    caster.u0 = -60.0f;
    caster.u1 = 60.0f;
    caster.z_top = 30.0f;
    layer.casters.push_back(caster);
    for (const int i : {0, 1}) {
      genie::shadow_receiver card;
      card.owner = &owners[i];
      card.albedo = kWhite;
      card.world.tx = 40.0f + distance * static_cast<float>(i);
      card.world.ty = 60.0f;
      card.local = {{-8.0f, -20.0f}, {8.0f, 0.0f}};
      card.uv_max = {1.0f, 1.0f};
      layer.cells.push_back(card);
    }
    genie::shadow_light light = sun();
    light.desc.travel = {0.0f, 1.0f};
    light.desc.elevation = 0.4f;
    genie::test::mock_deferred_renderer renderer;
    const auto result = genie::render_shadow_pass(renderer, {layer}, {light}, params());
    EXPECT_EQ(result.stamps, 3);
    EXPECT_EQ(result.erases, 2);
    return result.draws;
  };
  EXPECT_EQ(draws_of_cards(20.0f), 3) << "floor stamp, both erases, both stamps";
  EXPECT_EQ(draws_of_cards(16.0f), 5) << "touching";
  EXPECT_EQ(draws_of_cards(10.0f), 5) << "overlapping";
}

TEST(ShadowPassWork, ASunKeepsTheShadowsInViewWhereverItsObjectStands) {
  const genie::shadow_layer layer = field(16);
  const auto stamps_with_sun_at = [&](vec2 position) {
    genie::test::mock_deferred_renderer renderer;
    genie::shadow_light light = sun();
    light.desc.position = position;
    // 2 x 16 faces of the 512 that are lit.
    genie::render_shadow_pass(renderer, {layer}, {light}, params(2));
    return renderer.uploads;
  };
  const auto here = stamps_with_sun_at({128.0f, 128.0f});
  ASSERT_EQ(here.size(), 1u);
  EXPECT_TRUE(here == stamps_with_sun_at({-5000.0f, 300.0f}));
}

TEST(ShadowPassWork, TheLimitKeepsWholeBlocks) {
  // Three lit faces a block, so a limit of 16 faces ends inside a block.
  genie::shadow_layer layer = field(8);
  for (genie::shadow_receiver& cell : layer.cells)
    cell.receives = false;
  for (genie::shadow_caster& c : layer.casters)
    c.normal = c.normal.y > 0.0f && c.normal.x > 0.0f ? c.normal : genie::vec3{0.0f, 0.0f, 1.0f};
  genie::test::mock_deferred_renderer renderer;
  const auto result = genie::render_shadow_pass(renderer, {layer}, {sun()}, params(1));
  EXPECT_EQ(result.stamps, 15) << "five blocks of three faces";
}
