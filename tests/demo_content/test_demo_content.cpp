// MIT License © 2026 Binary Dice Games
/**
 * @file test_demo_content.cpp
 * @brief Validates the committed demo asset pack (projects/demo/assets,
 *        spec/26_genie_app_and_demos DESIGN.md sections 5 and 7): channel
 *        sets, normal/depth encoding, animation numbering, audio formats,
 *        loop seams, size budget, and that every .meta bakes.
 */
#include <gtest/gtest.h>

#include "src/toolchains/asset_processor.hpp"
#include "src/toolchains/builtin_toolchains.hpp"
#include "src/toolchains/texture_atlas_toolchain.hpp"

#include <stb_image.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace tc = bdg::genie::toolchains;

namespace {

const fs::path kAssets = fs::path(GENIE_DEMO_PROJECT_DIR) / "assets";

struct image {
  int w = 0, h = 0;
  std::vector<uint8_t> rgba;
  const uint8_t* px(int x, int y) const { return &rgba[(static_cast<size_t>(y) * w + x) * 4]; }
};

image load(const fs::path& p) {
  image img;
  int comp = 0;
  unsigned char* data = stbi_load(p.string().c_str(), &img.w, &img.h, &comp, 4);
  if (data) {
    img.rgba.assign(data, data + static_cast<size_t>(img.w) * img.h * 4);
    stbi_image_free(data);
  }
  return img;
}

/// Atlas name -> max depth byte (DESIGN 5.3 band budgets).
int depth_limit(const std::string& atlas) {
  if (atlas == "terrain")
    return static_cast<int>(std::lround(0.05 * 255));
  if (atlas == "fx" || atlas == "items" || atlas == "ui")
    return 0;
  return static_cast<int>(std::lround(0.10 * 255));
}

struct logical {
  std::map<tc::atlas_channel, fs::path> channels;
};

/// Every atlas source directory with its logical images.
std::map<std::string, std::map<std::string, logical>> scan_atlases() {
  std::map<std::string, std::map<std::string, logical>> out;
  for (const auto& dir : fs::directory_iterator(kAssets / "textures")) {
    if (!dir.is_directory())
      continue;
    auto& images = out[dir.path().filename().string()];
    for (const auto& f : fs::directory_iterator(dir.path())) {
      auto parsed = tc::parse_atlas_image_name(f.path().stem().string());
      if (!parsed)
        continue;
      images[tc::atlas_logical_image_name(*parsed)].channels[parsed->channel] = f.path();
    }
  }
  return out;
}

} // namespace

// ── Images ───────────────────────────────────────────────────────────────────

TEST(DemoContentImages, EveryAtlasHasImages) {
  auto atlases = scan_atlases();
  for (const char* name : {"terrain", "environment", "characters", "enemies", "fx", "items", "ui"}) {
    ASSERT_TRUE(atlases.count(name)) << name;
    EXPECT_GT(atlases[name].size(), 0u) << name;
    EXPECT_TRUE(fs::exists(kAssets / "textures" / (std::string(name) + ".meta"))) << name;
  }
}

TEST(DemoContentImages, EveryImageHasThreeEqualSizedChannels) {
  for (const auto& [atlas, images] : scan_atlases()) {
    for (const auto& [name, img] : images) {
      ASSERT_EQ(img.channels.size(), 3u) << atlas << "/" << name;
      image color = load(img.channels.at(tc::atlas_channel::Albedo));
      for (auto ch : {tc::atlas_channel::Normal, tc::atlas_channel::Depth}) {
        image other = load(img.channels.at(ch));
        EXPECT_EQ(other.w, color.w) << atlas << "/" << name;
        EXPECT_EQ(other.h, color.h) << atlas << "/" << name;
      }
    }
  }
}

TEST(DemoContentImages, NormalsAreUnitLengthAndFlatWhereTransparent) {
  for (const auto& [atlas, images] : scan_atlases()) {
    for (const auto& [name, img] : images) {
      image color = load(img.channels.at(tc::atlas_channel::Albedo));
      image normal = load(img.channels.at(tc::atlas_channel::Normal));
      ASSERT_FALSE(normal.rgba.empty()) << name;
      int bad_length = 0, bad_flat = 0;
      for (int y = 0; y < normal.h; ++y)
        for (int x = 0; x < normal.w; ++x) {
          const uint8_t* n = normal.px(x, y);
          double v[3] = {n[0] / 127.5 - 1, n[1] / 127.5 - 1, n[2] / 127.5 - 1};
          double len = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
          if (std::abs(len - 1.0) > 0.03)
            ++bad_length;
          if (v[2] < 0) // facing away from the lights: never authored
            ++bad_length;
          if (color.px(x, y)[3] == 0 && (n[0] != 128 || n[1] != 128 || n[2] != 255))
            ++bad_flat;
        }
      EXPECT_EQ(bad_length, 0) << atlas << "/" << name;
      EXPECT_EQ(bad_flat, 0) << atlas << "/" << name;
    }
  }
}

TEST(DemoContentImages, DepthStaysWithinTheBandBudget) {
  for (const auto& [atlas, images] : scan_atlases()) {
    const int limit = depth_limit(atlas);
    for (const auto& [name, img] : images) {
      image depth = load(img.channels.at(tc::atlas_channel::Depth));
      int max_v = 0;
      for (int i = 0; i < depth.w * depth.h; ++i)
        max_v = std::max<int>(max_v, depth.rgba[static_cast<size_t>(i) * 4]);
      EXPECT_LE(max_v, limit) << atlas << "/" << name;
    }
  }
}

TEST(DemoContentImages, AnimationFramesAreNumberedFromOneWithoutGaps) {
  for (const auto& dir : fs::directory_iterator(kAssets / "textures")) {
    if (!dir.is_directory())
      continue;
    std::map<std::string, std::set<int>> frames; // "base_anim" -> frames
    for (const auto& f : fs::directory_iterator(dir.path())) {
      auto parsed = tc::parse_atlas_image_name(f.path().stem().string());
      if (parsed && parsed->frame >= 0)
        frames[parsed->base_name + "_" + parsed->anim_name].insert(parsed->frame);
    }
    for (const auto& [anim, set] : frames) {
      ASSERT_FALSE(set.empty());
      EXPECT_EQ(*set.begin(), 1) << anim;
      EXPECT_EQ(*set.rbegin(), static_cast<int>(set.size())) << anim << " has gaps";
    }
  }
}

// ── Audio ────────────────────────────────────────────────────────────────────

namespace {

struct wav {
  uint16_t channels = 0, bits = 0;
  uint32_t rate = 0;
  std::vector<int16_t> samples;
};

wav read_wav(const fs::path& p) {
  wav w;
  std::ifstream in(p, std::ios::binary);
  std::vector<char> b((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (b.size() < 44 || std::memcmp(b.data(), "RIFF", 4) != 0 || std::memcmp(b.data() + 8, "WAVE", 4) != 0)
    return w;
  size_t pos = 12;
  while (pos + 8 <= b.size()) {
    uint32_t size = 0;
    std::memcpy(&size, b.data() + pos + 4, 4);
    if (std::memcmp(b.data() + pos, "fmt ", 4) == 0) {
      std::memcpy(&w.channels, b.data() + pos + 10, 2);
      std::memcpy(&w.rate, b.data() + pos + 12, 4);
      std::memcpy(&w.bits, b.data() + pos + 22, 2);
    } else if (std::memcmp(b.data() + pos, "data", 4) == 0) {
      w.samples.resize(size / 2);
      std::memcpy(w.samples.data(), b.data() + pos + 8, size);
    }
    pos += 8 + size + (size & 1);
  }
  return w;
}

std::vector<fs::path> wavs(const char* sub) {
  std::vector<fs::path> out;
  for (const auto& f : fs::directory_iterator(kAssets / "audio" / sub))
    if (f.path().extension() == ".wav")
      out.push_back(f.path());
  return out;
}

} // namespace

TEST(DemoContentAudio, FormatsAreTheDocumentedOnes) {
  for (const char* sub : {"sfx", "loops", "music"}) {
    auto files = wavs(sub);
    EXPECT_FALSE(files.empty()) << sub;
    for (const auto& f : files) {
      wav w = read_wav(f);
      EXPECT_EQ(w.rate, 22050u) << f;
      EXPECT_EQ(w.bits, 16u) << f;
      EXPECT_EQ(w.channels, std::string(sub) == "music" ? 2u : 1u) << f;
      ASSERT_FALSE(w.samples.empty()) << f;
      int peak = 0;
      for (int16_t s : w.samples)
        peak = std::max(peak, std::abs(static_cast<int>(s)));
      EXPECT_GT(peak, 3000) << f << " is (nearly) silent";
      EXPECT_LT(peak, 32767) << f << " clips";
      EXPECT_TRUE(fs::exists(f.parent_path() / (f.stem().string() + ".meta"))) << f;
    }
  }
}

TEST(DemoContentAudio, LoopsAndMusicCloseWithoutAClick) {
  for (const char* sub : {"loops", "music"}) {
    for (const auto& f : wavs(sub)) {
      if (f.stem() == "victory") // a one-shot sting, not a loop
        continue;
      wav w = read_wav(f);
      const size_t ch = w.channels;
      const size_t n = w.samples.size() / ch;
      // The seam step (last -> first sample) is no larger than a typical
      // step inside the loop.
      double mean_step = 0;
      for (size_t i = 1; i < n; ++i)
        mean_step += std::abs(w.samples[i * ch] - w.samples[(i - 1) * ch]);
      mean_step /= static_cast<double>(n - 1);
      double seam = std::abs(w.samples[0] - w.samples[(n - 1) * ch]);
      EXPECT_LT(seam, std::max(8 * mean_step, 600.0)) << f;
    }
  }
}

// ── Whole pack ───────────────────────────────────────────────────────────────

TEST(DemoContentPack, StaysWithinTheSizeBudget) {
  uintmax_t total = 0;
  for (const auto& f : fs::recursive_directory_iterator(kAssets))
    if (f.is_regular_file())
      total += f.file_size();
  EXPECT_LT(total, 80ull * 1024 * 1024) << total << " bytes";
}

TEST(DemoContentPack, EveryMetaBakes) {
  auto out = fs::temp_directory_path() / "genie_demo_content_bake";
  fs::remove_all(out);
  tc::toolchain_registry registry;
  tc::register_builtin_toolchains(registry);
  tc::asset_processor_options options;
  options.assets_dir = kAssets;
  options.output_dir = out;
  auto results = tc::asset_processor{options, registry}.run();
  EXPECT_FALSE(results.empty());
  for (const auto& r : results)
    EXPECT_TRUE(r.success) << r.meta_path << ": " << r.error;
  fs::remove_all(out);
}
