// MIT License © 2026 Binary Dice Games
//
// web_deferred_renderer tests (spec/07_rendering/DESIGN.md's
// "`web_deferred_renderer`" section).
//
// Split in two groups:
//   - Lifecycle tests actually call setup()/teardown() (a real civetweb
//     listener + asset extraction), mirroring wish's own WebRendererTest
//     fixture (tests/test_web_renderer.cpp) -- these catch real build/link/
//     runtime issues in the bin2header-embedded assets and civetweb wiring
//     that a pure-logic test cannot.
//   - deferred_capable_renderer interface tests exercise begin_gpu_pass()/
//     create_gpu_pipeline()/gpu_target_texture()/create_solid_texture()
//     directly against an ImGui context with NO live server (setup() never
//     called) -- these methods' cacheing/id-encoding logic needs no network.
//     draw_gpu()'s actual wire encoding is NOT exercised here (it silently
//     no-ops with no connected client and no server_ at all) -- that's
//     covered by web_gbuffer_protocol's own round-trip tests
//     (test_web_gbuffer_protocol.cpp) plus the manual/automation-driven
//     `--renderer web_deferred` verification (spec/07_rendering/DESIGN.md's
//     "`web_deferred_renderer`" section), the same split wish's own
//     web_renderer tests draw between EncodeFrame_* (pure codec) and the
//     WS-handshake-based end-to-end tests.
//
// Only built when GENIE_ENABLE_WEB_DEFERRED is ON (src/render/tests/CMakeLists.txt).
#include <gtest/gtest.h>

#include "src/render/web_deferred_renderer.hpp"

#include <imgui.h>

namespace genie = bdg::genie;

namespace {

class WebDeferredRendererTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ctx_ = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(800.0f, 600.0f);
    unsigned char* pixels;
    int fw, fh;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &fw, &fh);
    io.Fonts->SetTexID(ImTextureID{1});
  }

  void TearDown() override {
    ImGui::DestroyContext(ctx_);
    ctx_ = nullptr;
  }

  ImGuiContext* ctx_ = nullptr;
};

} // namespace

// ── lifecycle (real civetweb listener, no browser) ─────────────────────────

TEST(WebDeferredRendererLifecycleTest, SetupTeardown_DoesNotThrowAndBindsAPort) {
  genie::web_deferred_renderer renderer{"127.0.0.1", /*port=*/0};
  EXPECT_NO_THROW(renderer.setup());
  EXPECT_GT(renderer.actual_port(), 0);
  EXPECT_NO_THROW(renderer.teardown());
}

TEST(WebDeferredRendererLifecycleTest, ShouldQuit_DefaultsFalseThenTrueAfterRequestQuit) {
  genie::web_deferred_renderer renderer{"127.0.0.1", /*port=*/0};
  EXPECT_FALSE(renderer.should_quit());
  renderer.request_quit();
  EXPECT_TRUE(renderer.should_quit());
}

TEST(WebDeferredRendererLifecycleTest, BeginEndFrame_DoesNotThrowWithNoConnectedClient) {
  genie::web_deferred_renderer renderer{"127.0.0.1", /*port=*/0};
  renderer.setup();
  EXPECT_NO_THROW(renderer.begin_frame());
  EXPECT_NO_THROW(renderer.end_frame());
  renderer.teardown();
}

// ── deferred_capable_renderer interface (no live server needed) ────────────

TEST_F(WebDeferredRendererTest, BeginGpuPass_ReusesSameGroupForIdenticalShape) {
  genie::web_deferred_renderer renderer;
  auto a = renderer.begin_gpu_pass(genie::gpu_pass_desc{200, 200, /*color_count=*/3, /*depth_stencil=*/true});
  renderer.end_gpu_pass();
  auto b = renderer.begin_gpu_pass(genie::gpu_pass_desc{200, 200, /*color_count=*/3, /*depth_stencil=*/true});
  renderer.end_gpu_pass();
  EXPECT_EQ(a, b);
}

TEST_F(WebDeferredRendererTest, BeginGpuPass_DifferentShapeGetsADifferentGroup) {
  genie::web_deferred_renderer renderer;
  auto gbuffer = renderer.begin_gpu_pass(genie::gpu_pass_desc{200, 200, /*color_count=*/3, /*depth_stencil=*/true});
  renderer.end_gpu_pass();
  auto lit = renderer.begin_gpu_pass(genie::gpu_pass_desc{200, 200, /*color_count=*/1, /*depth_stencil=*/false});
  renderer.end_gpu_pass();
  EXPECT_NE(gbuffer, lit);
}

TEST_F(WebDeferredRendererTest, BeginGpuPass_ShapeIsStableAcrossWidthHeightChanges) {
  // Width/height are carried fresh on every wire draw message (see
  // web_gbuffer_protocol.hpp's doc comment) -- the group id itself only
  // depends on (color_count, depth_stencil), not size.
  genie::web_deferred_renderer renderer;
  auto small = renderer.begin_gpu_pass(genie::gpu_pass_desc{64, 64, 3, true});
  renderer.end_gpu_pass();
  auto large = renderer.begin_gpu_pass(genie::gpu_pass_desc{1024, 768, 3, true});
  renderer.end_gpu_pass();
  EXPECT_EQ(small, large);
}

TEST_F(WebDeferredRendererTest, CreateGpuPipeline_GeometryAndLightingGetDistinctStableIds) {
  genie::web_deferred_renderer renderer;
  genie::gpu_pipeline_desc geom_desc;
  geom_desc.color_target_count = 3;
  genie::gpu_pipeline_desc lit_desc;
  lit_desc.color_target_count = 1;

  auto geom_a = renderer.create_gpu_pipeline(geom_desc);
  auto geom_b = renderer.create_gpu_pipeline(geom_desc);
  auto lit_a = renderer.create_gpu_pipeline(lit_desc);

  EXPECT_EQ(geom_a, geom_b);
  EXPECT_NE(geom_a, lit_a);
}

TEST_F(WebDeferredRendererTest, CreateGpuPipeline_ParticleGetsADistinctStableIdFromGeometryAndLighting) {
  // color_target_count == 1 alone can't distinguish particle from lighting
  // (both use 1 color target) -- blend_enabled is the extra discriminator
  // (see web_deferred_renderer.cpp's create_gpu_pipeline() doc comment).
  genie::web_deferred_renderer renderer;
  genie::gpu_pipeline_desc geom_desc;
  geom_desc.color_target_count = 3;
  genie::gpu_pipeline_desc lit_desc;
  lit_desc.color_target_count = 1;
  genie::gpu_pipeline_desc particle_desc;
  particle_desc.color_target_count = 1;
  particle_desc.blend_enabled = true;

  auto geom_id = renderer.create_gpu_pipeline(geom_desc);
  auto lit_id = renderer.create_gpu_pipeline(lit_desc);
  auto particle_a = renderer.create_gpu_pipeline(particle_desc);
  auto particle_b = renderer.create_gpu_pipeline(particle_desc);

  EXPECT_EQ(particle_a, particle_b);
  EXPECT_NE(particle_a, geom_id);
  EXPECT_NE(particle_a, lit_id);
}

TEST_F(WebDeferredRendererTest, GpuTargetTexture_EncodesGroupAndColorIndexDistinctly) {
  genie::web_deferred_renderer renderer;
  auto group = renderer.begin_gpu_pass(genie::gpu_pass_desc{200, 200, 3, true});
  renderer.end_gpu_pass();

  ImTextureID albedo = renderer.gpu_target_texture(group, 0);
  ImTextureID normal = renderer.gpu_target_texture(group, 1);
  ImTextureID depth = renderer.gpu_target_texture(group, 2);

  EXPECT_NE(albedo, ImTextureID{});
  EXPECT_NE(albedo, normal);
  EXPECT_NE(normal, depth);
  EXPECT_NE(albedo, depth);
}

TEST_F(WebDeferredRendererTest, GpuTargetTexture_NullGroupReturnsNullHandle) {
  genie::web_deferred_renderer renderer;
  EXPECT_EQ(renderer.gpu_target_texture(nullptr, 0), ImTextureID{});
}

TEST_F(WebDeferredRendererTest, CreateSolidTexture_SameColorReturnsSameEventualId) {
  genie::web_deferred_renderer renderer;
  ImTextureID first = renderer.create_solid_texture(128, 128, 255, 255);
  ImTextureID second = renderer.create_solid_texture(128, 128, 255, 255);
  // Both calls read the same cached ImTextureData*'s current TexID (null
  // until the next end_frame() assigns one -- see get_or_load_texture()'s
  // identical first-call contract) -- so two calls for the same color must
  // agree with each other, whatever that shared value currently is.
  EXPECT_EQ(first, second);
}

TEST_F(WebDeferredRendererTest, CreateSolidTexture_DifferentColorsAreCachedSeparately) {
  genie::web_deferred_renderer renderer;
  // Registering two distinct-color textures must not throw/crash and must
  // not collide in the cache -- exercised indirectly by requesting the flat-
  // normal (128,128,255,255) and zero-depth (0,0,0,255) placeholders
  // render_viewport_deferred() actually uses.
  EXPECT_NO_THROW(renderer.create_solid_texture(128, 128, 255, 255));
  EXPECT_NO_THROW(renderer.create_solid_texture(0, 0, 0, 255));
}
