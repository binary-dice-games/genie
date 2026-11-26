// MIT License © 2026 Binary Dice Games
/**
 * @file test_demo_lighting.cpp
 * @brief Regression test: the deferred lighting pass lights the demo scene's
 *        quads nearest the light, on every native SDL3 backend.
 *
 * Renders the real `genie` app demo (app/demo_client.cpp) through a real
 * `sdl3_gl_renderer`/`sdl3_gpu_renderer`, screenshots it via the renderer's
 * own automation backend, and samples the composited pixels. The demo's
 * point light sits at world (0, -220), the top of the screen (world Y grows
 * downward, like screen Y -- spec/07_rendering/DESIGN.md's "Lighting pass"),
 * so the top "Character" quad at (0, -220) must come out lit and the bottom
 * "BinaryDice" quad at (80, 80), beyond the light's range, black. A Y flip
 * between the geometry pass's G-buffer and the lighting pass's world-position
 * reconstruction swaps the two.
 *
 * Skips (GTEST_SKIP) when the environment has no usable GL context/GPU
 * device, like src/render/tests/test_sdl3_{gl,gpu}_renderer.cpp. The
 * `web_deferred_renderer` counterpart is the opt-in Node test
 * tests/web/web_deferred_lighting.test.mjs (needs Playwright + Chromium).
 *
 * Set GENIE_DEMO_LIGHTING_SCREENSHOT_DIR to also write each backend's
 * screenshot there as `<backend>.png`, for manual inspection.
 */
#include <gtest/gtest.h>

#ifdef WISH_AUTOMATION_ENABLED

#include "app/demo_client.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#ifdef GENIE_SDL3_GL_ENABLED
#include "src/render/sdl3_gl_renderer.hpp"
#endif
#ifdef GENIE_SDL3_GPU_ENABLED
#include "src/render/sdl3_gpu_renderer.hpp"
#endif
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <automation/automation_backend.hpp>

#include <nlohmann/json.hpp>
#include <stb_image.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using bdg::bison::operator""_key;
namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace test = bdg::genie::test;

namespace {

// ── Helpers ───────────────────────────────────────────────────────────────

using renderer_factory = std::function<std::unique_ptr<wish::renderer>()>;

struct backend_case {
  const char* name;
  renderer_factory make;
};

// Big enough for the demo's Viewport window (pos 20,110; 840x680).
constexpr int kWindowWidth = 1280;
constexpr int kWindowHeight = 900;

/// @brief A decoded RGBA8 screenshot.
struct image {
  int width = 0, height = 0;
  std::vector<uint8_t> rgba;

  /// @brief Brightest channel value within a (2r+1)^2 box centered on
  ///        (cx, cy), clamped to the image.
  int max_channel_near(int cx, int cy, int r) const {
    int best = 0;
    for (int y = std::max(0, cy - r); y <= std::min(height - 1, cy + r); ++y) {
      for (int x = std::max(0, cx - r); x <= std::min(width - 1, cx + r); ++x) {
        const uint8_t* p = &rgba[(size_t(y) * width + x) * 4];
        best = std::max({best, int(p[0]), int(p[1]), int(p[2])});
      }
    }
    return best;
  }
};

image decode_png(const std::vector<uint8_t>& png) {
  image img;
  int channels = 0;
  stbi_uc* px = stbi_load_from_memory(
      png.data(),
      static_cast<int>(png.size()),
      &img.width,
      &img.height,
      &channels,
      4);
  if (!px)
    return img;
  img.rgba.assign(px, px + size_t(img.width) * img.height * 4);
  stbi_image_free(px);
  return img;
}

// genie's own UI elements, registered as app/main.cpp's make_renderer() does.
wish::render_fn_map genie_render_fns() {
  return {
      {"Viewport"_key.id, genie::render_viewport},
      {"CurveEditor"_key.id, genie::render_curve_editor}};
}

/// @brief Whether @p make's renderer can open a window/context here at all.
bool backend_available(const renderer_factory& make, std::string& why) {
  try {
    auto r = make();
    r->setup();
    r->teardown();
    return true;
  } catch (const std::exception& e) {
    why = e.what();
    return false;
  }
}

class DemoLightingTest : public ::testing::TestWithParam<backend_case> {};

} // namespace

// ── Tests ─────────────────────────────────────────────────────────────────

TEST_P(DemoLightingTest, LightAtTopLightsTopQuadNotBottomQuad) {
  const backend_case& bc = GetParam();
  std::string why;
  if (!backend_available(bc.make, why))
    GTEST_SKIP() << bc.name << " unavailable in this environment: " << why;

  auto renderer = bc.make();
  wish::automation::automation_backend* automation =
      renderer->as_automation_backend();
  ASSERT_NE(automation, nullptr);

  bdg::bison::rmi::transport::memory_server_transport transport;
  test::tracking_server server{transport, std::move(renderer)};
  server.start();
  {
    genie::app::demo_client client{
        transport.connect(), GENIE_RESOURCES_DIR, [] { return true; }};
    client.connect();
    client.setup();

    // The demo window's on-screen rect. Its 800x600 Viewport fills it but
    // for the title bar and padding, so the window's center is within a few
    // pixels of the Viewport's -- world (0, 0) at the demo's default camera
    // (position (0, 0), zoom 1). (The Viewport's own automation rect is not
    // usable: it reports the last ImGui item drawn inside it.)
    nlohmann::json window;
    std::string last_tree;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
    int request_id = 1;
    while (window.is_null() && std::chrono::steady_clock::now() < deadline) {
      auto fut = automation->query_tree(request_id++, "");
      server.request_render();
      last_tree = fut.get();
      nlohmann::json tree = nlohmann::json::parse(last_tree);
      for (const auto& w : tree["widgets"]) {
        if (w["path"] == "" && w["class"] == "Window" && !w["rect"].is_null())
          window = w;
      }
      if (window.is_null())
        std::this_thread::sleep_for(std::chrono::milliseconds{50});
    }
    ASSERT_FALSE(window.is_null())
        << "demo window never rendered; last tree: " << last_tree;
    const auto& rect = window["rect"];
    float cx = (rect["x0"].get<float>() + rect["x1"].get<float>()) * 0.5f;
    float cy = (rect["y0"].get<float>() + rect["y1"].get<float>()) * 0.5f;

    // A few frames for texture uploads to settle before the capture.
    std::vector<uint8_t> png;
    for (int i = 0; i < 5; ++i) {
      auto fut = automation->capture_screenshot();
      server.request_render();
      png = fut.get();
    }
    if (const char* dir = std::getenv("GENIE_DEMO_LIGHTING_SCREENSHOT_DIR")) {
      std::ofstream out{
          std::string(dir) + "/" + bc.name + ".png", std::ios::binary};
      out.write(
          reinterpret_cast<const char*>(png.data()),
          static_cast<std::streamsize>(png.size()));
    }

    image img = decode_png(png);
    ASSERT_GT(img.width, 0) << "screenshot did not decode";

    // Character: world (0, -220), 70x70 -- lit, right under the light.
    int top = img.max_channel_near(int(cx), int(cy - 220.0f), 20);
    // BinaryDice: world (80, 80), 120x120 -- beyond the light's 300 range.
    int bottom = img.max_channel_near(int(cx + 80.0f), int(cy + 80.0f), 40);
    EXPECT_GT(top, 100) << bc.name
                        << ": top quad (next to the light) is not lit";
    EXPECT_LT(bottom, 60) << bc.name
                          << ": bottom quad (out of the light's range) is lit";

    client.disconnect();
  }
  server.stop();
}

// Every native backend compiled into this build.
std::vector<backend_case> native_backends() {
  std::vector<backend_case> cases;
#ifdef GENIE_SDL3_GL_ENABLED
  cases.push_back({"sdl3_gl", [] {
                     return std::unique_ptr<wish::renderer>(
                         new genie::sdl3_gl_renderer(
                             "genie lighting test",
                             kWindowWidth,
                             kWindowHeight,
                             16,
                             genie_render_fns()));
                   }});
#endif
#ifdef GENIE_SDL3_GPU_ENABLED
  cases.push_back({"sdl3_gpu", [] {
                     return std::unique_ptr<wish::renderer>(
                         new genie::sdl3_gpu_renderer(
                             "genie lighting test",
                             kWindowWidth,
                             kWindowHeight,
                             16,
                             genie_render_fns()));
                   }});
#endif
  return cases;
}

GTEST_ALLOW_UNINSTANTIATED_PARAMETERIZED_TEST(DemoLightingTest);
INSTANTIATE_TEST_SUITE_P(
    NativeBackends,
    DemoLightingTest,
    ::testing::ValuesIn(native_backends()),
    [](const ::testing::TestParamInfo<backend_case>& info) {
      return std::string(info.param.name);
    });

#endif // WISH_AUTOMATION_ENABLED
