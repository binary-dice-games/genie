// MIT License © 2026 Binary Dice Games
//
// sdl3_gl_renderer tests (spec/07_rendering/DESIGN.md's "`sdl3_gl_renderer`"
// section).
//
// There is no context-free unit-test tier available here: every
// deferred_capable_renderer method on this backend makes real OpenGL calls
// against a current GL context.
// sdl3_gpu_renderer has the identical problem and has zero existing tests
// for the same reason -- this repo has no established context-dependent
// renderer-backend test pattern yet.
//
// So this file is lifecycle-smoke-tests only: a real setup()/teardown() and
// one begin_frame()/end_frame() cycle, guarded with GTEST_SKIP() rather than
// a hard failure if no usable OpenGL context is available in the running
// environment (e.g. a headless CI container with no GPU/software-GL stack)
// -- this keeps the suite safe to run by default (GENIE_ENABLE_SDL3_GL is ON
// by default) without requiring every CI machine to have real GL support.
//
// Only built when GENIE_ENABLE_SDL3_GL is ON (src/render/tests/CMakeLists.txt).
#include <gtest/gtest.h>

#include "src/render/png_encode.hpp"
#include "src/render/sdl3_gl_renderer.hpp"

#include <stdexcept>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <vector>

namespace genie = bdg::genie;

TEST(Sdl3GlRendererLifecycleTest, SetupTeardown_DoesNotThrow) {
  genie::sdl3_gl_renderer renderer{"sdl3_gl_renderer test", 320, 240, 16};
  try {
    renderer.setup();
  } catch (const std::exception& e) {
    GTEST_SKIP() << "No usable OpenGL context in this environment: " << e.what();
  }

  EXPECT_FALSE(renderer.should_quit());
  EXPECT_NO_THROW(renderer.begin_frame());
  EXPECT_NO_THROW(renderer.end_frame());
  EXPECT_NO_THROW(renderer.teardown());
}

TEST(Sdl3GlRendererLifecycleTest, PollEvents_DoesNotThrowWithNoWindowEvents) {
  genie::sdl3_gl_renderer renderer{"sdl3_gl_renderer test", 320, 240, 16};
  try {
    renderer.setup();
  } catch (const std::exception& e) {
    GTEST_SKIP() << "No usable OpenGL context in this environment: " << e.what();
  }

  EXPECT_NO_THROW(renderer.poll_events());
  EXPECT_FALSE(renderer.should_quit());
  renderer.teardown();
}

// ── No depth buffer (spec/28_unified_deferred_rendering step 4) ─────────────

TEST(Sdl3GlRendererLifecycleTest, GeometryPassHasNoDepthAttachmentOrDepthTest) {
  genie::sdl3_gl_renderer renderer{"sdl3_gl_renderer test", 320, 240, 16};
  try {
    renderer.setup();
  } catch (const std::exception& e) {
    GTEST_SKIP() << "No usable OpenGL context in this environment: " << e.what();
  }
  auto get_attachment = reinterpret_cast<PFNGLGETFRAMEBUFFERATTACHMENTPARAMETERIVPROC>(
      SDL_GL_GetProcAddress("glGetFramebufferAttachmentParameteriv"));
  ASSERT_NE(get_attachment, nullptr);

  renderer.begin_frame();
  renderer.begin_gpu_pass(genie::gpu_pass_desc{64, 64, /*color_count=*/2});
  GLint depth_type = -1;
  get_attachment(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &depth_type);
  EXPECT_EQ(depth_type, GL_NONE);
  GLint color1_type = -1;
  get_attachment(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &color1_type);
  EXPECT_EQ(color1_type, GL_TEXTURE);

  // Any pipeline draws with the depth test off.
  genie::gpu_pipeline_desc desc;
  desc.vertex_shader.glsl_desktop_source = R"GLSL(#version 330 core
layout(location = 0) in vec2 in_position;
void main() { gl_Position = vec4(in_position, 0.0, 1.0); }
)GLSL";
  desc.fragment_shader.glsl_desktop_source = R"GLSL(#version 330 core
layout(location = 0) out vec4 out_a;
layout(location = 1) out vec4 out_b;
void main() { out_a = vec4(1.0); out_b = vec4(1.0); }
)GLSL";
  desc.vertex_layout = {{genie::gpu_vertex_attr::format::float2, 0}};
  desc.vertex_stride = 2 * sizeof(float);
  desc.color_target_count = 2;
  genie::gpu_pipeline_id pipeline = nullptr;
  try {
    pipeline = renderer.create_gpu_pipeline(desc);
  } catch (const std::exception& e) {
    renderer.end_gpu_pass();
    renderer.end_frame();
    renderer.teardown();
    GTEST_SKIP() << "GLSL 3.30 unavailable (GLES profile?): " << e.what();
  }
  const float verts[] = {-1.0f, -1.0f, 1.0f, -1.0f, 1.0f, 1.0f};
  const uint16_t indices[] = {0, 1, 2};
  glEnable(GL_DEPTH_TEST); // stale state a previous draw might have left
  renderer.draw_gpu(pipeline, verts, 3, indices, 3, {});
  EXPECT_EQ(glIsEnabled(GL_DEPTH_TEST), GL_FALSE);
  renderer.end_gpu_pass();
  renderer.end_frame();
  renderer.teardown();
}

// ── G-buffer blending (spec/28_unified_deferred_rendering step 5) ──────────

TEST(Sdl3GlRendererLifecycleTest, GeometryBlendIsSeparateColorAndAlpha) {
  // Both targets blend colour by (src_alpha, 1 - src_alpha) and alpha by
  // (1, 1 - src_alpha): over a cleared target that leaves coverage-weighted
  // colour and the "over" coverage, on every MRT attachment.
  genie::sdl3_gl_renderer renderer{"sdl3_gl_renderer test", 320, 240, 16};
  try {
    renderer.setup();
  } catch (const std::exception& e) {
    GTEST_SKIP() << "No usable OpenGL context in this environment: " << e.what();
  }
  using read_buffer_fn = void (*)(GLenum);
  using read_pixels_fn = void (*)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*);
  auto read_buffer = reinterpret_cast<read_buffer_fn>(SDL_GL_GetProcAddress("glReadBuffer"));
  auto read_pixels = reinterpret_cast<read_pixels_fn>(SDL_GL_GetProcAddress("glReadPixels"));
  ASSERT_NE(read_buffer, nullptr);
  ASSERT_NE(read_pixels, nullptr);

  renderer.begin_frame();
  renderer.begin_gpu_pass(genie::gpu_pass_desc{8, 8, /*color_count=*/2});
  genie::gpu_pipeline_desc desc;
  desc.vertex_shader.glsl_desktop_source = R"GLSL(#version 330 core
layout(location = 0) in vec2 in_position;
layout(location = 1) in vec4 in_color;
out vec4 v_color;
void main() { v_color = in_color; gl_Position = vec4(in_position, 0.0, 1.0); }
)GLSL";
  desc.fragment_shader.glsl_desktop_source = R"GLSL(#version 330 core
in vec4 v_color;
layout(location = 0) out vec4 out_a;
layout(location = 1) out vec4 out_b;
void main() { out_a = v_color; out_b = v_color; }
)GLSL";
  desc.vertex_layout = {{genie::gpu_vertex_attr::format::float2, 0},
      {genie::gpu_vertex_attr::format::float4, 2 * sizeof(float)}};
  desc.vertex_stride = 6 * sizeof(float);
  desc.color_target_count = 2;
  desc.blend_mode = genie::gpu_blend_mode::Over;
  genie::gpu_pipeline_id pipeline = nullptr;
  try {
    pipeline = renderer.create_gpu_pipeline(desc);
  } catch (const std::exception& e) {
    renderer.end_gpu_pass();
    renderer.end_frame();
    renderer.teardown();
    GTEST_SKIP() << "GLSL 3.30 unavailable (GLES profile?): " << e.what();
  }
  // Opaque red over the left half, then 50% green over everything.
  const float red[] = {-1, -1, 1, 0, 0, 1, 0, -1, 1, 0, 0, 1, 0, 1, 1, 0, 0, 1, -1, 1, 1, 0, 0, 1};
  const float green[] = {-1, -1, 0, 1, 0, 0.5f, 1, -1, 0, 1, 0, 0.5f, 1, 1, 0, 1, 0, 0.5f, -1, 1, 0, 1, 0, 0.5f};
  const uint16_t quad[] = {0, 1, 2, 0, 2, 3};
  renderer.draw_gpu(pipeline, red, 4, quad, 6, {});
  renderer.draw_gpu(pipeline, green, 4, quad, 6, {});

  for (GLenum attachment : {GLenum(GL_COLOR_ATTACHMENT0), GLenum(GL_COLOR_ATTACHMENT1)}) {
    read_buffer(attachment);
    uint8_t left[4] = {}, right[4] = {};
    read_pixels(1, 4, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, left);
    read_pixels(6, 4, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, right);
    EXPECT_NEAR(left[0], 128, 2);  // red * (1 - 0.5)
    EXPECT_NEAR(left[1], 128, 2);  // green * 0.5
    EXPECT_NEAR(left[3], 255, 2);  // 0.5 + 1 * (1 - 0.5)
    EXPECT_NEAR(right[0], 0, 2);
    EXPECT_NEAR(right[1], 128, 2); // coverage-weighted green
    EXPECT_NEAR(right[3], 128, 2); // coverage 0.5
  }
  renderer.end_gpu_pass();
  renderer.end_frame();
  renderer.teardown();
}

// ── Offscreen readback (read_gpu_target) ────────────────────────────────────

TEST(Sdl3GlRendererLifecycleTest, StaleTextureIsReleasedOnceItsFileChanges) {
  genie::sdl3_gl_renderer r{"sdl3_gl_renderer test", 320, 240, 16};
  try {
    r.setup();
  } catch (const std::exception& e) {
    GTEST_SKIP() << "No usable OpenGL context in this environment: " << e.what();
  }
  const auto file = std::filesystem::temp_directory_path() / "genie_stale_texture.png";
  const std::vector<uint8_t> pixels(4 * 4 * 4, 255);
  auto write = [&](int size) {
    const auto png = genie::encode_png_rgba(pixels.data(), size, size, size * 4);
    std::ofstream(file, std::ios::binary | std::ios::trunc)
        .write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
  };
  write(4);
  const auto written = std::filesystem::last_write_time(file);
  ASSERT_NE(r.get_or_load_texture(file.string(), file.parent_path(), nullptr), ImTextureID{});

  r.release_stale_texture(file.string()); // unchanged: kept
  EXPECT_TRUE(r.has_cached_texture(file.string()));

  write(2);
  std::filesystem::last_write_time(file, written + std::chrono::seconds{2});
  r.release_stale_texture(file.string());
  EXPECT_FALSE(r.has_cached_texture(file.string()));
  EXPECT_NE(r.get_or_load_texture(file.string(), file.parent_path(), nullptr), ImTextureID{});

  r.teardown();
  std::filesystem::remove(file);
}

TEST(Sdl3GlRendererLifecycleTest, ReadGpuTargetReturnsTopRowFirst) {
  genie::sdl3_gl_renderer renderer{"sdl3_gl_renderer test", 320, 240, 16};
  try {
    renderer.setup();
  } catch (const std::exception& e) {
    GTEST_SKIP() << "No usable OpenGL context in this environment: " << e.what();
  }
  renderer.begin_frame();
  genie::gpu_target_group targets = renderer.begin_gpu_pass(genie::gpu_pass_desc{8, 4, /*color_count=*/1});
  genie::gpu_pipeline_desc desc;
  desc.vertex_shader.glsl_desktop_source = R"GLSL(#version 330 core
layout(location = 0) in vec2 in_position;
void main() { gl_Position = vec4(in_position, 0.0, 1.0); }
)GLSL";
  desc.fragment_shader.glsl_desktop_source = R"GLSL(#version 330 core
layout(location = 0) out vec4 out_a;
void main() { out_a = vec4(1.0, 0.0, 0.0, 1.0); }
)GLSL";
  desc.vertex_layout = {{genie::gpu_vertex_attr::format::float2, 0}};
  desc.vertex_stride = 2 * sizeof(float);
  genie::gpu_pipeline_id pipeline = nullptr;
  try {
    pipeline = renderer.create_gpu_pipeline(desc);
  } catch (const std::exception& e) {
    renderer.end_gpu_pass();
    renderer.end_frame();
    renderer.teardown();
    GTEST_SKIP() << "GLSL 3.30 unavailable (GLES profile?): " << e.what();
  }
  // NDC y in [-1, 0] only: the pipeline's "screen top" half (render-target
  // rows 0..1), see to_clip() in genie_ui_renderer.cpp.
  const float verts[] = {-1, -1, 1, -1, 1, 0, -1, 0};
  const uint16_t quad[] = {0, 1, 2, 0, 2, 3};
  renderer.draw_gpu(pipeline, verts, 4, quad, 6, {});
  renderer.end_gpu_pass();

  std::vector<uint8_t> rgba;
  ASSERT_TRUE(renderer.read_gpu_target(targets, 0, rgba));
  ASSERT_EQ(rgba.size(), 8u * 4u * 4u);
  EXPECT_EQ(rgba[0], 255);                 // first row, first pixel: red
  EXPECT_EQ(rgba[3], 255);
  EXPECT_EQ(rgba[(3 * 8 + 0) * 4 + 0], 0); // last row: cleared
  EXPECT_FALSE(renderer.read_gpu_target(targets, 5, rgba)); // no such attachment
  EXPECT_TRUE(rgba.empty());
  renderer.end_frame();
  renderer.teardown();
}

// ── Frame capture ──────────────────────────────────────────────────────────

TEST(Sdl3GlRendererLifecycleTest, FrameCaptureReportsOnlyViewsDrawnInThatFrame) {
  genie::sdl3_gl_renderer renderer{"sdl3_gl_renderer test", 320, 240, 16};
  try {
    renderer.setup();
  } catch (const std::exception& e) {
    GTEST_SKIP() << "No usable OpenGL context in this environment: " << e.what();
  }
  std::vector<genie::frame_capture> frames;
  const auto capture = [&] {
    renderer.request_frame_capture([&](const genie::frame_capture& f) { frames.push_back(f); });
  };

  renderer.begin_frame();
  renderer.mark_view_region(genie::captured_view::scene, {{0.0f, 0.0f, 0.5f, 1.0f}, {}});
  capture();
  renderer.end_frame();
  // The next frame draws no view: its capture must not reuse the old mark.
  renderer.begin_frame();
  capture();
  renderer.end_frame();
  renderer.teardown();

  ASSERT_EQ(frames.size(), 2u);
  ASSERT_GT(frames[0].width, 0u);
  ASSERT_EQ(frames[0].rgba.size(), size_t{frames[0].width} * frames[0].height * 4);
  EXPECT_EQ(frames[0].rgba[3], 255);
  ASSERT_TRUE(frames[0].scene.has_value());
  EXPECT_FLOAT_EQ(frames[0].scene->window[2], 0.5f);
  EXPECT_FALSE(frames[0].game.has_value());
  EXPECT_FALSE(frames[1].scene.has_value());
}

// ── automation ─────────────────────────────────────────────────────────────
//
// Only built when WISH_ENABLE_AUTOMATION is also ON (this file is compiled
// unconditionally under GENIE_ENABLE_SDL3_GL; the tests below no-op away via
// #ifdef otherwise). Mirrors extern/wish/tests/test_sdl3_automation.cpp's
// suite for wish::sdl3_renderer, adapted for sdl3_gl_renderer -- same
// GTEST_SKIP()-on-no-context fallback as the lifecycle tests above, since a
// real OpenGL context is just as unavailable in some CI environments as it
// is for those.
#ifdef WISH_AUTOMATION_ENABLED

#include <automation/automation_backend.hpp>
#include <context/context.hpp>
#include <server/registry.hpp>
#include <ui/ui_importer.hpp>

#include <nlohmann/json.hpp>

#include <chrono>
#include <thread>

using namespace bdg::bison;

namespace {

using bdg::wish::context;

// import_json() alone never assigns __wish_id -- mirrors
// wish's own test_automation_query.cpp/test_sdl3_automation.cpp helper.
void assign_wish_ids(bdg::wish::ui_tree& tree) {
  uint32_t next_id = 1;
  for (auto& [path, elem] : tree)
    (*elem)["__wish_id"_key] = bdg::bison::key_t{next_id++};
}

bool wait_for_activity(genie::sdl3_gl_renderer& renderer) {
  for (int i = 0; i < 50; ++i) {
    if (renderer.poll_events())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return false;
}

class Sdl3GlAutomationTest : public ::testing::Test {
 protected:
  static void SetUpTestSuite() {
    bdg::wish::register_all(); // DisplayName attributes for the "class" field
  }

  void SetUp() override {
    renderer_ = std::make_unique<genie::sdl3_gl_renderer>("sdl3_gl automation test", 320, 240, 16);
    try {
      renderer_->setup();
    } catch (const std::exception& e) {
      renderer_.reset();
      GTEST_SKIP() << "No usable OpenGL context in this environment: " << e.what();
    }
  }

  void TearDown() override {
    if (renderer_)
      renderer_->teardown();
    renderer_.reset();
  }

  std::unique_ptr<genie::sdl3_gl_renderer> renderer_;
};

} // namespace

TEST_F(Sdl3GlAutomationTest, AsAutomationBackendReturnsSelf) {
  EXPECT_EQ(
      renderer_->as_automation_backend(), static_cast<bdg::wish::automation::automation_backend*>(renderer_.get()));
}

TEST_F(Sdl3GlAutomationTest, QueryTreeIncludesRenderedButtonWithNonNullRect) {
  context ctx{"sdl3_gl_automation_test"_key};
  auto tree = bdg::wish::import_json(R"({"type":"Window","title":"T",
      "children":{"ok":{"type":"Button","label":"OK"}}})");
  assign_wish_ids(tree);
  ctx.ui_objects = std::move(tree);

  renderer_->begin_frame();
  renderer_->render_node(*ctx.ui_objects[""], ctx);
  renderer_->end_frame();

  auto fut = renderer_->query_tree(1, "");
  renderer_->service_automation_queries(ctx);
  auto j = nlohmann::json::parse(fut.get());
  EXPECT_EQ(j["request_id"], 1);

  bool found = false;
  for (auto& w : j["widgets"]) {
    if (w["path"] == "ok") {
      found = true;
      EXPECT_EQ(w["class"], "Button");
      EXPECT_FALSE(w["rect"].is_null());
    }
  }
  EXPECT_TRUE(found);
}

TEST_F(Sdl3GlAutomationTest, CaptureScreenshotReturnsNonEmptyPngBytes) {
  renderer_->begin_frame();
  auto fut = renderer_->capture_screenshot();
  renderer_->end_frame(); // drains the pending screenshot before swap

  auto png = fut.get();
  ASSERT_GE(png.size(), 8u);
  // PNG magic bytes: 0x89 'P' 'N' 'G' \r \n 0x1A \n
  EXPECT_EQ(png[0], 0x89);
  EXPECT_EQ(png[1], static_cast<uint8_t>('P'));
  EXPECT_EQ(png[2], static_cast<uint8_t>('N'));
  EXPECT_EQ(png[3], static_cast<uint8_t>('G'));
}

TEST_F(Sdl3GlAutomationTest, InjectMouseMoveRegistersAsPollEventsActivity) {
  renderer_->inject_mouse_move(10.0f, 20.0f);
  EXPECT_TRUE(wait_for_activity(*renderer_));
}

TEST_F(Sdl3GlAutomationTest, InjectMouseButtonRegistersAsPollEventsActivity) {
  renderer_->inject_mouse_button(0, true);
  EXPECT_TRUE(wait_for_activity(*renderer_));
}

TEST_F(Sdl3GlAutomationTest, InjectTextIsDrainedByBeginFrameWithoutThrowing) {
  renderer_->inject_text("hi");
  EXPECT_NO_THROW(renderer_->begin_frame());
  renderer_->end_frame();
}

#endif // WISH_AUTOMATION_ENABLED

// ── Post-processing primitives (spec/34_post_processing step 1) ────────────

#include "src/render/tests/persistent_target_tests.hpp"

namespace {

genie::gpu_pipeline_desc gl_test_pipeline(
    genie::test::test_pipeline kind, genie::gpu_target_format format, std::vector<genie::gpu_sampler_state> samplers) {
  genie::gpu_pipeline_desc desc;
  desc.vertex_shader.glsl_desktop_source = R"GLSL(#version 330 core
layout(location = 0) in vec2 in_position;
layout(location = 1) in vec2 in_uv;
out vec2 v_uv;
void main() { v_uv = in_uv; gl_Position = vec4(in_position, 0.0, 1.0); }
)GLSL";
  if (kind == genie::test::test_pipeline::color) {
    desc.fragment_shader.glsl_desktop_source = R"GLSL(#version 330 core
in vec2 v_uv;
layout(location = 0) out vec4 out_color;
layout(std140) uniform TestUniforms { vec4 color; vec4 params; };
void main() { out_color = color; }
)GLSL";
  } else {
    desc.fragment_shader.glsl_desktop_source = R"GLSL(#version 330 core
in vec2 v_uv;
layout(location = 0) out vec4 out_color;
uniform sampler2D source_tex;
layout(std140) uniform TestUniforms { vec4 color; vec4 params; };
void main() { out_color = texture(source_tex, v_uv + params.xy) * params.z; }
)GLSL";
    desc.fragment_shader.sampler_count = 1;
    desc.fragment_shader.glsl_sampler_names = {"source_tex"};
  }
  desc.fragment_shader.glsl_uniform_block = "TestUniforms";
  desc.fragment_shader.uniform_buffer_size = sizeof(genie::test::test_uniforms);
  desc.fragment_shader.samplers = std::move(samplers);
  desc.vertex_layout = {{genie::gpu_vertex_attr::format::float2, 0}, {genie::gpu_vertex_attr::format::float2, 8}};
  desc.vertex_stride = 4 * sizeof(float);
  desc.color_target_count = 1;
  desc.target_format = format;
  return desc;
}

class Sdl3GlPostPrimitivesTest : public ::testing::Test {
 protected:
  void SetUp() override {
    try {
      renderer_.setup();
    } catch (const std::exception& e) {
      GTEST_SKIP() << "No usable OpenGL context in this environment: " << e.what();
    }
    ready_ = true;
    renderer_.begin_frame();
  }
  void TearDown() override {
    if (!ready_)
      return;
    renderer_.end_frame();
    renderer_.teardown();
  }
  void next_frame() {
    renderer_.end_frame();
    renderer_.begin_frame();
  }

  genie::sdl3_gl_renderer renderer_{"sdl3_gl_renderer test", 320, 240, 16};
  bool ready_ = false;
};

} // namespace

TEST_F(Sdl3GlPostPrimitivesTest, PersistentTargetsAreDistinctAndKeepContents) {
  genie::test::check_persistent_targets(renderer_, [this] { next_frame(); }, gl_test_pipeline);
}

TEST_F(Sdl3GlPostPrimitivesTest, Rgba16fTargetHoldsValuesAboveOne) {
  genie::test::check_hdr_target(renderer_, gl_test_pipeline);
}

TEST_F(Sdl3GlPostPrimitivesTest, SamplerWrapOverrideRepeatsOrClamps) {
  genie::test::check_sampler_wrap(renderer_, gl_test_pipeline);
}

// ── Preloading in row bands (spec/35_async_loading step 5) ──────────────────

TEST(Sdl3GlRendererLifecycleTest, TextureUploadedInBandsMatchesItsPixels) {
  genie::sdl3_gl_renderer renderer{"sdl3_gl_renderer test", 320, 240, 16};
  try {
    renderer.setup();
  } catch (const std::exception& e) {
    GTEST_SKIP() << "No usable OpenGL context in this environment: " << e.what();
  }
  constexpr int kWidth = 8;
  constexpr int kHeight = 10;
  std::vector<uint8_t> pixels(kWidth * kHeight * 4);
  for (size_t i = 0; i < pixels.size(); ++i)
    pixels[i] = static_cast<uint8_t>(i * 7);

  for (int row = 0; row < kHeight; row += 4) {
    EXPECT_FALSE(renderer.has_cached_texture("banded"));
    renderer.upload_texture_rows("banded", kWidth, kHeight, pixels.data(), row, std::min(4, kHeight - row));
  }
  ASSERT_TRUE(renderer.has_cached_texture("banded"));

  const ImTextureID id = renderer.get_or_load_texture("banded", {}, nullptr);
  std::vector<uint8_t> read_back(pixels.size());
  glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(id));
  glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, read_back.data());
  EXPECT_EQ(read_back, pixels);
  renderer.teardown();
}

// ── Shared target eviction ─────────────────────────────────────────────────

TEST(Sdl3GlRendererLifecycleTest, ResizingAViewportFreesTheTargetsOfItsOldSizes) {
  genie::sdl3_gl_renderer renderer{"sdl3_gl_renderer test", 320, 240, 16};
  try {
    renderer.setup();
  } catch (const std::exception& e) {
    GTEST_SKIP() << "No usable OpenGL context in this environment: " << e.what();
  }
  // A new size every frame, as while dragging a panel's edge.
  for (int i = 0; i < 40; ++i) {
    renderer.begin_frame();
    renderer.begin_gpu_pass(genie::gpu_pass_desc{64 + i, 64, /*color_count=*/3});
    renderer.end_gpu_pass();
    renderer.end_frame();
  }
  EXPECT_LE(renderer.debug_shared_target_count(), genie::kIdleTargetFrames + 1);
  renderer.teardown();
}
