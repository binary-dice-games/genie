// MIT License © 2026 Binary Dice Games
/**
 * @file test_demo_content.cpp
 * @brief Validates the committed demo asset pack (projects/demo/assets,
 *        spec/26_genie_app_and_demos DESIGN.md sections 5 and 7): channel
 *        sets, normal encoding, animation numbering, audio formats,
 *        loop seams, size budget, and that every .meta bakes to files
 *        that are not JSON (spec/40_binary_baked_assets).
 */
#include <gtest/gtest.h>

#include "src/baked/baked_file.hpp"
#include "src/baked/tileset_definition.hpp"
#include "src/toolchains/asset_processor.hpp"
#include "src/toolchains/builtin_toolchains.hpp"
#include "src/toolchains/texture_atlas_toolchain.hpp"

#include <nlohmann/json.hpp>
#include <stb_image.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace tc = bdg::genie::toolchains;
namespace genie = bdg::genie;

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

TEST(DemoContentImages, EveryImageHasTwoEqualSizedChannels) {
  // Colour and normal; no depth maps (spec/28_unified_deferred_rendering).
  for (const auto& [atlas, images] : scan_atlases()) {
    for (const auto& [name, img] : images) {
      ASSERT_EQ(img.channels.size(), 2u) << atlas << "/" << name;
      EXPECT_FALSE(img.channels.count(tc::atlas_channel::Depth)) << atlas << "/" << name;
      image color = load(img.channels.at(tc::atlas_channel::Albedo));
      image normal = load(img.channels.at(tc::atlas_channel::Normal));
      EXPECT_EQ(normal.w, color.w) << atlas << "/" << name;
      EXPECT_EQ(normal.h, color.h) << atlas << "/" << name;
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

// ── Tilesets (spec/30_tilemaps) ─────────────────────────────────────────────

namespace {

/// Every demo `.tileset`, generated from its .meta, decoded and re-expressed
/// as definition JSON.
std::map<std::string, nlohmann::json> load_tilesets() {
  const fs::path out_dir = fs::temp_directory_path() / "genie_demo_content_tilesets";
  tc::toolchain_registry registry;
  tc::register_builtin_toolchains(registry, "glslc");
  tc::asset_processor_options options;
  options.assets_dir = kAssets;
  options.output_dir = out_dir;
  options.only_dir = "tilesets";
  options.force = true;
  options.worker_count = 1;
  for (const auto& result : tc::asset_processor(options, registry).run())
    EXPECT_TRUE(result.success) << result.error;
  std::map<std::string, nlohmann::json> out;
  for (const auto& f : fs::directory_iterator(out_dir / "tilesets"))
    if (f.path().extension() == ".tileset") {
      // Read back through the engine decoder, as definition JSON.
      const auto bytes = genie::baked::read_file(f.path());
      out[f.path().filename().string()] =
          nlohmann::json::parse(genie::serialize_tileset(genie::baked::decode_tileset(bytes.data(), bytes.size())));
    }
  return out;
}

/// The image names an atlas source directory provides: its logical images
/// plus the "<base>@<col>,<row>" pieces its meta's "slices" cut (opaque or
/// not; the generator skips names the bake drops).
std::set<std::string> atlas_image_names(const std::string& atlas) {
  std::set<std::string> names;
  auto atlases = scan_atlases();
  auto it = atlases.find(atlas);
  if (it == atlases.end())
    return names;
  for (const auto& [name, img] : it->second)
    names.insert(name);
  std::ifstream in(kAssets / "textures" / (atlas + ".meta"));
  auto meta = nlohmann::json::parse(in);
  for (const auto& slice : meta.value("slices", nlohmann::json::array())) {
    const std::string base = slice["image"];
    auto src = it->second.find(base);
    if (src == it->second.end() || !src->second.channels.count(tc::atlas_channel::Albedo))
      continue;
    image img = load(src->second.channels.at(tc::atlas_channel::Albedo));
    const int tw = slice["tile_size"][0], th = slice["tile_size"][1];
    for (int r = 0; r * th < img.h; ++r)
      for (int c = 0; c * tw < img.w; ++c)
        names.insert(base + "@" + std::to_string(c) + "," + std::to_string(r));
  }
  return names;
}

} // namespace

TEST(DemoContentTilesets, ExpectedTilesetsExist) {
  auto sets = load_tilesets();
  for (const char* name : {"terrain.tileset", "village.tileset", "ramps.tileset", "walls.tileset"})
    EXPECT_TRUE(sets.count(name)) << name;
}

TEST(DemoContentTilesets, BakedTilesetsRoundTrip) {
  load_tilesets();  // bakes into the folder read below
  const fs::path dir = fs::temp_directory_path() / "genie_demo_content_tilesets" / "tilesets";
  for (const char* name : {"terrain.tileset", "village.tileset", "walls.tileset"}) {
    const auto bytes = genie::baked::read_file(dir / name);
    const auto def = genie::baked::decode_tileset(bytes.data(), bytes.size());
    EXPECT_EQ(genie::baked::encode_tileset(def), bytes) << name;
    genie::tileset_definition again;
    std::string error;
    ASSERT_TRUE(genie::parse_tileset(genie::serialize_tileset(def), again, error)) << name << ": " << error;
    EXPECT_EQ(again, def) << name;
  }
}

TEST(DemoContentTilesets, TilesReferenceExistingImagesAndGroups) {
  for (const auto& [file, ts] : load_tilesets()) {
    const std::string atlas = fs::path(ts["atlas"].get<std::string>()).stem().string();
    const auto images = atlas_image_names(atlas);
    ASSERT_FALSE(images.empty()) << file << ": atlas " << atlas;
    std::set<int> groups, buildings;
    for (const auto& g : ts["groups"]) {
      groups.insert(g["id"].get<int>());
      if (g.value("kind", "Terrain") == "Building")
        buildings.insert(g["id"].get<int>());
    }
    // A building's picture may have one image per side. The hall has none on
    // purpose: it shows as blocks.
    const auto drawn = [&](const std::string& image) {
      const auto side = images.lower_bound(image + "-");
      return image.empty() || image == "hall" || images.count(image) ||
          (side != images.end() && side->starts_with(image + "-"));
    };
    std::set<int> ids;
    for (const auto& t : ts["tiles"]) {
      EXPECT_TRUE(ids.insert(t["id"].get<int>()).second) << file << ": duplicate tile " << t["id"];
      if (buildings.count(t.value("group", 0))) {
        for (const char* view : {"image", "image_top", "image_side"})
          EXPECT_TRUE(drawn(t.value(view, ""))) << file << ": " << t["id"] << " " << view;
      } else {
        EXPECT_TRUE(images.count(t["image"].get<std::string>())) << file << ": " << t["image"];
      }
      if (t.contains("group"))
        EXPECT_TRUE(groups.count(t["group"].get<int>())) << file << ": tile " << t["id"];
      for (const auto& c : t.value("corners", nlohmann::json::array()))
        EXPECT_TRUE(groups.count(c.get<int>())) << file << ": tile " << t["id"] << " corner " << c;
    }
    EXPECT_GT(ts["next_tile_id"].get<int>(), *ids.rbegin()) << file;
  }
}

TEST(DemoContentTilesets, TerrainPairsHaveEveryCornerPattern) {
  for (const auto& [file, ts] : load_tilesets()) {
    constexpr size_t n = 4;
    // Pairs that have any transition must have all 2^n - 2 mixed patterns.
    std::map<std::pair<int, int>, std::set<std::vector<int>>> patterns;
    for (const auto& t : ts["tiles"]) {
      if (!t.contains("corners"))
        continue;
      std::vector<int> c = t["corners"].get<std::vector<int>>();
      ASSERT_EQ(c.size(), n) << file << ": tile " << t["id"];
      std::set<int> distinct(c.begin(), c.end());
      if (distinct.size() == 2)
        patterns[{*distinct.begin(), *distinct.rbegin()}].insert(c);
    }
    for (const auto& [pair, set] : patterns)
      EXPECT_EQ(set.size(), (size_t{1} << n) - 2) << file << ": pair " << pair.first << "/" << pair.second;
  }
}

TEST(DemoContentTilesets, StampLayoutsMatchTheirSizeAndGroup) {
  for (const auto& [file, ts] : load_tilesets()) {
    std::map<int, int> tile_group;
    for (const auto& t : ts["tiles"])
      tile_group[t["id"]] = t.value("group", 0);
    for (const auto& g : ts["groups"]) {
      if (g.value("kind", "Terrain") != "Stamp")
        continue;
      const auto size = g.value("size", std::vector<int>{1, 1});
      for (const auto& v : g["variants"]) {
        ASSERT_EQ(v.size(), static_cast<size_t>(size[0] * size[1])) << file << ": " << g["name"];
        for (const auto& id : v)
          if (id.get<int>() != 0)
            EXPECT_EQ(tile_group[id.get<int>()], g["id"].get<int>()) << file << ": " << g["name"];
      }
    }
  }
}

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

  // No baked JSON (spec/40_binary_baked_assets): only the bake cache, which
  // DESIGN "Scope" exempts, may parse as JSON.
  size_t checked = 0;
  for (const auto& f : fs::recursive_directory_iterator(out)) {
    if (!f.is_regular_file() || f.path().filename() == ".genie_asset_cache.json")
      continue;
    std::ifstream in(f.path(), std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_FALSE(nlohmann::json::accept(bytes)) << f.path() << " is JSON";
    ++checked;
  }
  EXPECT_GT(checked, 0u);
  fs::remove_all(out);
}

// ── No materials (spec/42_sprite_surface step 7) ────────────────────────────

namespace {

/// @brief 32-bit FNV-1a, the hash bison uses for `"name"_key`.
uint32_t fnv1a(const std::string& text) {
  uint32_t h = 2166136261u;
  for (unsigned char c : text) {
    h ^= c;
    h *= 16777619u;
  }
  return h;
}

} // namespace

TEST(DemoContentPack, NoSourceUsesMaterials) {
  // Sprites keep their image on the SpriteComponent: no demo source may name
  // the material component, its field or a material file -- as text or, in
  // binary scenes, as the class key's hash.
  const uint32_t component_hash = fnv1a("MaterialComponent");
  std::string hash_bytes(4, '\0');
  std::memcpy(hash_bytes.data(), &component_hash, 4); // keys are written little-endian
  size_t checked = 0;
  for (const auto& f : fs::recursive_directory_iterator(kAssets)) {
    if (!f.is_regular_file())
      continue;
    const std::string ext = f.path().extension().string();
    if (ext != ".scene" && ext != ".prefab" && ext != ".py" && ext != ".meta" && ext != ".animation" &&
        ext != ".json")
      continue;
    std::ifstream in(f.path(), std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_EQ(bytes.find("MaterialComponent"), std::string::npos) << f.path();
    EXPECT_EQ(bytes.find("material_name"), std::string::npos) << f.path();
    EXPECT_EQ(bytes.find(".mat\""), std::string::npos) << f.path();
    EXPECT_EQ(bytes.find(".mat'"), std::string::npos) << f.path();
    if (ext == ".scene" || ext == ".prefab")
      EXPECT_EQ(bytes.find(hash_bytes), std::string::npos) << f.path() << " holds the MaterialComponent key";
    ++checked;
  }
  EXPECT_GT(checked, 20u);
  EXPECT_FALSE(fs::exists(kAssets / "materials"));
}
