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

#include "src/perf/perf_monitor.hpp"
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

// ── Geometry upload (spec/66 BUG-1) ─────────────────────────────────────────

namespace {

/// @brief A grid of kColumns x kRows solid quads over the whole target, one
///        draw call each, colored by its cell.
constexpr int kColumns = 25;
constexpr int kRows = 20;
constexpr int kCellPixels = 4;

genie::test::test_uniforms cell_color(int i) {
  return {{static_cast<float>(i % 256) / 255.0f, static_cast<float>(i / 256) / 255.0f, 1.0f, 1.0f}, {0, 0, 1, 0}};
}

/// @brief Appends the four vertices of cell @p i to @p out.
void push_cell(std::vector<float>& out, int i) {
  const float x0 = -1.0f + 2.0f * static_cast<float>(i % kColumns) / kColumns;
  const float y0 = -1.0f + 2.0f * static_cast<float>(i / kColumns) / kRows;
  const float x1 = x0 + 2.0f / kColumns;
  const float y1 = y0 + 2.0f / kRows;
  out.insert(out.end(), {x0, y0, 0, 0, x1, y0, 0, 0, x1, y1, 0, 0, x0, y1, 0, 0});
}

void expect_cells(const std::vector<uint8_t>& rgba) {
  const int width = kColumns * kCellPixels;
  ASSERT_EQ(rgba.size(), static_cast<size_t>(width) * kRows * kCellPixels * 4);
  for (int i = 0; i < kColumns * kRows; ++i) {
    const int x = (i % kColumns) * kCellPixels + kCellPixels / 2;
    const int y = (i / kColumns) * kCellPixels + kCellPixels / 2;
    const size_t at = static_cast<size_t>(y * width + x) * 4;
    ASSERT_EQ(rgba[at], i % 256) << "cell " << i;
    ASSERT_EQ(rgba[at + 1], i / 256) << "cell " << i;
    ASSERT_EQ(rgba[at + 2], 255) << "cell " << i;
  }
}

} // namespace

TEST_F(Sdl3GpuPostPrimitivesTest, ManyDrawsNeedFewSubmitsAndKeepTheirGeometry) {
  auto& monitor = genie::perf::monitor::instance();
  monitor.acquire();
  genie::gpu_pass_desc desc{kColumns * kCellPixels, kRows * kCellPixels, 1};
  desc.target_id = 4001;
  genie::gpu_target_group targets = nullptr;
  next_frame(); // the fixture's frame opened before collection started
  for (int frame = 0; frame < 30; ++frame) {
    targets = renderer_.begin_gpu_pass(desc);
    genie::gpu_pipeline_id color =
        renderer_.create_gpu_pipeline(gpu_test_pipeline(genie::test::test_pipeline::color, desc.format, {}));
    ASSERT_NE(color, nullptr);
    const uint16_t indices[] = {0, 1, 2, 0, 2, 3};
    for (int i = 0; i < kColumns * kRows; ++i) {
      std::vector<float> quad;
      push_cell(quad, i);
      const auto u = cell_color(i);
      renderer_.draw_gpu(color, quad.data(), 4, indices, 6, {}, &u, sizeof(u));
    }
    renderer_.end_gpu_pass();
    next_frame();
  }
  const auto snapshot = monitor.take_snapshot(31);
  monitor.release();
  ASSERT_GE(snapshot.frames.size(), 2u);
  for (const auto& frame : snapshot.frames) {
    const double submits = frame.counters[static_cast<size_t>(genie::perf::counter_id::gpu_submits)];
    EXPECT_LE(submits, 3.0);
  }

  std::vector<uint8_t> rgba;
  ASSERT_TRUE(renderer_.read_gpu_target(targets, 0, rgba));
  expect_cells(rgba);
}

// Geometry of one frame spread over several upload chunks, with a mid-frame
// submit (read_gpu_target) between two passes.
TEST_F(Sdl3GpuPostPrimitivesTest, GeometryLargerThanOneChunkDraws) {
  genie::gpu_pass_desc desc{kColumns * kCellPixels, kRows * kCellPixels, 1};
  desc.target_id = 4002;
  genie::gpu_pipeline_id color =
      renderer_.create_gpu_pipeline(gpu_test_pipeline(genie::test::test_pipeline::color, desc.format, {}));
  ASSERT_NE(color, nullptr);
  const uint16_t indices[] = {0, 1, 2, 0, 2, 3};
  for (int round = 0; round < 3; ++round) {
    genie::gpu_target_group targets = renderer_.begin_gpu_pass(desc);
    for (int i = 0; i < kColumns * kRows; ++i) {
      // Only the first quad is indexed; the rest is weight: ~32 KB a draw,
      // ~16 MB in all.
      std::vector<float> vertices;
      vertices.reserve(8192);
      push_cell(vertices, i);
      vertices.resize(8192, 0.0f);
      const auto u = cell_color(i);
      renderer_.draw_gpu(color, vertices.data(), 2048, indices, 6, {}, &u, sizeof(u));
    }
    renderer_.end_gpu_pass();
    std::vector<uint8_t> rgba;
    ASSERT_TRUE(renderer_.read_gpu_target(targets, 0, rgba));
    expect_cells(rgba);
    next_frame();
  }
}

// A dynamic texture rewritten between two draws of one frame: each draw sees
// the contents of its own time.
TEST_F(Sdl3GpuPostPrimitivesTest, DynamicTextureUpdateIsOrderedWithDraws) {
  genie::gpu_dynamic_texture tex = renderer_.create_dynamic_texture(1, 1);
  const uint8_t red[] = {255, 0, 0, 255};
  const uint8_t green[] = {0, 255, 0, 255};
  genie::gpu_pipeline_id sample = renderer_.create_gpu_pipeline(
      gpu_test_pipeline(genie::test::test_pipeline::sample, genie::gpu_target_format::RGBA8, {}));
  ASSERT_NE(sample, nullptr);

  genie::gpu_pass_desc first{4, 4, 1};
  first.target_id = 4003;
  genie::gpu_pass_desc second{4, 4, 1};
  second.target_id = 4004;
  const genie::test::test_uniforms u{{0, 0, 0, 0}, {0, 0, 1, 0}};

  renderer_.update_dynamic_texture(tex, red);
  genie::gpu_target_group a = renderer_.begin_gpu_pass(first);
  genie::test::draw_fullscreen(renderer_, sample, {renderer_.dynamic_texture_handle(tex)}, u);
  renderer_.end_gpu_pass();
  renderer_.update_dynamic_texture(tex, green);
  genie::gpu_target_group b = renderer_.begin_gpu_pass(second);
  genie::test::draw_fullscreen(renderer_, sample, {renderer_.dynamic_texture_handle(tex)}, u);
  renderer_.end_gpu_pass();

  std::vector<uint8_t> rgba;
  ASSERT_TRUE(renderer_.read_gpu_target(a, 0, rgba));
  EXPECT_EQ(rgba[0], 255);
  EXPECT_EQ(rgba[1], 0);
  ASSERT_TRUE(renderer_.read_gpu_target(b, 0, rgba));
  EXPECT_EQ(rgba[0], 0);
  EXPECT_EQ(rgba[1], 255);
  renderer_.destroy_dynamic_texture(tex);
}
