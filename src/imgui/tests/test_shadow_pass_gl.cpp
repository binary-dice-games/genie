// MIT License © 2026 Binary Dice Games
/// @file test_shadow_pass_gl.cpp
/// @brief Renders the shadow pass (spec/33_2d_shadows/DESIGN.md section 3.3)
///        and the lighting shader's use of its mask on a real
///        `sdl3_gl_renderer`, reading pixels back. Skipped when no OpenGL
///        context can be created.
#include <gtest/gtest.h>

#include "src/imgui/shadow_pass.hpp"
#include "src/render/gl_gbuffer_shaders.hpp"
#include "src/render/sdl3_gl_renderer.hpp"
#include "src/scene/tile_sprite_component.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/server/genie_registry.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace genie = bdg::genie;

namespace {

constexpr int kSize = 100;

/// A 100x100 view at zoom 1 centred on the origin: world (x, y) is pixel
/// (x + 50, y + 50).
genie::view_2d test_view() {
  genie::view_2d v;
  v.camera = {0, 0};
  v.zoom = 1.0f;
  v.size = {float(kSize), float(kSize)};
  return v;
}

class ShadowPassGlTest : public ::testing::Test {
 protected:
  void SetUp() override {
    renderer_ = std::make_unique<genie::sdl3_gl_renderer>("shadow pass test", 320, 240, 16);
    try {
      renderer_->setup();
    } catch (const std::exception& e) {
      renderer_.reset();
      GTEST_SKIP() << "No usable OpenGL context in this environment: " << e.what();
    }
    renderer_->begin_frame();
    white_ = renderer_->create_solid_texture(255, 255, 255, 255);
  }

  void TearDown() override {
    if (renderer_) {
      renderer_->end_frame();
      renderer_->teardown();
    }
  }

  /// A 10x10 card (lateral -5..5, height 0..10) of a solid sprite at @p base.
  genie::shadow_caster caster_at(genie::vec2 base, const void* owner) const {
    genie::shadow_caster c;
    c.owner = owner;
    c.base = base;
    c.u0 = -5;
    c.u1 = 5;
    c.z_bottom = 0;
    c.z_top = 10;
    c.albedo = white_;
    return c;
  }

  /// Sun travelling +y at 45 degrees: a height-h point lands h further down.
  static genie::shadow_light sun(float softness = 0.0f, int channel = 0) {
    genie::shadow_light l;
    l.desc.directional = true;
    l.desc.travel = {0, 1};
    l.desc.elevation = 0.7853982f;
    l.desc.max_length = 1000.0f;
    l.channel = channel;
    l.softness_world = softness;
    return l;
  }

  genie::shadow_pass_params params() const {
    genie::shadow_pass_params p;
    p.width = kSize;
    p.height = kSize;
    p.scale = 1.0f;
    p.zoom = 1.0f;
    return p;
  }

  /// The mask pixel at world (x, y), channel @p ch (0 = r).
  int mask_at(const genie::shadow_pass_result& r, float x, float y, int ch = 0) {
    std::vector<uint8_t> rgba;
    EXPECT_TRUE(renderer_->read_gpu_target(r.mask_group, 0, rgba));
    const int px = static_cast<int>(x + 50), py = static_cast<int>(y + 50);
    return rgba.empty() ? -1 : rgba[(static_cast<size_t>(py) * kSize + px) * 4 + ch];
  }

  std::unique_ptr<genie::sdl3_gl_renderer> renderer_;
  ImTextureID white_{};
};

} // namespace

TEST_F(ShadowPassGlTest, GroundShadowLandsWhereTheProjectionSaysAndOnlyInItsChannel) {
  int owner = 0;
  genie::shadow_layer layer;
  layer.view = test_view();
  layer.casters.push_back(caster_at({0, 0}, &owner));
  auto r = genie::render_shadow_pass(*renderer_, {layer}, {sun()}, params());
  ASSERT_TRUE(r.rendered);
  EXPECT_EQ(r.passes, 1); // hard shadow: no blur
  // The card's top lands 10 units below its base, spanning x -5..5.
  EXPECT_GT(mask_at(r, 0, 5), 200);
  EXPECT_GT(mask_at(r, 3, 8), 200);
  EXPECT_EQ(mask_at(r, 0, -5), 0); // behind the base
  EXPECT_EQ(mask_at(r, 20, 5), 0); // beside the shadow
  EXPECT_EQ(mask_at(r, 0, 40), 0); // beyond its length
  EXPECT_EQ(mask_at(r, 0, 5, /*ch=*/1), 0); // other channels untouched
}

TEST_F(ShadowPassGlTest, LowerSunThrowsALongerShadow) {
  int owner = 0;
  genie::shadow_layer layer;
  layer.view = test_view();
  layer.casters.push_back(caster_at({0, 0}, &owner));
  genie::shadow_light low = sun();
  low.desc.elevation = 0.3f; // cot(0.3) ~ 3.2: reaches ~32 units
  auto r_low = genie::render_shadow_pass(*renderer_, {layer}, {low}, params());
  ASSERT_TRUE(r_low.rendered);
  const int far_low = mask_at(r_low, 0, 25);
  auto r_high = genie::render_shadow_pass(*renderer_, {layer}, {sun()}, params());
  const int far_high = mask_at(r_high, 0, 25);
  EXPECT_GT(far_low, 100);
  EXPECT_EQ(far_high, 0);
}

TEST_F(ShadowPassGlTest, AnUprightSpriteHidesTheFloorShadowBehindIt) {
  int caster_owner = 0, wall_owner = 1;
  genie::shadow_layer layer;
  layer.view = test_view();
  layer.casters.push_back(caster_at({0, 0}, &caster_owner));
  // A wall sprite covering world x -2..2, y 4..8 that does not receive.
  genie::shadow_receiver wall;
  wall.owner = &wall_owner;
  wall.world = {};
  wall.world.ty = 6.0f;
  wall.local = {{-2, -2}, {2, 2}};
  wall.uv_min = {0, 0};
  wall.uv_max = {1, 1};
  wall.albedo = white_;
  wall.receives = false;
  layer.cells.push_back(wall);
  auto r = genie::render_shadow_pass(*renderer_, {layer}, {sun()}, params());
  ASSERT_TRUE(r.rendered);
  EXPECT_GT(r.erases, 0);
  EXPECT_GT(mask_at(r, 0, 2), 200); // floor shadow in front of the wall
  EXPECT_EQ(mask_at(r, 0, 6), 0);   // hidden by the wall
  EXPECT_GT(mask_at(r, 0, 9), 200); // and visible again past it
}

// spec/67_cull_volumes DESIGN D6: what fades out takes its shadow along.
TEST_F(ShadowPassGlTest, AFadingCasterAndCoverWorkInProportion) {
  int caster_owner = 0, wall_owner = 1;
  const auto draw = [&](float caster_alpha, float wall_alpha) {
    genie::shadow_layer layer;
    layer.view = test_view();
    layer.casters.push_back(caster_at({0, 0}, &caster_owner));
    layer.casters.back().alpha = caster_alpha;
    genie::shadow_receiver wall;
    wall.owner = &wall_owner;
    wall.world.ty = 6.0f;
    wall.local = {{-2, -2}, {2, 2}};
    wall.uv_max = {1, 1};
    wall.albedo = white_;
    wall.receives = false;
    layer.receive(wall, wall_alpha);
    return genie::render_shadow_pass(*renderer_, {layer}, {sun()}, params());
  };
  EXPECT_NEAR(mask_at(draw(0.5f, 0.0f), 0, 2), 128, 3);
  EXPECT_NEAR(mask_at(draw(0.0f, 0.0f), 0, 2), 0, 1);
  // The floor shadow under a cover comes back as the cover goes.
  EXPECT_NEAR(mask_at(draw(1.0f, 1.0f), 0, 6), 0, 1);
  EXPECT_NEAR(mask_at(draw(1.0f, 0.5f), 0, 6), 128, 3);
  EXPECT_GT(mask_at(draw(1.0f, 0.0f), 0, 6), 250);
}

TEST_F(ShadowPassGlTest, ShadowFallsOnAnUprightReceiverClippedToItsShape) {
  int caster_owner = 0, wall_owner = 1;
  genie::shadow_layer layer;
  layer.view = test_view();
  // Light travelling south; the caster stands at y=-20, the receiver wall
  // card at y=0, 30 wide and 20 tall (above y=0).
  layer.casters.push_back(caster_at({0, -20}, &caster_owner));
  genie::shadow_receiver wall;
  wall.owner = &wall_owner;
  wall.world = {};
  wall.local = {{-15, -20}, {15, 0}}; // pivot at its feet: the card spans screen y -20..0
  wall.uv_min = {0, 0};
  wall.uv_max = {1, 1};
  wall.albedo = white_;
  layer.cells.push_back(wall);
  genie::shadow_light south = sun();
  auto r = genie::render_shadow_pass(*renderer_, {layer}, {south}, params());
  ASSERT_TRUE(r.rendered);
  // A 45 degree sun drops the caster's shadow 20 units below the wall's plane:
  // it lands under the floor, so nothing is on the wall.
  EXPECT_EQ(mask_at(r, 0, -5), 0);
  // A low sun (about 10 degrees) reaches the wall.
  south.desc.elevation = 0.17f;
  auto r2 = genie::render_shadow_pass(*renderer_, {layer}, {south}, params());
  ASSERT_TRUE(r2.rendered);
  int on_wall = 0;
  for (int y = -19; y < 0; ++y)
    on_wall = std::max(on_wall, mask_at(r2, 0, float(y)));
  EXPECT_GT(on_wall, 100);
  EXPECT_EQ(mask_at(r2, 40, -5), 0); // outside the wall's silhouette
}

TEST_F(ShadowPassGlTest, ShadowFallsOnAnAngledWallOfAnIsometricView) {
  // spec/61_isometric_view section 3.3: the wall's base runs down and to the
  // right on screen through the middle; the sun shines squarely at it.
  int caster_owner = 0, wall_owner = 1;
  genie::shadow_layer layer;
  layer.view = test_view();
  layer.view.pitch = genie::view_pitch::isometric;
  const float r = 0.70710678f;
  const genie::vec2 along{r, r}, front{-r, r};
  layer.casters.push_back(caster_at({-front.x * 20.0f, -front.y * 20.0f}, &caster_owner));
  layer.casters.back().axis = along; // a wall too
  genie::shadow_receiver wall;
  wall.owner = &wall_owner;
  wall.world = {};
  wall.local = {{-15, -20}, {15, 0}};
  wall.uv_min = {0, 0};
  wall.uv_max = {1, 1};
  wall.albedo = white_;
  wall.axis = along;
  wall.quad = true;
  const float ends[4] = {-15, 15, 15, -15}, heights[4] = {20, 20, 0, 0};
  for (int i = 0; i < 4; ++i) {
    const genie::vec2 foot = along * ends[i];
    wall.quad_clip[i] = layer.view.to_clip_upright(foot, {foot.x, foot.y - heights[i]});
  }
  layer.cells.push_back(wall);
  genie::shadow_light low = sun();
  low.desc.travel = front;
  low.desc.elevation = 0.17f; // about 10 degrees: 20 units on, the caster's top is 6.6 high
  auto res = genie::render_shadow_pass(*renderer_, {layer}, {low}, params());
  ASSERT_TRUE(res.rendered);
  // On the wall in the middle, 3 units up.
  EXPECT_GT(mask_at(res, 0, -3), 200);
  // Along the wall the shadow follows its base: half as steep as wide.
  EXPECT_GT(mask_at(res, 2, 1 - 3), 200);
  EXPECT_GT(mask_at(res, -2, -1 - 3), 200);
  // Above the shadow, and past the caster's width along the wall: lit.
  EXPECT_EQ(mask_at(res, 0, -14), 0);
  EXPECT_EQ(mask_at(res, 9, 4.5f - 3), 0);
  EXPECT_EQ(mask_at(res, -9, -4.5f - 3), 0);
}

// ── A building's picture (spec/75_buildings section 4.7) ─────────────────────

namespace {

/// A square of half diagonal 10 seen as a diamond, with a picture 20 wide that
/// shows the footprint (10 high) and 20 of height over its middle.
genie::shadow_caster diamond_building(ImTextureID albedo, const void* owner) {
  genie::shadow_caster c;
  EXPECT_TRUE(genie::make_picture_shadow_caster({{{0, -10}, {10, 0}, {0, 10}, {-10, 0}}}, {0, 10},
      {{-10, -25}, {10, 0}}, 0.0f, 0.5f, {{0, 0}, {1, 1}}, owner, 1, albedo, c));
  return c;
}

} // namespace

TEST_F(ShadowPassGlTest, ABuildingsPictureStandsOnTheMiddleOfItsFootprint) {
  int owner = 0;
  const genie::shadow_caster c = diamond_building(white_, &owner);
  // The foot is the near corner, drawn 5 below the middle: the lowest fifth of
  // the picture is in front of it.
  EXPECT_NEAR(c.z[0], 20, 1e-4f);
  EXPECT_NEAR(c.z[3], 0, 1e-4f);
  EXPECT_NEAR(c.v[3], 0.8f, 1e-4f);
  EXPECT_NEAR(c.over[0], 0, 1e-4f);
  EXPECT_NEAR(c.over[1], 1, 1e-4f);

  genie::shadow_layer layer;
  layer.view = test_view();
  layer.casters.push_back(c);
  auto r = genie::render_shadow_pass(*renderer_, {layer}, {sun()}, params());
  ASSERT_TRUE(r.rendered);
  EXPECT_GT(mask_at(r, 0, 2), 200);
  EXPECT_GT(mask_at(r, 8, 18), 200);
  EXPECT_EQ(mask_at(r, 0, 22), 0);
  EXPECT_EQ(mask_at(r, 12, 10), 0);
}

TEST_F(ShadowPassGlTest, ABuildingsPictureTurnsToTheLightInsteadOfFading) {
  int owner = 0;
  genie::shadow_layer layer;
  layer.view = test_view();
  layer.casters.push_back(diamond_building(white_, &owner));
  genie::shadow_light side = sun();
  side.desc.travel = {1, 0};
  auto r = genie::render_shadow_pass(*renderer_, {layer}, {side}, params());
  ASSERT_TRUE(r.rendered);
  EXPECT_GT(mask_at(r, 15, 7), 200);
  EXPECT_GT(mask_at(r, 15, -7), 200);
  EXPECT_EQ(mask_at(r, 25, 0), 0);
  EXPECT_EQ(mask_at(r, -5, 0), 0);
}

TEST_F(ShadowPassGlTest, ASpriteBesideABuildingIsInItsShadow) {
  int owner = 0, other = 0;
  genie::shadow_layer layer;
  layer.view = test_view();
  layer.casters.push_back(diamond_building(white_, &owner));
  // The sun shines along the ground from the left; the line faces it, from
  // y -10 to 10. The sprite stands at y 3, halfway along it.
  genie::shadow_light side = sun();
  side.desc.travel = genie::vec2{1.0f, 0.2f} / std::sqrt(1.04f);
  genie::shadow_receiver receiver;
  receiver.owner = &other;
  receiver.world = genie::transform2d::from_trs({12, 3}, 0.0f, {1, 1});
  receiver.local = {{-3, -6}, {3, 0}};
  receiver.uv_max = {1, 1};
  receiver.albedo = white_;
  layer.cells.push_back(receiver);
  auto r = genie::render_shadow_pass(*renderer_, {layer}, {side}, params());
  ASSERT_TRUE(r.rendered);
  EXPECT_GT(mask_at(r, 12, 1), 200);
  // On the other side it stands in the sun.
  layer.cells[0].world = genie::transform2d::from_trs({-14, 3}, 0.0f, {1, 1});
  r = genie::render_shadow_pass(*renderer_, {layer}, {side}, params());
  EXPECT_EQ(mask_at(r, -14, 1), 0);
}

TEST_F(ShadowPassGlTest, SoftnessBlursTheEdgeAndHardStaysCrisp) {
  int owner = 0;
  genie::shadow_layer layer;
  layer.view = test_view();
  layer.casters.push_back(caster_at({0, 0}, &owner));
  auto hard = genie::render_shadow_pass(*renderer_, {layer}, {sun(0.0f)}, params());
  ASSERT_TRUE(hard.rendered);
  // Just outside the parallelogram's left edge (x = -5): crisp.
  const int hard_outside = mask_at(hard, -7, 5);
  auto soft = genie::render_shadow_pass(*renderer_, {layer}, {sun(3.0f)}, params());
  ASSERT_TRUE(soft.rendered);
  EXPECT_EQ(soft.passes, 3); // mask + two blur passes
  const int soft_outside = mask_at(soft, -7, 5);
  const int soft_inside = mask_at(soft, 0, 5);
  EXPECT_EQ(hard_outside, 0);
  EXPECT_GT(soft_outside, 5);  // the penumbra reaches out
  EXPECT_GT(soft_inside, 200); // the core stays dark
}

TEST_F(ShadowPassGlTest, TwoLightsUseTheirOwnChannels) {
  int owner = 0;
  genie::shadow_layer layer;
  layer.view = test_view();
  layer.casters.push_back(caster_at({0, 0}, &owner));
  genie::shadow_light up = sun(0.0f, /*channel=*/2);
  up.desc.travel = {0, -1}; // throws upwards
  auto r = genie::render_shadow_pass(*renderer_, {layer}, {sun(0.0f, 0), up}, params());
  ASSERT_TRUE(r.rendered);
  EXPECT_GT(mask_at(r, 0, 5, 0), 200);
  EXPECT_EQ(mask_at(r, 0, 5, 2), 0);
  EXPECT_GT(mask_at(r, 0, -5, 2), 200);
  EXPECT_EQ(mask_at(r, 0, -5, 0), 0);
}

// spec/66 LGT-2: one draw holds up to 16 textures.
TEST_F(ShadowPassGlTest, CastersAndReceiversOfSeveralImagesShareADraw) {
  int owners[8] = {};
  genie::shadow_layer layer;
  layer.view = test_view();
  for (int i = 0; i < 4; ++i) {
    const float x = -30.0f + 20.0f * float(i);
    genie::shadow_caster caster = caster_at({x, -20}, &owners[i]);
    caster.albedo = renderer_->create_solid_texture(255, 255, 255, static_cast<uint8_t>(255 - 40 * i));
    layer.casters.push_back(caster);
    genie::shadow_receiver wall;
    wall.owner = &owners[4 + i];
    wall.world.tx = x;
    wall.local = {{-8, -20}, {8, 0}};
    wall.uv_max = {1, 1};
    wall.albedo = renderer_->create_solid_texture(255, 255, 255, static_cast<uint8_t>(250 - 30 * i));
    layer.cells.push_back(wall);
  }
  genie::shadow_light low = sun();
  low.desc.elevation = 0.17f; // reaches the walls
  const auto draw = [&](int slots, int& draws) {
    genie::shadow_pass_params p = params();
    p.texture_slots = slots;
    const auto r = genie::render_shadow_pass(*renderer_, {layer}, {low}, p);
    draws = r.draws;
    std::vector<uint8_t> rgba;
    EXPECT_TRUE(renderer_->read_gpu_target(r.mask_group, 0, rgba));
    return rgba;
  };
  int shared = 0, single = 0;
  const std::vector<uint8_t> batched = draw(16, shared);
  EXPECT_TRUE(batched == draw(2, single)) << "the slots must not change the mask";
  EXPECT_GT(*std::max_element(batched.begin(), batched.end()), 100);
  EXPECT_EQ(shared, 3) << "floor stamps, erases, receiver stamps";
  EXPECT_EQ(single, 8) << "a caster and its receiver at least: 2 + 2 + 4";
}

TEST_F(ShadowPassGlTest, NoShadowPassWithoutLightsOrCasters) {
  genie::shadow_layer layer;
  layer.view = test_view();
  EXPECT_FALSE(genie::render_shadow_pass(*renderer_, {layer}, {sun()}, params()).rendered);
  int owner = 0;
  layer.casters.push_back(caster_at({0, 0}, &owner));
  EXPECT_FALSE(genie::render_shadow_pass(*renderer_, {layer}, {}, params()).rendered);
  auto off = params();
  off.quality = genie::shadow_quality::Off;
  EXPECT_FALSE(genie::render_shadow_pass(*renderer_, {layer}, {sun()}, off).rendered);
}

// -- The lighting shader samples the mask -------------------------------------

namespace {

struct test_light {
  float pos[4];
  float dir[4];
  float color_intensity[4];
  float range;
  int32_t light_type;
  float pad[2];
  float occ[4];   // row + 1, strength, source size, reach (spec/50)
  float occ_a[4]; // directional frame origin, travel
  float occ_b[4]; // directional s_min, s_max
};
struct test_lighting_uniforms {
  float camera[4];
  float viewport[4];
  int32_t light_count[4]; // x = count, y = occlusion row length, z = taps
  float ground[4] = {1.0f, 0.0f, 0.0f, 0.0f}; // x = ground foreshortening (spec/61)
  test_light lights[16];
};
static_assert(sizeof(test_lighting_uniforms) == 64 + 16 * 112, "mirrors gpu_lighting_uniforms");

struct fullscreen_vertex {
  float x, y, u, v;
};

/// Lights one white pixel with a point light that has shadow channel 0 and
/// returns its red value for a mask texel of @p mask_r.
int lit_red_with_mask(genie::sdl3_gl_renderer& renderer, uint8_t mask_r, float strength, float light_y = 0.0f,
    bool upright = false, bool directional = false, float perspective = 0.0f, int row = 4, float light_x = 0.0f,
    float light_height = 40.0f, float light_range = 200.0f, const uint8_t* occlusion_texel = nullptr,
    float occlusion_strength = 1.0f, bool directional_occ = false, uint8_t facing_height = 32,
    uint8_t upright_code = 255, float backlight = 0.0f) {
  genie::gpu_pipeline_desc desc;
  desc.vertex_shader.glsl_desktop_source = std::string(genie::gl_gbuffer_shaders::kLightingVertSrc);
  desc.fragment_shader.glsl_desktop_source = std::string(genie::gl_gbuffer_shaders::kLightingFragSrc);
  desc.fragment_shader.sampler_count = 5;
  desc.fragment_shader.uniform_buffer_size = sizeof(test_lighting_uniforms);
  desc.vertex_layout = {{genie::gpu_vertex_attr::format::float2, 0}, {genie::gpu_vertex_attr::format::float2, 8}};
  desc.vertex_stride = sizeof(fullscreen_vertex);
  desc.color_target_count = 1;
  genie::gpu_pipeline_id pipeline = renderer.create_gpu_pipeline(desc);

  test_lighting_uniforms u{};
  u.camera[2] = 1.0f;
  u.camera[3] = perspective; // ground perspective strength (spec/49)
  u.ground[3] = backlight;
  u.viewport[0] = u.viewport[1] = 8.0f;
  u.light_count[0] = 1;
  u.lights[0].pos[0] = light_x;
  u.lights[0].pos[2] = light_height;
  u.lights[0].pos[3] = 0.0f;  // shadow channel 0
  u.lights[0].dir[3] = strength;
  u.lights[0].color_intensity[0] = u.lights[0].color_intensity[1] = u.lights[0].color_intensity[2] = 1.0f;
  u.lights[0].color_intensity[3] = 1.0f;
  u.lights[0].range = light_range;
  u.lights[0].light_type = directional ? 1 : 0;
  u.lights[0].pos[1] = light_y;
  if (directional) {
    // Travels along +/-y at 45 degrees; a negative light_y means "from the top".
    u.lights[0].dir[1] = light_y < 0 ? 0.7071f : -0.7071f;
    u.lights[0].dir[2] = 0.7071f;
  }

  ImTextureID occlusion_map = renderer.create_solid_texture(255, 255, 255, 255); // no hit
  if (occlusion_texel) {
    // A one-sample row: the whole circle (or the whole lateral range) is that texel.
    occlusion_map = renderer.create_solid_texture(
        occlusion_texel[0], occlusion_texel[1], occlusion_texel[2], occlusion_texel[3]);
    u.light_count[1] = 1;
    u.light_count[2] = 1;
    u.lights[0].occ[0] = 1.0f;
    u.lights[0].occ[1] = occlusion_strength;
    u.lights[0].occ[3] = 100.0f;
    if (directional_occ) {
      // Travel +y from a start line at y = -50, lateral range x in [-50, 50].
      u.lights[0].occ_a[1] = -50.0f;
      u.lights[0].occ_a[3] = 1.0f;
      u.lights[0].occ_b[0] = -50.0f;
      u.lights[0].occ_b[1] = 50.0f;
    }
  }

  genie::gpu_pass_desc pass{8, 8, 1};
  pass.slot = 7;
  genie::gpu_target_group target = renderer.begin_gpu_pass(pass);
  static constexpr fullscreen_vertex kQuad[4] = {{-1, -1, 0, 0}, {1, -1, 1, 0}, {1, 1, 1, 1}, {-1, 1, 0, 1}};
  static constexpr uint16_t kIdx[6] = {0, 1, 2, 0, 2, 3};
  renderer.draw_gpu(pipeline, kQuad, 4, kIdx, 6,
      {renderer.create_solid_texture(255, 255, 255, 255), renderer.create_solid_texture(128, 128, 0, 255),
          renderer.create_solid_texture(mask_r, 0, 0, 0),
          renderer.create_solid_texture(facing_height, upright ? upright_code : 0, 0, 255), // 32 -> height 0
          occlusion_map},
      &u, sizeof(u));
  renderer.end_gpu_pass();
  std::vector<uint8_t> rgba;
  EXPECT_TRUE(renderer.read_gpu_target(target, 0, rgba));
  return rgba.empty() ? -1 : rgba[(static_cast<size_t>(row) * 8 + 4) * 4];
}

/// The red value (0-255) a white pixel at (@p sp_x, @p sp_y) world units
/// from the camera gets from a point light at ground (@p lx, @p ly): its
/// normal is flat, so it is `height / dist * (1 - dist / range)`.
int expected_red(float wx, float wy, float lx, float ly, float h, float range) {
  const float dist = std::sqrt((lx - wx) * (lx - wx) + (ly - wy) * (ly - wy) + h * h);
  return static_cast<int>(255.0f * (h / dist) * std::max(0.0f, 1.0f - dist / range));
}

} // namespace

TEST_F(ShadowPassGlTest, LightingShaderReconstructsGroundPositionsUnderPerspective) {
  // 8x8 view, zoom 1, strength 0.5: the bottom row (screen offset 3.5 below
  // the centre) is ground at 3.5 / (1 + 0.5 * 2 / 8 * 3.5) = 2.435, not 3.5
  // (the ground inverse, spec/49 section 2). A tight light at that spot
  // distinguishes the two.
  const float s = 0.5f, k = s * 2.0f / 8.0f;
  const float sy = 3.5f, sx = 0.5f;
  const float w = 1.0f / (1.0f + k * sy);
  const int tilted = lit_red_with_mask(*renderer_, 0, 1.0f, sy * w, false, false, s, 7, sx * w, 1.0f, 6.0f);
  EXPECT_NEAR(tilted, expected_red(sx * w, sy * w, sx * w, sy * w, 1.0f, 6.0f), 4); // light straight above
  // The same light and pixel without perspective: the pixel is farther away.
  const int flat = lit_red_with_mask(*renderer_, 0, 1.0f, sy * w, false, false, 0.0f, 7, sx * w, 1.0f, 6.0f);
  EXPECT_NEAR(flat, expected_red(sx, sy, sx * w, sy * w, 1.0f, 6.0f), 4);
  EXPECT_GT(tilted, flat + 20);
}

TEST_F(ShadowPassGlTest, LightingShaderScalesAShadowLightByTheMask) {
  const int lit = lit_red_with_mask(*renderer_, 0, 1.0f);
  const int shadowed = lit_red_with_mask(*renderer_, 255, 1.0f);
  const int half = lit_red_with_mask(*renderer_, 255, 0.5f);
  EXPECT_GT(lit, 150);           // the point light lights the pixel
  EXPECT_EQ(shadowed, 0);        // mask 1, strength 1: the light is gone
  EXPECT_NEAR(half, lit / 2, 6); // strength 0.5 removes half of it
}

TEST_F(ShadowPassGlTest, LightingShaderBlocksALightBehindAnOccluder) {
  // Row texel: enter = exit = 10 of reach 100 (0x1999); a point light 20 units
  // above the pixel (y = -20) is blocked beyond 10 units, not within 30.
  const uint8_t wall_at_10[4] = {0x19, 0x99, 0x19, 0x99};
  const uint8_t wall_at_30[4] = {0x4C, 0xCC, 0x4C, 0xCC};
  const uint8_t none[4] = {255, 255, 255, 255};
  auto red = [&](const uint8_t* texel, float strength = 1.0f) {
    return lit_red_with_mask(*renderer_, 0, 0.0f, -20.0f, false, false, 0.0f, 4, 0.0f, 40.0f, 200.0f, texel, strength);
  };
  const int open = red(none);
  EXPECT_GT(open, 100);
  EXPECT_EQ(red(wall_at_10), 0);
  EXPECT_EQ(red(wall_at_30), open); // a wall 30 units out lies beyond the pixel (20.5 away)
  EXPECT_NEAR(red(wall_at_10, 0.5f), open / 2, 6);
}

TEST_F(ShadowPassGlTest, AnUprightPixelLooksUpTheOcclusionMapAtItsBaseNotAtTheScreenPoint) {
  // The wall starts 60 units from a light at y = 100. The pixel is drawn at
  // y ~ 0.5 (99.5 units away) but stands 64 units lower down the ground, at
  // y ~ 64.5 (35.5 units away): an upright card is lit by what reaches its
  // base, a flat decal at the same place by what reaches that point.
  const uint8_t wall_at_60[4] = {0x99, 0x99, 0x99, 0x99}; // 0.6 of reach 100
  auto red = [&](bool upright) {
    return lit_red_with_mask(*renderer_, 0, 0.0f, 100.0f, upright, false, 0.0f, 4, 0.0f, 40.0f, 200.0f, wall_at_60,
        1.0f, false, /*facing_height=*/64);
  };
  EXPECT_EQ(red(false), 0);
  EXPECT_GT(red(true), 5);
}

TEST_F(ShadowPassGlTest, LightingShaderBlocksADirectionalLightBehindAnOccluder) {
  const uint8_t wall_at_10[4] = {0x19, 0x99, 0x19, 0x99}; // 10 units past the start line (y = -50 + 10)
  const uint8_t none[4] = {255, 255, 255, 255};
  auto red = [&](const uint8_t* texel) {
    // A directional light travelling +y (light_y < 0 means "from the top").
    return lit_red_with_mask(*renderer_, 0, 0.0f, -1.0f, false, true, 0.0f, 4, 0.0f, 40.0f, 200.0f, texel, 1.0f, true);
  };
  EXPECT_GT(red(none), 50);
  EXPECT_EQ(red(wall_at_10), 0);
}

TEST_F(ShadowPassGlTest, ALightBehindAWallDoesNotLightIt) {
  // The pixel stands at y ~ 0.5; y = -30 is up the screen (behind), +30 in front.
  for (bool directional : {false, true}) {
    EXPECT_EQ(lit_red_with_mask(*renderer_, 0, 1.0f, -30.0f, true, directional), 0);
    EXPECT_GT(lit_red_with_mask(*renderer_, 0, 1.0f, 30.0f, true, directional), 50);
    // Floor and flat decals are lit from every side.
    EXPECT_GT(lit_red_with_mask(*renderer_, 0, 1.0f, -30.0f, false, directional), 50);
  }
}

TEST_F(ShadowPassGlTest, ALightBehindAStandingSpriteLightsItFaintly) {
  const auto red = [&](uint8_t code, float light_y, bool directional, float backlight) {
    return lit_red_with_mask(*renderer_, 0, 1.0f, light_y, code != 0, directional, 0.0f, 4, 0.0f, 40.0f, 200.0f,
        nullptr, 1.0f, false, 32, code, backlight);
  };
  for (bool directional : {false, true}) {
    const int floor = red(0, -30.0f, directional, 0.2f);
    for (const uint8_t code : {251, 254}) { // alone, and judged at its own occluder
      EXPECT_NEAR(red(code, -30.0f, directional, 0.2f), 0.2f * static_cast<float>(floor), 3.0f);
      EXPECT_EQ(red(code, -30.0f, directional, 0.0f), 0);
      EXPECT_EQ(red(code, 30.0f, directional, 0.2f), red(255, 30.0f, directional, 0.0f));
    }
    for (const uint8_t code : {255, 64}) // a wall, a block's face
      EXPECT_EQ(red(code, -30.0f, directional, 0.2f), 0);
  }
}

// ── Tile cards (DESIGN 5.3; no GPU needed) ───────────────────────────────────

namespace {

std::shared_ptr<genie::tilemap_component> upright_map(bool casts, float shadow_height = 0.0f) {
  genie::register_engine_classes();
  auto map = bdg::bison::dynamic::instantiate<genie::tile_sprite_component>(
      bdg::bison::key_t{"genie"}, bdg::bison::key_t{"TileSpriteComponent"});
  (*map)[bdg::bison::key_t{"cast_shadows"}] = casts;
  (*map)[bdg::bison::key_t{"sort_per_tile"}] = true;
  (*map)[bdg::bison::key_t{"shadow_height"}] = shadow_height;
  return map;
}

} // namespace

TEST(TileShadowCards, ATileStandsOnTheBottomCentreOfItsImage) {
  auto map = upright_map(true);
  int owner = 0;
  // A 16x32 image over cell (1, 2) of a 16-unit grid, map moved by (100, 0).
  const genie::rect local{{16, 16}, {32, 48}};
  genie::transform2d world;
  world.tx = 100.0f;
  genie::shadow_caster c;
  ASSERT_TRUE(genie::make_tile_shadow_caster(*map, {1, 2}, local, world, &owner, {0, 0}, {1, 1}, {}, c));
  EXPECT_FLOAT_EQ(c.base.x, 124.0f);
  EXPECT_FLOAT_EQ(c.base.y, 48.0f);
  EXPECT_FLOAT_EQ(c.u0, -8.0f);
  EXPECT_FLOAT_EQ(c.u1, 8.0f);
  EXPECT_FLOAT_EQ(c.z_bottom, 0.0f);
  EXPECT_FLOAT_EQ(c.z_top, 32.0f);
  EXPECT_EQ(c.part, genie::tile_shadow_part({1, 2}));

  const genie::shadow_receiver r =
      genie::make_tile_shadow_receiver(*map, {1, 2}, local, world, &owner, {0, 0}, {1, 1}, {});
  EXPECT_FALSE(r.flat);
  EXPECT_EQ(r.part, c.part); // its own card: never shadows itself
  EXPECT_FLOAT_EQ(r.world.ty, 48.0f); // card plane at the tile's base
  EXPECT_FLOAT_EQ(r.local.min.y, -32.0f);
  EXPECT_FLOAT_EQ(r.local.max.y, 0.0f);
  EXPECT_TRUE(genie::shadow_receiver_matters(r));
}

TEST(TileShadowCards, ShadowHeightStretchesEveryTileAndFlatOrOffDoesNotCast) {
  int owner = 0;
  const genie::rect local{{0, 0}, {16, 16}};
  genie::shadow_caster c;
  ASSERT_TRUE(genie::make_tile_shadow_caster(*upright_map(true, 40.0f), {0, 0}, local, {}, &owner, {0, 0}, {1, 1}, {}, c));
  EXPECT_FLOAT_EQ(c.z_top, 40.0f);
  EXPECT_FALSE(genie::make_tile_shadow_caster(*upright_map(false), {0, 0}, local, {}, &owner, {0, 0}, {1, 1}, {}, c));
  // A plain tilemap is flat floor.
  auto flat = bdg::bison::dynamic::instantiate<genie::tilemap_component>(
      bdg::bison::key_t{"genie"}, bdg::bison::key_t{"TilemapComponent"});
  (*flat)[bdg::bison::key_t{"cast_shadows"}] = true;
  EXPECT_FALSE(genie::make_tile_shadow_caster(*flat, {0, 0}, local, {}, &owner, {0, 0}, {1, 1}, {}, c));
  // A receiving floor tile needs no record; one that opts out does.
  genie::shadow_receiver r = genie::make_tile_shadow_receiver(*flat, {0, 0}, local, {}, &owner, {0, 0}, {1, 1}, {});
  EXPECT_FALSE(genie::shadow_receiver_matters(r));
  (*flat)[bdg::bison::key_t{"receive_shadows"}] = false;
  r = genie::make_tile_shadow_receiver(*flat, {0, 0}, local, {}, &owner, {0, 0}, {1, 1}, {});
  EXPECT_TRUE(genie::shadow_receiver_matters(r));
}

TEST(TileShadowCards, EveryTileHasItsOwnNonZeroPart) {
  EXPECT_NE(genie::tile_shadow_part({0, 0}), 0u);
  EXPECT_NE(genie::tile_shadow_part({-1, -1}), 0u);
  EXPECT_NE(genie::tile_shadow_part({0, 1}), genie::tile_shadow_part({1, 0}));
  EXPECT_NE(genie::tile_shadow_part({-1, 0}), genie::tile_shadow_part({0, -1}));
}
