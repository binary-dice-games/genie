// MIT License © 2026 Binary Dice Games
//
// sdl3_gl_renderer tests (spec/07_rendering/DESIGN.md's "`sdl3_gl_renderer`"
// section).
//
// Unlike web_deferred_renderer's tests (test_web_deferred_renderer.cpp),
// there is no context-free unit-test tier available here: every
// deferred_capable_renderer method on this backend makes real OpenGL calls
// against a current GL context, not the pure caching/id-encoding logic
// web_deferred_renderer's methods reduce to with no live server attached.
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

#include "src/render/sdl3_gl_renderer.hpp"

#include <stdexcept>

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
