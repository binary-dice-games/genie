// MIT License © 2026 Binary Dice Games
/**
 * @file test_batching_backends.cpp
 * @brief Multi-texture batching on the real backends (spec/66 REN-2): a frame
 *        drawn with 16 texture slots is, pixel for pixel, the frame drawn with
 *        one texture pair per draw call, in far fewer calls; the aux pass
 *        samples the same slots. Skipped when a backend has no device.
 */
#include <gtest/gtest.h>

#include "src/render/geometry_batch.hpp"
#include "src/render/viewport_pipelines.hpp"

#if defined(GENIE_SDL3_GPU_ENABLED) || defined(GENIE_SDL3_GL_ENABLED)

#ifdef GENIE_SDL3_GL_ENABLED
#include "src/render/sdl3_gl_renderer.hpp"
#endif
#ifdef GENIE_SDL3_GPU_ENABLED
#include "src/render/sdl3_gpu_renderer.hpp"
#endif

#include <array>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace bdg::genie::viewport {
namespace {

constexpr int kColumns = 5, kRows = 5, kCell = 16;
constexpr int kWidth = kColumns * kCell, kHeight = kRows * kCell;

using targets = std::vector<std::vector<uint8_t>>;

struct backend {
  std::string name;
  std::function<void(const std::function<void(deferred_capable_renderer&)>&)> run;
};

/// Runs @p body inside one frame of a fresh renderer, or skips.
template <class Renderer>
void in_frame(const std::function<void(deferred_capable_renderer&)>& body) {
  auto renderer = std::make_unique<Renderer>("batching test", 320, 240, 16);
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

std::vector<backend> backends() {
  std::vector<backend> out;
#ifdef GENIE_SDL3_GL_ENABLED
  out.push_back({"sdl3_gl", in_frame<sdl3_gl_renderer>});
#endif
#ifdef GENIE_SDL3_GPU_ENABLED
  out.push_back({"sdl3_gpu", in_frame<sdl3_gpu_renderer>});
#endif
  return out;
}

/// Appends the quad filling cell @p cell (row-major).
void add_cell(frame_builder& frame, const quad_material& material, int cell) {
  const float x0 = -1.0f + 2.0f * static_cast<float>(cell % kColumns) / kColumns;
  const float y0 = -1.0f + 2.0f * static_cast<float>(cell / kColumns) / kRows;
  const float x1 = x0 + 2.0f / kColumns, y1 = y0 + 2.0f / kRows;
  const auto at = [](float x, float y, float u, float v) {
    return geometry_vertex{x, y, u, v, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f};
  };
  const geometry_vertex quad[4] = {at(x0, y0, 0, 0), at(x1, y0, 1, 0), at(x1, y1, 1, 1), at(x0, y1, 0, 1)};
  frame.append_quad(material, quad);
}

gpu_target_group draw_pass(deferred_capable_renderer& gpu, const frame_builder& frame, geometry_buffer* uploaded) {
  gpu_pass_desc pass{kWidth, kHeight, /*color_count=*/3};
  const gpu_target_group group = gpu.begin_gpu_pass(pass);
  *uploaded = draw_geometry(gpu, frame.main);
  gpu.end_gpu_pass();
  return group;
}

size_t count_pixels(const std::vector<uint8_t>& rgba, const std::array<int, 3>& colour) {
  size_t n = 0;
  for (size_t i = 0; i + 3 < rgba.size(); i += 4)
    n += std::abs(rgba[i] - colour[0]) <= 1 && std::abs(rgba[i + 1] - colour[1]) <= 1 &&
        std::abs(rgba[i + 2] - colour[2]) <= 1;
  return n;
}

std::array<int, 3> colour_of(int texture) {
  return {10 + texture * 12, 250 - texture * 12, 40 + texture * 7};
}

TEST(BatchingBackendTest, SixteenSlotsDrawWhatOnePairPerDrawDoes) {
  for (const backend& b : backends()) {
    SCOPED_TRACE(b.name);
    b.run([](deferred_capable_renderer& gpu) {
      const ImTextureID white = gpu.create_solid_texture(255, 255, 255, 255);
      const ImTextureID normal = gpu.create_solid_texture(200, 60, 255, 255);
      // Glyph page whose distance is just outside the letter: only the
      // outline shows.
      const ImTextureID page = gpu.create_solid_texture(255, 255, 255, 100);
      std::array<ImTextureID, 20> albedo;
      for (int i = 0; i < 20; ++i) {
        const std::array<int, 3> c = colour_of(i);
        albedo[static_cast<size_t>(i)] = gpu.create_solid_texture(
            static_cast<uint8_t>(c[0]), static_cast<uint8_t>(c[1]), static_cast<uint8_t>(c[2]), 255);
      }
      text_style red{{1.0f, 0.0f, 0.0f, 1.0f}, 1.0f, 0.25f};
      text_style blue{{0.0f, 0.0f, 1.0f, 1.0f}, 1.0f, 0.25f};
      const gpu_pipeline_id pipeline = gpu.create_gpu_pipeline(geometry_pipeline_desc());
      ASSERT_NE(pipeline, nullptr);

      const auto draw = [&](int slots, size_t* draws) {
        frame_builder frame;
        frame.begin(pipeline, white, slots);
        for (int i = 0; i < 20; ++i) {
          add_cell(frame, {albedo[static_cast<size_t>(i)], i % 2 ? ImTextureID{} : normal}, i);
          if (i == 6)
            add_cell(frame, {page, {}, nullptr, &red}, 20);
          if (i == 13)
            add_cell(frame, {page, {}, nullptr, &blue}, 21);
        }
        *draws = frame.main.runs.size();
        geometry_buffer uploaded;
        const gpu_target_group group = draw_pass(gpu, frame, &uploaded);
        targets out(3);
        for (int t = 0; t < 3; ++t)
          EXPECT_TRUE(gpu.read_gpu_target(group, t, out[static_cast<size_t>(t)]));
        return out;
      };

      size_t many_draws = 0, few_draws = 0;
      const targets one = draw(1, &many_draws);
      const targets sixteen = draw(kTextureSlots, &few_draws);
      EXPECT_EQ(few_draws, 2u); // 22 textures
      EXPECT_GE(many_draws, 20u);
      EXPECT_EQ(sixteen, one);
      for (int i = 0; i < 20; ++i)
        EXPECT_EQ(count_pixels(sixteen[0], colour_of(i)), size_t{kCell} * kCell) << i;
      EXPECT_EQ(count_pixels(sixteen[0], {255, 0, 0}), size_t{kCell} * kCell);
      EXPECT_EQ(count_pixels(sixteen[0], {0, 0, 255}), size_t{kCell} * kCell);
    });
  }
}

TEST(BatchingBackendTest, TheAuxPassSamplesTheSameSlots) {
  for (const backend& b : backends()) {
    SCOPED_TRACE(b.name);
    b.run([](deferred_capable_renderer& gpu) {
      const ImTextureID white = gpu.create_solid_texture(255, 255, 255, 255);
      // Twenty textures, every second one fully transparent: its quad leaves
      // no mask.
      std::array<ImTextureID, 20> albedo;
      for (int i = 0; i < 20; ++i)
        albedo[static_cast<size_t>(i)] =
            gpu.create_solid_texture(static_cast<uint8_t>(i), 0, 0, i % 2 ? uint8_t{0} : uint8_t{255});
      frame_builder frame;
      frame.begin(gpu.create_gpu_pipeline(geometry_pipeline_desc()), white);
      frame.aux.mask = {0.0f, 1.0f, 0.0f};
      frame.record_aux(true);
      for (int i = 0; i < 20; ++i)
        add_cell(frame, {albedo[static_cast<size_t>(i)]}, i);
      ASSERT_EQ(frame.main.runs.size(), 2u);

      geometry_buffer uploaded;
      draw_pass(gpu, frame, &uploaded);
      const gpu_target_group aux = gpu.begin_gpu_pass(gpu_pass_desc{kWidth, kHeight, /*color_count=*/2});
      const gpu_pipeline_id pipeline = gpu.create_gpu_pipeline(aux_pipeline_desc());
      ASSERT_NE(pipeline, nullptr);
      EXPECT_EQ(draw_aux_geometry(gpu, pipeline, frame.main, uploaded), 2u);
      gpu.end_gpu_pass();

      std::vector<uint8_t> mask;
      ASSERT_TRUE(gpu.read_gpu_target(aux, 1, mask));
      EXPECT_EQ(count_pixels(mask, {0, 255, 0}), size_t{10} * kCell * kCell);
      EXPECT_EQ(count_pixels(mask, {0, 0, 0}), size_t{15} * kCell * kCell);
    });
  }
}

// ── Releasing idle textures (spec/66 AST-2) ─────────────────────────────────

/// A 4x4 image of one colour, as a PPM in the temp directory.
std::string write_image(const std::string& name, std::array<int, 3> colour) {
  const std::filesystem::path path = std::filesystem::temp_directory_path() / name;
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out << "P6\n4 4\n255\n";
  for (int i = 0; i < 16; ++i)
    for (const int channel : colour)
      out.put(static_cast<char>(channel));
  return path.string();
}

TEST(BatchingBackendTest, IdleTexturesAreReleasedUnlessKeptAndLoadAgain) {
  const std::string red = write_image("genie_release_red.ppm", {255, 0, 0});
  const std::string green = write_image("genie_release_green.ppm", {0, 255, 0});
  for (const backend& b : backends()) {
    SCOPED_TRACE(b.name);
    b.run([&](deferred_capable_renderer& gpu) {
      auto& r = dynamic_cast<bdg::wish::imgui_renderer&>(gpu);
      const auto keep_green = [&] { return std::unordered_set<std::string>{green}; };
      const gpu_pipeline_id pipeline = gpu.create_gpu_pipeline(geometry_pipeline_desc());
      const ImTextureID white = gpu.create_solid_texture(255, 255, 255, 255);
      for (int round = 0; round < 10; ++round) {
        SCOPED_TRACE(round);
        const ImTextureID a = r.get_or_load_texture(red, {}, nullptr);
        ASSERT_TRUE(a);
        ASSERT_TRUE(r.get_or_load_texture(green, {}, nullptr));
        frame_builder frame;
        frame.begin(pipeline, white);
        add_cell(frame, {a}, 0);
        geometry_buffer uploaded;
        std::vector<uint8_t> albedo;
        ASSERT_TRUE(gpu.read_gpu_target(draw_pass(gpu, frame, &uploaded), 0, albedo));
        EXPECT_EQ(count_pixels(albedo, {255, 0, 0}), size_t{kCell} * kCell);

        EXPECT_EQ(gpu.release_idle_textures(0.0), 0u); // drawn in this frame
        for (int presented = 0; presented < 2; ++presented) {
          r.end_frame();
          r.begin_frame();
        }
        EXPECT_EQ(gpu.release_idle_textures(3600.0), 0u); // not idle long enough
        const uint64_t epoch = gpu.texture_epoch();
        EXPECT_EQ(gpu.release_idle_textures(0.0, keep_green), 1u);
        EXPECT_NE(gpu.texture_epoch(), epoch);
        EXPECT_FALSE(gpu.has_cached_texture(red));
        EXPECT_TRUE(gpu.has_cached_texture(green));
        // The kept one counts as used again.
        EXPECT_EQ(gpu.release_idle_textures(0.0), 0u);
      }
    });
  }
  std::filesystem::remove(red);
  std::filesystem::remove(green);
}

} // namespace
} // namespace bdg::genie::viewport

#endif // GENIE_SDL3_GPU_ENABLED || GENIE_SDL3_GL_ENABLED
