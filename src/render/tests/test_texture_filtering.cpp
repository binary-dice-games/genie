// MIT License © 2026 Binary Dice Games
/**
 * @file test_texture_filtering.cpp
 * @brief The three texture filters and the mipmaps on the real backends
 *        (spec/73_texture_filtering/DESIGN.md): `PixelArt` is `Nearest` at
 *        whole-number zooms, and does not flicker where `Nearest` does, on
 *        ground that is squashed, turned or smaller than its texels. Skipped
 *        when a backend has no device.
 */
#include <gtest/gtest.h>

#include "src/math/view_2d.hpp"
#include "src/render/geometry_batch.hpp"
#include "src/render/quad_emitters.hpp"
#include "src/render/viewport_pipelines.hpp"

#if defined(GENIE_SDL3_GPU_ENABLED) || defined(GENIE_SDL3_GL_ENABLED)

#ifdef GENIE_SDL3_GL_ENABLED
#include "src/render/sdl3_gl_renderer.hpp"
#endif
#ifdef GENIE_SDL3_GPU_ENABLED
#include "src/render/sdl3_gpu_renderer.hpp"
#endif

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace bdg::genie::viewport {
namespace {

constexpr int kTexture = 1024; ///< Side of the texture, in texels: one per world unit.
constexpr int kTarget = 128; ///< Side of the picture, in pixels.

using picture = std::vector<uint8_t>;

/// Runs @p body inside one frame of a fresh @p Renderer, or skips.
template <class Renderer>
void in_frame(const std::function<void(deferred_capable_renderer&)>& body) {
  auto renderer = std::make_unique<Renderer>("texture filtering test", 320, 240, 16);
  try {
    renderer->setup();
  } catch (const std::exception& e) {
    GTEST_SKIP() << "No usable device in this environment: " << e.what();
  }
  renderer->begin_frame();
  body(*renderer);
  renderer->end_frame();
  renderer->teardown();
}

/// A grey noise of hard pixels, the same in every run, loaded from a file as
/// atlas pages are (only those have mipmaps).
ImTextureID load_noise(deferred_capable_renderer& gpu) {
  const std::filesystem::path path = std::filesystem::temp_directory_path() / "genie_filter_noise.ppm";
  {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << "P6\n" << kTexture << " " << kTexture << "\n255\n";
    uint32_t state = 12345;
    for (int i = 0; i < kTexture * kTexture; ++i) {
      state = state * 1664525u + 1013904223u;
      const char grey = static_cast<char>((state >> 24) & 1u ? 230 : 25);
      out << grey << grey << grey;
    }
  }
  auto* renderer = dynamic_cast<wish::imgui_renderer*>(&gpu);
  return renderer->get_or_load_texture(path.string(), {}, nullptr);
}

/// The ground of @p view under @p texture, drawn with @p filter.
picture draw_ground(deferred_capable_renderer& gpu, ImTextureID texture, const view_2d& view, texture_filter filter) {
  frame_builder frame;
  frame.begin(gpu.create_gpu_pipeline(geometry_pipeline_desc()), texture, kTextureSlots, &gpu,
      gpu.create_gpu_pipeline(geometry_pipeline_desc(true)));
  frame.set_filter(filter);
  geometry_vertex tmpl{};
  tmpl.r = tmpl.g = tmpl.b = tmpl.a = 1.0f;
  constexpr float kHalf = kTexture / 2.0f;
  const vec2 corners[4] = {{-kHalf, -kHalf}, {kHalf, -kHalf}, {kHalf, kHalf}, {-kHalf, kHalf}};
  const vec2 uvs[4] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
  append_perspective_quad(frame, {texture}, view, /*upright=*/false, false, {}, corners, uvs, tmpl);
  const gpu_target_group group = gpu.begin_gpu_pass(gpu_pass_desc{kTarget, kTarget, /*color_count=*/3});
  draw_geometry(gpu, frame.main);
  gpu.end_gpu_pass();
  picture out;
  EXPECT_TRUE(gpu.read_gpu_target(group, 0, out));
  return out;
}

double mean_difference(const picture& a, const picture& b) {
  double sum = 0.0;
  for (size_t i = 0; i < a.size(); i += 4)
    sum += std::abs(int{a[i]} - int{b[i]});
  return sum / (static_cast<double>(a.size()) / 4.0);
}

/// How much a picture changes, per pixel, when the camera creeps by a small
/// part of a pixel: nothing really moved, so this is flicker.
double flicker(deferred_capable_renderer& gpu, ImTextureID texture, view_2d view, texture_filter filter) {
  double sum = 0.0;
  constexpr int kSteps = 8;
  picture last = draw_ground(gpu, texture, view, filter);
  for (int i = 0; i < kSteps; ++i) {
    view.camera.x += 0.05f / view.zoom;
    view.camera.y += 0.07f / view.zoom;
    picture next = draw_ground(gpu, texture, view, filter);
    sum += mean_difference(last, next);
    last = std::move(next);
  }
  return sum / kSteps;
}

/// The worst change of any one pixel in the same walk.
int worst_step(deferred_capable_renderer& gpu, ImTextureID texture, view_2d view, texture_filter filter) {
  int worst = 0;
  picture last = draw_ground(gpu, texture, view, filter);
  for (int i = 0; i < 8; ++i) {
    view.camera.x += 0.05f / view.zoom;
    view.camera.y += 0.07f / view.zoom;
    picture next = draw_ground(gpu, texture, view, filter);
    for (size_t p = 0; p < next.size(); p += 4)
      worst = std::max(worst, std::abs(int{last[p]} - int{next[p]}));
    last = std::move(next);
  }
  return worst;
}

view_2d view_at(float zoom) {
  view_2d view;
  view.camera = {3.0f, 5.0f};
  view.zoom = zoom;
  view.size = {static_cast<float>(kTarget), static_cast<float>(kTarget)};
  return view;
}

class TextureFilteringTest : public ::testing::TestWithParam<const char*> {
 protected:
  void run(const std::function<void(deferred_capable_renderer&)>& body) {
#ifdef GENIE_SDL3_GL_ENABLED
    if (std::string(GetParam()) == "sdl3_gl")
      return in_frame<sdl3_gl_renderer>(body);
#endif
#ifdef GENIE_SDL3_GPU_ENABLED
    if (std::string(GetParam()) == "sdl3_gpu")
      return in_frame<sdl3_gpu_renderer>(body);
#endif
    GTEST_SKIP() << "backend not compiled in";
  }
};

TEST_P(TextureFilteringTest, PixelArtIsNearestAtWholeNumberZooms) {
  run([](deferred_capable_renderer& gpu) {
    const ImTextureID noise = load_noise(gpu);
    ASSERT_TRUE(noise);
    gpu.set_texture_filter(noise, texture_filter::Linear, 3);
    for (const float zoom : {1.0f, 2.0f, 3.0f}) {
      const picture nearest = draw_ground(gpu, noise, view_at(zoom), texture_filter::Nearest);
      const picture pixel_art = draw_ground(gpu, noise, view_at(zoom), texture_filter::PixelArt);
      int worst = 0;
      for (size_t i = 0; i < nearest.size(); ++i)
        worst = std::max(worst, std::abs(int{nearest[i]} - int{pixel_art[i]}));
      EXPECT_LE(worst, 1) << "zoom " << zoom;
    }
  });
}

TEST_P(TextureFilteringTest, PixelArtDoesNotFlickerOnTiltedGround) {
  run([](deferred_capable_renderer& gpu) {
    const ImTextureID noise = load_noise(gpu);
    ASSERT_TRUE(noise);
    gpu.set_texture_filter(noise, texture_filter::Nearest, 3);
    view_2d perspective = view_at(2.0f);
    perspective.perspective = 0.6f;
    view_2d isometric = view_at(2.0f);
    isometric.pitch = view_pitch::isometric;
    isometric.heading = view_heading::north_west;
    view_2d far_away = view_at(0.3f);
    for (const auto& [name, view] :
        {std::pair{"perspective", perspective}, std::pair{"isometric", isometric}, std::pair{"far", far_away}}) {
      SCOPED_TRACE(name);
      const int nearest = worst_step(gpu, noise, view, texture_filter::Nearest);
      const int pixel_art = worst_step(gpu, noise, view, texture_filter::PixelArt);
      EXPECT_GT(nearest, 200); // a texel appears or vanishes at once
      EXPECT_LT(pixel_art, 60); // it fades
      const double steady = flicker(gpu, noise, view, texture_filter::PixelArt);
      RecordProperty(std::string(name) + "_flicker", std::to_string(steady));
      EXPECT_LT(steady, flicker(gpu, noise, view, texture_filter::Nearest));
    }
  });
}

TEST_P(TextureFilteringTest, MipmapsSteadyMinifiedImagesAndAreLimitedToWhatTheAtlasAllows) {
  run([](deferred_capable_renderer& gpu) {
    const ImTextureID noise = load_noise(gpu);
    ASSERT_TRUE(noise);
    const auto contrast = [&](uint8_t levels) {
      gpu.set_texture_filter(noise, texture_filter::Linear, levels);
      view_2d view = view_at(0.125f);
      view.camera = {4.0f, 6.0f}; // off the centres of the mipmaps' texels
      const picture p = draw_ground(gpu, noise, view, texture_filter::Linear);
      double mean = 0.0, spread = 0.0;
      for (size_t i = 0; i < p.size(); i += 4)
        mean += p[i];
      mean /= static_cast<double>(p.size()) / 4.0;
      for (size_t i = 0; i < p.size(); i += 4)
        spread += std::abs(p[i] - mean);
      return spread / (static_cast<double>(p.size()) / 4.0);
    };
    const double none = contrast(0), one = contrast(1), three = contrast(3);
    EXPECT_GT(none, 30.0); // noise sampled here and there stays noise
    EXPECT_LT(one, none);
    EXPECT_LT(three, one);
    EXPECT_LT(three, 15.0); // averaged to an even grey
  });
}

INSTANTIATE_TEST_SUITE_P(Backends, TextureFilteringTest, ::testing::Values("sdl3_gl", "sdl3_gpu"),
    [](const auto& info) { return std::string(info.param); });

} // namespace
} // namespace bdg::genie::viewport

#endif
