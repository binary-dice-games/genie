// MIT License © 2026 Binary Dice Games
//
// sdl3_gl_renderer tests (DESIGN.md §12).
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
