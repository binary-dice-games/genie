// MIT License © 2026 Binary Dice Games
//
// sdl3_gpu_renderer tests (spec/07_rendering/DESIGN.md's "`sdl3_gpu_renderer`"
// section).
//
// Lifecycle-smoke-tests only, mirroring test_sdl3_gl_renderer.cpp's own
// GTEST_SKIP()-on-no-context fallback: SDL_GPU needs a real Vulkan device
// (or a software ICD like lavapipe), which is not guaranteed to be present
// in every CI/dev environment -- this keeps the suite safe to run by
// default (GENIE_ENABLE_SDL3_GPU is ON by default) without requiring every
// machine to have a working Vulkan stack.
//
// Only built when GENIE_ENABLE_SDL3_GPU is ON (src/render/tests/CMakeLists.txt).
#include <gtest/gtest.h>

#include "src/render/sdl3_gpu_renderer.hpp"

#include <stdexcept>

namespace genie = bdg::genie;

TEST(Sdl3GpuRendererLifecycleTest, SetupTeardown_DoesNotThrow) {
  genie::sdl3_gpu_renderer renderer{"sdl3_gpu_renderer test", 320, 240, 16};
  try {
    renderer.setup();
  } catch (const std::exception& e) {
    GTEST_SKIP() << "No usable SDL_GPU device in this environment: " << e.what();
  }

  EXPECT_FALSE(renderer.should_quit());
  EXPECT_NO_THROW(renderer.begin_frame());
  EXPECT_NO_THROW(renderer.end_frame());
  EXPECT_NO_THROW(renderer.teardown());
}

TEST(Sdl3GpuRendererLifecycleTest, PollEvents_DoesNotThrowWithNoWindowEvents) {
  genie::sdl3_gpu_renderer renderer{"sdl3_gpu_renderer test", 320, 240, 16};
  try {
    renderer.setup();
  } catch (const std::exception& e) {
    GTEST_SKIP() << "No usable SDL_GPU device in this environment: " << e.what();
  }

  EXPECT_NO_THROW(renderer.poll_events());
  EXPECT_FALSE(renderer.should_quit());
  renderer.teardown();
}

// ── Offscreen readback (read_gpu_target) ────────────────────────────────────

TEST(Sdl3GpuRendererLifecycleTest, ReadGpuTargetReadsAClearedTargetAndFrameContinues) {
  genie::sdl3_gpu_renderer renderer{"sdl3_gpu_renderer test", 320, 240, 16};
  try {
    renderer.setup();
  } catch (const std::exception& e) {
    GTEST_SKIP() << "No usable SDL_GPU device in this environment: " << e.what();
  }
  renderer.begin_frame();
  genie::gpu_target_group targets = renderer.begin_gpu_pass(genie::gpu_pass_desc{16, 8, /*color_count=*/1});
  renderer.end_gpu_pass();

  std::vector<uint8_t> rgba;
  ASSERT_TRUE(renderer.read_gpu_target(targets, 0, rgba));
  ASSERT_EQ(rgba.size(), 16u * 8u * 4u);
  for (uint8_t v : rgba)
    ASSERT_EQ(v, 0); // begin_gpu_pass() clears to transparent black
  EXPECT_FALSE(renderer.read_gpu_target(targets, 3, rgba));

  // The mid-frame submit must leave a usable command buffer for the rest of
  // the frame (a second readback and end_frame()).
  EXPECT_TRUE(renderer.read_gpu_target(targets, 0, rgba));
  EXPECT_NO_THROW(renderer.end_frame());
  renderer.teardown();
}

// ── automation ─────────────────────────────────────────────────────────────
//
// Only built when WISH_ENABLE_AUTOMATION is also ON. Mirrors
// extern/wish/tests/test_sdl3_automation.cpp's suite for wish::sdl3_renderer
// and test_sdl3_gl_renderer.cpp's identical adaptation of it -- same
// GTEST_SKIP()-on-no-device fallback as the lifecycle tests above.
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

// import_json() alone never assigns __wish_id -- mirrors wish's own
// test_automation_query.cpp/test_sdl3_automation.cpp helper.
void assign_wish_ids(bdg::wish::ui_tree& tree) {
  uint32_t next_id = 1;
  for (auto& [path, elem] : tree)
    (*elem)["__wish_id"_key] = bdg::bison::key_t{next_id++};
}

bool wait_for_activity(genie::sdl3_gpu_renderer& renderer) {
  for (int i = 0; i < 50; ++i) {
    if (renderer.poll_events())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return false;
}

class Sdl3GpuAutomationTest : public ::testing::Test {
 protected:
  static void SetUpTestSuite() {
    bdg::wish::register_all(); // DisplayName attributes for the "class" field
  }

  void SetUp() override {
    renderer_ = std::make_unique<genie::sdl3_gpu_renderer>("sdl3_gpu automation test", 320, 240, 16);
    try {
      renderer_->setup();
    } catch (const std::exception& e) {
      renderer_.reset();
      GTEST_SKIP() << "No usable SDL_GPU device in this environment: " << e.what();
    }
  }

  void TearDown() override {
    if (renderer_)
      renderer_->teardown();
    renderer_.reset();
  }

  std::unique_ptr<genie::sdl3_gpu_renderer> renderer_;
};

} // namespace

TEST_F(Sdl3GpuAutomationTest, AsAutomationBackendReturnsSelf) {
  EXPECT_EQ(
      renderer_->as_automation_backend(), static_cast<bdg::wish::automation::automation_backend*>(renderer_.get()));
}

TEST_F(Sdl3GpuAutomationTest, QueryTreeIncludesRenderedButtonWithNonNullRect) {
  context ctx{"sdl3_gpu_automation_test"_key};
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

TEST_F(Sdl3GpuAutomationTest, CaptureScreenshotReturnsNonEmptyPngBytes) {
  renderer_->begin_frame();
  auto fut = renderer_->capture_screenshot();
  renderer_->end_frame(); // drains the pending screenshot as part of this frame's submit

  auto png = fut.get();
  ASSERT_GE(png.size(), 8u);
  // PNG magic bytes: 0x89 'P' 'N' 'G' \r \n 0x1A \n
  EXPECT_EQ(png[0], 0x89);
  EXPECT_EQ(png[1], static_cast<uint8_t>('P'));
  EXPECT_EQ(png[2], static_cast<uint8_t>('N'));
  EXPECT_EQ(png[3], static_cast<uint8_t>('G'));
}

TEST_F(Sdl3GpuAutomationTest, InjectMouseMoveRegistersAsPollEventsActivity) {
  renderer_->inject_mouse_move(10.0f, 20.0f);
  EXPECT_TRUE(wait_for_activity(*renderer_));
}

TEST_F(Sdl3GpuAutomationTest, InjectMouseButtonRegistersAsPollEventsActivity) {
  renderer_->inject_mouse_button(0, true);
  EXPECT_TRUE(wait_for_activity(*renderer_));
}

TEST_F(Sdl3GpuAutomationTest, InjectTextIsDrainedByBeginFrameWithoutThrowing) {
  renderer_->inject_text("hi");
  EXPECT_NO_THROW(renderer_->begin_frame());
  renderer_->end_frame();
}

#endif // WISH_AUTOMATION_ENABLED

// ── Post-processing primitives (spec/34_post_processing step 1) ────────────

#include "src/render/tests/persistent_target_tests.hpp"

#include "test_color_frag_spv.h"
#include "test_fill_vert_spv.h"
#include "test_sample_frag_spv.h"

namespace {

std::vector<uint8_t> spv(const unsigned char* bytes, size_t size) { return {bytes, bytes + size}; }

genie::gpu_pipeline_desc gpu_test_pipeline(
    genie::test::test_pipeline kind, genie::gpu_target_format format, std::vector<genie::gpu_sampler_state> samplers) {
  genie::gpu_pipeline_desc desc;
  desc.vertex_shader.stage = genie::gpu_shader_desc::shader_stage::vertex;
  desc.fragment_shader.stage = genie::gpu_shader_desc::shader_stage::fragment;
  desc.vertex_shader.bytecode = spv(test_fill_vert_spv_bytes, test_fill_vert_spv_bytes_size);
  if (kind == genie::test::test_pipeline::color) {
    desc.fragment_shader.bytecode = spv(test_color_frag_spv_bytes, test_color_frag_spv_bytes_size);
  } else {
    desc.fragment_shader.bytecode = spv(test_sample_frag_spv_bytes, test_sample_frag_spv_bytes_size);
    desc.fragment_shader.sampler_count = 1;
  }
  desc.fragment_shader.uniform_buffer_size = sizeof(genie::test::test_uniforms);
  desc.fragment_shader.samplers = std::move(samplers);
  desc.vertex_layout = {{genie::gpu_vertex_attr::format::float2, 0}, {genie::gpu_vertex_attr::format::float2, 8}};
  desc.vertex_stride = 4 * sizeof(float);
  desc.color_target_count = 1;
  desc.target_format = format;
  return desc;
}

class Sdl3GpuPostPrimitivesTest : public ::testing::Test {
 protected:
  void SetUp() override {
    try {
      renderer_.setup();
    } catch (const std::exception& e) {
      GTEST_SKIP() << "No usable SDL_GPU device in this environment: " << e.what();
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

  genie::sdl3_gpu_renderer renderer_{"sdl3_gpu_renderer test", 320, 240, 16};
  bool ready_ = false;
};

} // namespace

TEST_F(Sdl3GpuPostPrimitivesTest, PersistentTargetsAreDistinctAndKeepContents) {
  genie::test::check_persistent_targets(renderer_, [this] { next_frame(); }, gpu_test_pipeline);
}

TEST_F(Sdl3GpuPostPrimitivesTest, Rgba16fTargetHoldsValuesAboveOne) {
  genie::test::check_hdr_target(renderer_, gpu_test_pipeline);
}

TEST_F(Sdl3GpuPostPrimitivesTest, SamplerWrapOverrideRepeatsOrClamps) {
  genie::test::check_sampler_wrap(renderer_, gpu_test_pipeline);
}
