// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/baked/baked_atlas.hpp"
#include "src/baked/baked_file.hpp"
#include "src/math/direction_set.hpp"
#include "src/toolchains/asset_meta.hpp"
#include "src/toolchains/tests/test_support.hpp"
#include "src/toolchains/texture_atlas_toolchain.hpp"

#include <stb_image.h>
#include <stb_image_write.h>

#include <nlohmann/json.hpp>

#include <cmath>
#include <fstream>
#include <functional>
#include <memory>
#include <vector>

namespace toolchains = bdg::genie::toolchains;
using namespace bdg::bison;

namespace {

/// @brief The binary `.atlas` in @p output_dir re-expressed in the former
///        JSON manifest shape (centre pivots, empty animations and frame -1
///        omitted), so assertions can stay shape-based.
std::string manifest_as_json(const std::filesystem::path& output_dir) {
  bdg::genie::baked::atlas_data data;
  try {
    const auto bytes = bdg::genie::baked::read_file(output_dir / "atlas.atlas");
    data = bdg::genie::baked::decode_atlas(bytes.data(), bytes.size());
  } catch (const std::exception&) {
    return {};
  }
  nlohmann::ordered_json j;
  j["page_width"] = data.page_width;
  j["page_height"] = data.page_height;
  j["filter"] = data.filter;
  j["channels"] = {{"albedo", data.albedo_pages}, {"normal", data.normal_pages}};
  j["images"] = nlohmann::ordered_json::array();
  for (const auto& img : data.images) {
    nlohmann::ordered_json e{{"name", img.name}, {"page", img.page}, {"x", img.x}, {"y", img.y}, {"w", img.w}, {"h", img.h}};
    if (!img.anim.empty())
      e["anim"] = img.anim;
    if (img.frame >= 0)
      e["frame"] = img.frame;
    if (img.pivot_x != 0.5f || img.pivot_y != 0.5f)
      e["pivot"] = {static_cast<double>(img.pivot_x), static_cast<double>(img.pivot_y)};
    if (img.slice)
      e["slice"] = {{"source", img.slice->source}, {"col", img.slice->col}, {"row", img.slice->row},
          {"cols", img.slice->cols}, {"rows", img.slice->rows}};
    if (img.border != std::array<int32_t, 4>{})
      e["border"] = img.border;
    j["images"].push_back(e);
  }
  return j.dump();
}

} // namespace


// ── Naming convention parser ──────────────────────────────────────────────

TEST(ParseAtlasImageName, PlainAlbedo) {
  auto p = toolchains::parse_atlas_image_name("chair_color");
  ASSERT_TRUE(p.has_value());
  EXPECT_EQ(p->base_name, "chair");
  EXPECT_EQ(p->channel, toolchains::atlas_channel::Albedo);
  EXPECT_TRUE(p->anim_name.empty());
  EXPECT_EQ(p->frame, -1);
}

TEST(ParseAtlasImageName, AlbedoSpelledOut) {
  auto p = toolchains::parse_atlas_image_name("chair_albedo");
  ASSERT_TRUE(p.has_value());
  EXPECT_EQ(p->channel, toolchains::atlas_channel::Albedo);
}

TEST(ParseAtlasImageName, Normal) {
  auto p = toolchains::parse_atlas_image_name("chair_normal");
  ASSERT_TRUE(p.has_value());
  EXPECT_EQ(p->base_name, "chair");
  EXPECT_EQ(p->channel, toolchains::atlas_channel::Normal);
}

TEST(ParseAtlasImageName, Depth) {
  auto p = toolchains::parse_atlas_image_name("chair_depth");
  ASSERT_TRUE(p.has_value());
  EXPECT_EQ(p->channel, toolchains::atlas_channel::Depth);
}

TEST(ParseAtlasImageName, BaseNameWithUnderscore) {
  auto p = toolchains::parse_atlas_image_name("big_chair_color");
  ASSERT_TRUE(p.has_value());
  EXPECT_EQ(p->base_name, "big_chair");
  EXPECT_EQ(p->channel, toolchains::atlas_channel::Albedo);
}

TEST(ParseAtlasImageName, AnimationFrame) {
  auto p = toolchains::parse_atlas_image_name("enemy_color_attack_01");
  ASSERT_TRUE(p.has_value());
  EXPECT_EQ(p->base_name, "enemy");
  EXPECT_EQ(p->channel, toolchains::atlas_channel::Albedo);
  EXPECT_EQ(p->anim_name, "attack");
  EXPECT_EQ(p->frame, 1);
  EXPECT_EQ(toolchains::atlas_logical_image_name(*p), "enemy_attack_01");
}

TEST(ParseAtlasImageName, HyphenatedAnimationTokenStaysWhole) {
  // spec/26_genie_app_and_demos/DESIGN.md section 5.1: "<action>-<direction>".
  auto p = toolchains::parse_atlas_image_name("hero_color_walk-down_03");
  ASSERT_TRUE(p.has_value());
  EXPECT_EQ(p->base_name, "hero");
  EXPECT_EQ(p->anim_name, "walk-down");
  EXPECT_EQ(p->frame, 3);
  EXPECT_EQ(toolchains::atlas_logical_image_name(*p), "hero_walk-down_03");
}

TEST(ParseAtlasImageName, AnimationFrameNormalChannel) {
  auto p = toolchains::parse_atlas_image_name("enemy_normal_attack_01");
  ASSERT_TRUE(p.has_value());
  EXPECT_EQ(p->channel, toolchains::atlas_channel::Normal);
  EXPECT_EQ(p->anim_name, "attack");
  EXPECT_EQ(p->frame, 1);
}

TEST(ParseAtlasImageName, NoChannelTokenIsRejected) {
  EXPECT_FALSE(toolchains::parse_atlas_image_name("chair").has_value());
}

TEST(ParseAtlasImageName, ChannelTokenAloneIsRejected) {
  EXPECT_FALSE(toolchains::parse_atlas_image_name("color").has_value());
}

TEST(ParseAtlasImageName, NonNumericSuffixFoldsIntoAnimNameWithNoFrame) {
  auto p = toolchains::parse_atlas_image_name("door_color_open");
  ASSERT_TRUE(p.has_value());
  EXPECT_EQ(p->base_name, "door");
  EXPECT_EQ(p->anim_name, "open");
  EXPECT_EQ(p->frame, -1);
}

// ── End-to-end packing ─────────────────────────────────────────────────────

namespace {

void write_solid_png(const std::filesystem::path& path, int w, int h, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
  std::vector<uint8_t> pixels(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
  for (size_t i = 0; i < pixels.size(); i += 4) {
    pixels[i + 0] = r;
    pixels[i + 1] = g;
    pixels[i + 2] = b;
    pixels[i + 3] = a;
  }
  ASSERT_TRUE(stbi_write_png(path.string().c_str(), w, h, 4, pixels.data(), w * 4));
}

struct TextureAtlasToolchainTest : public ::testing::Test {
  std::filesystem::path images_dir;
  std::filesystem::path output_dir;
  toolchains::texture_atlas_toolchain toolchain;

  void SetUp() override {
    std::string label = ::testing::UnitTest::GetInstance()->current_test_info()->name();
    images_dir = toolchains::test::make_temp_dir(label + "_images");
    output_dir = toolchains::test::make_temp_dir(label + "_out");
  }

  void TearDown() override {
    std::error_code ec;
    std::filesystem::remove_all(images_dir, ec);
    std::filesystem::remove_all(output_dir, ec);
  }

  // Mirrors ShaderToolchainTest::make_input() (test_shader_toolchain.cpp):
  // builds a real .meta file and parses it via parse_asset_meta() rather
  // than hand-constructing a bison::dynamic_ptr, so this test exercises the
  // same "toolchain-specific fields read straight out of the parsed .meta"
  // path process() actually runs in production.
  /// @param extra_fields  Further `.meta` members, e.g. `", \"filter\": \"nearest\""`.
  toolchains::toolchain_input make_input(int32_t page_size = 256, const std::string& extra_fields = "") {
    std::filesystem::path meta_path = output_dir / "atlas.meta";
    std::ofstream meta_file(meta_path, std::ios::trunc);
    meta_file << "{\"toolchain\": \"texture_atlas\", \"sources\": [{\"role\": \"images\", \"path\": \""
              << images_dir.generic_string() << "\"}], \"output_name\": \"atlas\", \"page_size\": " << page_size << extra_fields << "}";
    meta_file.close();
    std::string error;
    auto meta = toolchains::parse_asset_meta(meta_path, error);
    EXPECT_TRUE(meta.has_value()) << error;
    return toolchains::toolchain_input{meta->output_name, meta->raw, {{"images", images_dir}}, output_dir};
  }
};

} // namespace

TEST_F(TextureAtlasToolchainTest, PacksAlbedoOnlyImagesAndWritesManifest) {
  write_solid_png(images_dir / "chair_color.png", 8, 8, 255, 0, 0, 255);
  write_solid_png(images_dir / "table_color.png", 8, 8, 0, 255, 0, 255);

  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(), outputs, error)) << error;

  EXPECT_TRUE(std::filesystem::exists(output_dir / "atlas.albedo.0.png"));
  EXPECT_FALSE(std::filesystem::exists(output_dir / "atlas.normal.0.png"));
  EXPECT_FALSE(std::filesystem::exists(output_dir / "atlas.depth.0.png"));
  EXPECT_TRUE(std::filesystem::exists(output_dir / "atlas.thumbnails" / "chair.png"));
  EXPECT_TRUE(std::filesystem::exists(output_dir / "atlas.thumbnails" / "table.png"));
  ASSERT_TRUE(std::filesystem::exists(output_dir / "atlas.atlas"));

  std::string manifest_text = manifest_as_json(output_dir);
  auto manifest = extensions::from_json(manifest_text);
  ASSERT_NE(manifest, nullptr);
  EXPECT_EQ(manifest->get_as<int32_t>("page_width"_key, 0), 32); // two 10x10 padded rects
  EXPECT_EQ(manifest->get_as<int32_t>("page_height"_key, 0), 16);

  auto* channels = manifest->findField<dynamic_ptr>("channels"_key);
  ASSERT_NE(channels, nullptr);
  EXPECT_EQ((*channels)->get_as<int32_t>("albedo"_key, -1), 1);
  EXPECT_EQ((*channels)->get_as<int32_t>("normal"_key, -1), 0);
  EXPECT_EQ((*channels)->findField("depth"_key), nullptr);

  auto* images = manifest->findField<dynamic_ptr>("images"_key);
  ASSERT_NE(images, nullptr);
  ASSERT_EQ((*images)->size(), 2u);
}

// ── Baked lookup tables (spec/64_directional_sprites section 5.1) ──────────

TEST_F(TextureAtlasToolchainTest, AnimationFramesAreConsecutiveInFrameOrder) {
  // Packed tallest first, so without ordering the frames would be scattered.
  write_solid_png(images_dir / "hero_color_walk_10.png", 8, 24, 255, 0, 0, 255);
  write_solid_png(images_dir / "hero_color_walk_2.png", 8, 8, 255, 0, 0, 255);
  write_solid_png(images_dir / "hero_color_walk_4.png", 8, 16, 255, 0, 0, 255); // 3 is missing
  write_solid_png(images_dir / "crate_color.png", 8, 20, 0, 255, 0, 255);
  write_solid_png(images_dir / "apple_color.png", 8, 4, 0, 255, 0, 255);

  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(), outputs, error)) << error;
  const auto bytes = bdg::genie::baked::read_file(output_dir / "atlas.atlas");
  const auto data = bdg::genie::baked::decode_atlas(bytes.data(), bytes.size());

  ASSERT_EQ(data.sequences.size(), 1u);
  const auto& walk = data.sequences[0];
  EXPECT_EQ(walk.name, "hero_walk");
  ASSERT_EQ(walk.count, 3);
  EXPECT_EQ(data.images[static_cast<size_t>(walk.first)].name, "hero_walk_02");
  EXPECT_EQ(data.images[static_cast<size_t>(walk.first) + 1].name, "hero_walk_04");
  EXPECT_EQ(data.images[static_cast<size_t>(walk.first) + 2].name, "hero_walk_10");

  std::vector<std::string> names;
  for (const int32_t i : data.images_by_name)
    names.push_back(data.images[static_cast<size_t>(i)].name);
  EXPECT_EQ(names, (std::vector<std::string>{"apple", "crate", "hero_walk_02", "hero_walk_04", "hero_walk_10"}));
}

// ── Direction sets (spec/64_directional_sprites sections 2.2, 2.3) ────────

namespace {

bdg::genie::baked::atlas_data read_atlas(const std::filesystem::path& output_dir) {
  const auto bytes = bdg::genie::baked::read_file(output_dir / "atlas.atlas");
  return bdg::genie::baked::decode_atlas(bytes.data(), bytes.size());
}

/// The names of the images the eight whole directions of @p set show at
/// @p frame; a mirrored one starts with "~".
std::vector<std::string> slots_of(
    const bdg::genie::baked::atlas_data& data, const bdg::genie::baked::atlas_set_record& set, int32_t frame = 0) {
  std::vector<std::string> names;
  for (size_t slot = 0; slot < set.first.size(); slot += 2)
    names.push_back((set.mirrored >> slot & 1 ? "~" : "") + data.images[static_cast<size_t>(set.first[slot] + frame)].name);
  return names;
}

} // namespace

TEST_F(TextureAtlasToolchainTest, DirectionNamesFormSets) {
  for (const char* direction : {"down", "right", "up", "left"}) {
    write_solid_png(images_dir / (std::string{"tree-"} + direction + "_color.png"), 8, 16, 1, 2, 3, 255);
    for (const char* frame : {"_01", "_02"})
      write_solid_png(images_dir / (std::string{"hero_color_walk-"} + direction + frame + ".png"), 8, 8, 1, 2, 3, 255);
  }
  write_solid_png(images_dir / "sign-up_color.png", 8, 8, 1, 2, 3, 255); // alone: no set

  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(), outputs, error)) << error;
  const auto data = read_atlas(output_dir);
  ASSERT_EQ(data.sets.size(), 2u);
  const auto& walk = data.sets[0];
  EXPECT_EQ(walk.name, "hero_walk");
  EXPECT_TRUE(walk.animated);
  EXPECT_EQ(walk.count, 2);
  EXPECT_EQ(slots_of(data, walk, 1),
      (std::vector<std::string>{"hero_walk-down_02", "hero_walk-right_02", "hero_walk-right_02", "hero_walk-up_02",
          "hero_walk-up_02", "hero_walk-left_02", "hero_walk-left_02", "hero_walk-down_02"}));
  EXPECT_EQ(data.sets[1].name, "tree");
  EXPECT_FALSE(data.sets[1].animated);
  EXPECT_TRUE(data.sets[1].same_box);
  EXPECT_TRUE(data.sets[1].same_collider);
}

TEST_F(TextureAtlasToolchainTest, DeclaredSetsMirrorAndClaimTheirMembers) {
  // "cube_go-up" is a clip with three directions of its own; its "up-left"
  // must not read as "cube_go" facing up-left.
  for (const char* name : {"go-up-down", "go-up-left", "go-up-up", "go-down"})
    write_solid_png(images_dir / (std::string{"cube_color_"} + name + "_01.png"), 8, 8, 1, 2, 3, 255);

  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(
      make_input(256, R"(, "directions": [{"image": "cube_go-up", "mirror": true}])"), outputs, error))
      << error;
  const auto data = read_atlas(output_dir);
  ASSERT_EQ(data.sets.size(), 1u);
  EXPECT_EQ(data.sets[0].name, "cube_go-up");
  EXPECT_EQ(slots_of(data, data.sets[0]),
      (std::vector<std::string>{"cube_go-up-down_01", "~cube_go-up-left_01", "~cube_go-up-left_01", "cube_go-up-up_01",
          "cube_go-up-up_01", "cube_go-up-left_01", "cube_go-up-left_01", "cube_go-up-down_01"}));
}

TEST_F(TextureAtlasToolchainTest, SixteenDirectionsFillEverySlot) {
  for (const std::string_view direction : bdg::genie::kDirectionNames)
    write_solid_png(images_dir / ("ship-" + std::string{direction} + "_color.png"), 8, 8, 1, 2, 3, 255);
  write_solid_png(images_dir / "boat-down_color.png", 8, 8, 1, 2, 3, 255);
  write_solid_png(images_dir / "boat-right_color.png", 8, 8, 1, 2, 3, 255);

  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(), outputs, error)) << error;
  const auto data = read_atlas(output_dir);
  ASSERT_EQ(data.sets.size(), 2u);
  EXPECT_EQ(data.sets[0].name, "boat");
  EXPECT_EQ(data.sets[0].directions, 8);
  const auto& ship = data.sets[1];
  EXPECT_EQ(ship.name, "ship");
  EXPECT_EQ(ship.directions, 16);
  for (size_t slot = 0; slot < ship.first.size(); ++slot)
    EXPECT_EQ(data.images[static_cast<size_t>(ship.first[slot])].name,
        "ship-" + std::string{bdg::genie::kDirectionNames[slot]});
}

TEST_F(TextureAtlasToolchainTest, NamePatternReadsOtherFileNames) {
  // Compass names clockwise from the front, as many art packs have them.
  for (const char* direction : {"S", "E", "N", "W"})
    for (const char* frame : {"0", "1"})
      write_solid_png(images_dir / (std::string{"knight_go-up_"} + direction + "_" + frame + ".png"), 8, 8, 1, 2, 3, 255);
  write_solid_png(images_dir / "knight_go-up_S_0_normal.png", 8, 8, 128, 128, 255, 255);
  write_solid_png(images_dir / "tree_S.png", 8, 16, 1, 2, 3, 255);
  write_solid_png(images_dir / "crate.png", 8, 16, 1, 2, 3, 255);

  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(256, R"(,
      "name_pattern": ["{name}_{animation}_{direction}_{frame}[_{channel}]", "{name}[_{direction}]"],
      "direction_names": ["S", "E", "N", "W"],
      "pivots": [{"image": "knight", "pivot": [0.5, 1.0]}, {"image": "tree-down", "pivot": [0.5, 1.0]}])"),
      outputs, error))
      << error;
  const auto data = read_atlas(output_dir);
  // A set per {direction}, also of one image and of a clip that reads like one.
  ASSERT_EQ(data.sets.size(), 2u);
  EXPECT_EQ(data.sets[0].name, "knight_go-up");
  EXPECT_EQ(data.sets[0].count, 2);
  EXPECT_EQ(slots_of(data, data.sets[0], 1)[2], "knight_go-up-right_01");
  EXPECT_EQ(data.sets[1].name, "tree");
  EXPECT_EQ(slots_of(data, data.sets[1])[4], "tree-down");
  EXPECT_EQ(data.normal_pages, 1);

  // A file that fits no pattern stops the bake.
  EXPECT_FALSE(toolchain.process(
      make_input(256, R"(, "name_pattern": "{name}_{animation}_{direction}_{frame}")"), outputs, error));
  EXPECT_NE(error.find("does not match \"name_pattern\""), std::string::npos) << error;
}

TEST_F(TextureAtlasToolchainTest, RealNamesAndUnequalFramesFormNoSet) {
  write_solid_png(images_dir / "arrow_color.png", 8, 8, 1, 2, 3, 255);
  write_solid_png(images_dir / "arrow-down_color.png", 8, 8, 1, 2, 3, 255);
  write_solid_png(images_dir / "arrow-up_color.png", 8, 8, 1, 2, 3, 255);
  write_solid_png(images_dir / "hero_color_run-down_01.png", 8, 8, 1, 2, 3, 255);
  write_solid_png(images_dir / "hero_color_run-up_02.png", 8, 8, 1, 2, 3, 255);

  std::vector<std::filesystem::path> outputs;
  std::string error;
  ::testing::internal::CaptureStderr();
  const bool ok = toolchain.process(make_input(), outputs, error);
  const std::string warnings = ::testing::internal::GetCapturedStderr();
  ASSERT_TRUE(ok) << error;
  EXPECT_TRUE(read_atlas(output_dir).sets.empty());
  EXPECT_NE(warnings.find("image \"arrow\" exists"), std::string::npos) << warnings;
  EXPECT_NE(warnings.find("\"hero_run\" have different frame numbers"), std::string::npos) << warnings;
}

TEST_F(TextureAtlasToolchainTest, SetFlagsCompareTheDrawnBoxAndCollider) {
  write_solid_png(images_dir / "car-right_color.png", 12, 8, 1, 2, 3, 255);
  write_solid_png(images_dir / "car-down_color.png", 8, 12, 1, 2, 3, 255);
  write_solid_png(images_dir / "lamp-right_color.png", 8, 8, 1, 2, 3, 255);
  write_solid_png(images_dir / "post-right_color.png", 8, 8, 1, 2, 3, 255);
  write_solid_png(images_dir / "post-left_color.png", 8, 8, 1, 2, 3, 255);

  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(256, R"(, "directions": [{"image": "lamp", "mirror": true}],
      "pivots": [{"image": "lamp-right", "pivot": [0.25, 1.0]}],
      "colliders": [{"image": "post-right", "box_px": [0, 0, 4, 4]}, {"image": "post-left", "box_px": [4, 0, 4, 4]}])"),
      outputs, error))
      << error;
  const auto data = read_atlas(output_dir);
  ASSERT_EQ(data.sets.size(), 3u);
  EXPECT_EQ(data.sets[0].name, "car");
  EXPECT_FALSE(data.sets[0].same_box);
  EXPECT_FALSE(data.sets[0].same_collider);
  EXPECT_EQ(data.sets[1].name, "lamp"); // mirrored: the pivot moves across
  EXPECT_FALSE(data.sets[1].same_box);
  EXPECT_EQ(data.sets[2].name, "post");
  EXPECT_TRUE(data.sets[2].same_box);
  EXPECT_FALSE(data.sets[2].same_collider);
}

TEST_F(TextureAtlasToolchainTest, BadDirectionsFail) {
  write_solid_png(images_dir / "tree-down_color.png", 8, 8, 1, 2, 3, 255);
  for (const char* entry : {R"([{"mirror": true}])", R"([{"image": "tree", "mirror": 1}])", R"([{"image": "bush"}])",
           R"([{"image": "tree"}, {"image": "tree"}])", R"("tree")"}) {
    std::vector<std::filesystem::path> outputs;
    std::string error;
    EXPECT_FALSE(toolchain.process(make_input(256, std::string{", \"directions\": "} + entry), outputs, error)) << entry;
    EXPECT_NE(error.find("directions"), std::string::npos) << error;
    EXPECT_FALSE(std::filesystem::exists(output_dir / "atlas.atlas"));
  }
}

TEST_F(TextureAtlasToolchainTest, SharesLayoutAcrossAlbedoNormalChannels) {
  write_solid_png(images_dir / "chair_color.png", 8, 8, 255, 0, 0, 255);
  write_solid_png(images_dir / "chair_normal.png", 8, 8, 10, 20, 30, 255);

  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(), outputs, error)) << error;

  ASSERT_TRUE(std::filesystem::exists(output_dir / "atlas.normal.0.png"));

  std::string manifest_text = manifest_as_json(output_dir);
  auto manifest = extensions::from_json(manifest_text);
  auto* images = manifest->findField<dynamic_ptr>("images"_key);
  ASSERT_NE(images, nullptr);
  ASSERT_EQ((*images)->size(), 1u);
  field& first = (**images)[0];
  ASSERT_TRUE(first.is<dynamic_ptr>());
  auto chair = first.as<dynamic_ptr>();
  int page = chair->get_as<int32_t>("page"_key, -1);
  int x = chair->get_as<int32_t>("x"_key, -1);
  int y = chair->get_as<int32_t>("y"_key, -1);
  ASSERT_GE(page, 0);

  // The albedo/normal pages must agree on the packed rect: sample the
  // recorded (page, x, y) from each page image and confirm it matches the
  // corresponding solid source color.
  int w = 0, h = 0, comp = 0;
  unsigned char* albedo = stbi_load((output_dir / "atlas.albedo.0.png").string().c_str(), &w, &h, &comp, 4);
  ASSERT_NE(albedo, nullptr);
  size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4;
  EXPECT_EQ(albedo[idx + 0], 255);
  EXPECT_EQ(albedo[idx + 1], 0);
  EXPECT_EQ(albedo[idx + 2], 0);
  stbi_image_free(albedo);

  unsigned char* normal = stbi_load((output_dir / "atlas.normal.0.png").string().c_str(), &w, &h, &comp, 4);
  ASSERT_NE(normal, nullptr);
  EXPECT_EQ(normal[idx + 0], 10);
  EXPECT_EQ(normal[idx + 1], 20);
  EXPECT_EQ(normal[idx + 2], 30);
  stbi_image_free(normal);
}

TEST_F(TextureAtlasToolchainTest, DepthSourcesAreIgnored) {
  // spec/28_unified_deferred_rendering: legacy *_depth sources still bake,
  // but no depth pages or manifest channel are written.
  write_solid_png(images_dir / "chair_color.png", 8, 8, 255, 0, 0, 255);
  write_solid_png(images_dir / "chair_depth.png", 8, 8, 40, 40, 40, 255);

  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(), outputs, error)) << error;
  EXPECT_FALSE(std::filesystem::exists(output_dir / "atlas.depth.0.png"));
  for (const auto& out : outputs)
    EXPECT_EQ(out.filename().string().find(".depth."), std::string::npos) << out;

  std::string manifest_text = manifest_as_json(output_dir);
  auto manifest = extensions::from_json(manifest_text);
  ASSERT_NE(manifest, nullptr);
  auto* channels = manifest->findField<dynamic_ptr>("channels"_key);
  ASSERT_NE(channels, nullptr);
  EXPECT_EQ((*channels)->findField("depth"_key), nullptr);
  auto* images = manifest->findField<dynamic_ptr>("images"_key);
  ASSERT_NE(images, nullptr);
  EXPECT_EQ((*images)->size(), 1u);
}

TEST_F(TextureAtlasToolchainTest, MismatchedChannelResolutionIsResampledNotRejected) {
  // A normal source doesn't need to be authored at its logical
  // image's exact albedo resolution -- content authors realistically won't
  // always match pixel-for-pixel, so a mismatch is resampled to fit rather
  // than a toolchain error.
  write_solid_png(images_dir / "chair_color.png", 32, 32, 200, 0, 0, 255);
  write_solid_png(images_dir / "chair_normal.png", 4, 4, 10, 20, 30, 255);

  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(), outputs, error)) << error;
  ASSERT_TRUE(std::filesystem::exists(output_dir / "atlas.normal.0.png"));

  std::string manifest_text = manifest_as_json(output_dir);
  auto manifest = extensions::from_json(manifest_text);
  auto* images = manifest->findField<dynamic_ptr>("images"_key);
  ASSERT_NE(images, nullptr);
  ASSERT_EQ((*images)->size(), 1u);
  field& first = (**images)[0];
  auto chair = first.as<dynamic_ptr>();
  // Sample the rect's center, well clear of its 1px clamped padding border.
  int cx = chair->get_as<int32_t>("x"_key, 0) + chair->get_as<int32_t>("w"_key, 0) / 2;
  int cy = chair->get_as<int32_t>("y"_key, 0) + chair->get_as<int32_t>("h"_key, 0) / 2;

  int w = 0, h = 0, comp = 0;
  unsigned char* normal = stbi_load((output_dir / "atlas.normal.0.png").string().c_str(), &w, &h, &comp, 4);
  ASSERT_NE(normal, nullptr);
  // A uniform-color source resampled to any size stays that same color, so
  // the packed rect's resampled content is still checkable exactly.
  size_t idx = (static_cast<size_t>(cy) * static_cast<size_t>(w) + static_cast<size_t>(cx)) * 4;
  EXPECT_EQ(normal[idx + 0], 10);
  EXPECT_EQ(normal[idx + 1], 20);
  EXPECT_EQ(normal[idx + 2], 30);
  stbi_image_free(normal);
}

TEST_F(TextureAtlasToolchainTest, OpensAdditionalPageWhenFirstPageFills) {
  // Four 200x200 images can't all fit on one 256x256 page -- forces a
  // second page to be opened.
  write_solid_png(images_dir / "a_color.png", 200, 200, 255, 0, 0, 255);
  write_solid_png(images_dir / "b_color.png", 200, 200, 0, 255, 0, 255);
  write_solid_png(images_dir / "c_color.png", 200, 200, 0, 0, 255, 255);

  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(256), outputs, error)) << error;

  EXPECT_TRUE(std::filesystem::exists(output_dir / "atlas.albedo.0.png"));
  EXPECT_TRUE(std::filesystem::exists(output_dir / "atlas.albedo.1.png"));
}

TEST_F(TextureAtlasToolchainTest, PageShrinksToSmallestPowerOfTwoThatFits) {
  write_solid_png(images_dir / "a_color.png", 60, 20, 255, 0, 0, 255);
  write_solid_png(images_dir / "a_normal.png", 60, 20, 128, 128, 255, 255);

  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(4096), outputs, error)) << error;

  auto manifest = extensions::from_json(manifest_as_json(output_dir));
  EXPECT_EQ(manifest->get_as<int32_t>("page_width"_key, 0), 64);
  EXPECT_EQ(manifest->get_as<int32_t>("page_height"_key, 0), 32);
  for (const char* page : {"atlas.albedo.0.png", "atlas.normal.0.png"}) {
    int w = 0, h = 0, comp = 0;
    ASSERT_TRUE(stbi_info((output_dir / page).string().c_str(), &w, &h, &comp)) << page;
    EXPECT_EQ(w, 64) << page;
    EXPECT_EQ(h, 32) << page;
  }
}

TEST_F(TextureAtlasToolchainTest, ShrinkingNeverAddsPages) {
  // Three 202x202 padded rects need three 256 pages; a smaller page holds
  // none, and 512 is above the maximum.
  write_solid_png(images_dir / "a_color.png", 200, 200, 255, 0, 0, 255);
  write_solid_png(images_dir / "b_color.png", 200, 200, 0, 255, 0, 255);
  write_solid_png(images_dir / "c_color.png", 200, 200, 0, 0, 255, 255);

  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(256), outputs, error)) << error;

  auto manifest = extensions::from_json(manifest_as_json(output_dir));
  EXPECT_EQ(manifest->get_as<int32_t>("page_width"_key, 0), 256);
  EXPECT_EQ(manifest->get_as<int32_t>("page_height"_key, 0), 256);
  auto* channels = manifest->findField<dynamic_ptr>("channels"_key);
  EXPECT_EQ((*channels)->get_as<int32_t>("albedo"_key, -1), 3);
}

TEST_F(TextureAtlasToolchainTest, PageWidthAndHeightAreLimitedSeparately) {
  // Three 66x18 padded rects: at most 80 wide, so they stack.
  for (const char* name : {"a", "b", "c"})
    write_solid_png(images_dir / (std::string{name} + "_color.png"), 64, 16, 255, 0, 0, 255);

  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(4096, ", \"page_width\": 80"), outputs, error)) << error;

  auto manifest = extensions::from_json(manifest_as_json(output_dir));
  EXPECT_EQ(manifest->get_as<int32_t>("page_width"_key, 0), 80);
  EXPECT_EQ(manifest->get_as<int32_t>("page_height"_key, 0), 64);
  int w = 0, h = 0, comp = 0;
  ASSERT_TRUE(stbi_info((output_dir / "atlas.albedo.0.png").string().c_str(), &w, &h, &comp));
  EXPECT_EQ(w, 80);
  EXPECT_EQ(h, 64);
}

TEST_F(TextureAtlasToolchainTest, RebakeRemovesPagesItNoLongerWrites) {
  for (const char* name : {"a", "b", "c"}) {
    write_solid_png(images_dir / (std::string{name} + "_color.png"), 200, 200, 255, 0, 0, 255);
    write_solid_png(images_dir / (std::string{name} + "_normal.png"), 200, 200, 128, 128, 255, 255);
  }
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(256), outputs, error)) << error;
  ASSERT_TRUE(std::filesystem::exists(output_dir / "atlas.albedo.2.png"));

  ASSERT_TRUE(toolchain.process(make_input(1024), outputs, error)) << error; // one page now
  for (const char* channel : {"albedo", "normal"}) {
    EXPECT_TRUE(std::filesystem::exists(output_dir / (std::string{"atlas."} + channel + ".0.png")));
    EXPECT_FALSE(std::filesystem::exists(output_dir / (std::string{"atlas."} + channel + ".1.png")));
    EXPECT_FALSE(std::filesystem::exists(output_dir / (std::string{"atlas."} + channel + ".2.png")));
  }
}

TEST_F(TextureAtlasToolchainTest, ImageTooLargeForPageFailsCleanly) {
  write_solid_png(images_dir / "huge_color.png", 300, 300, 255, 0, 0, 255);

  std::vector<std::filesystem::path> outputs;
  std::string error;
  EXPECT_FALSE(toolchain.process(make_input(256), outputs, error));
  EXPECT_FALSE(error.empty());
}

TEST_F(TextureAtlasToolchainTest, MissingAlbedoFailsCleanly) {
  write_solid_png(images_dir / "chair_normal.png", 8, 8, 10, 20, 30, 255);

  std::vector<std::filesystem::path> outputs;
  std::string error;
  EXPECT_FALSE(toolchain.process(make_input(), outputs, error));
  EXPECT_FALSE(error.empty());
}

TEST_F(TextureAtlasToolchainTest, UnrecognizedFileNameFailsCleanly) {
  write_solid_png(images_dir / "mystery.png", 8, 8, 1, 2, 3, 255);

  std::vector<std::filesystem::path> outputs;
  std::string error;
  EXPECT_FALSE(toolchain.process(make_input(), outputs, error));
  EXPECT_FALSE(error.empty());
}

TEST_F(TextureAtlasToolchainTest, NotADirectorySourceFailsCleanly) {
  auto file_path = toolchains::test::make_temp_dir("not_a_dir_holder") / "x";
  std::ofstream f(file_path, std::ios::trunc);
  f << "not a directory";
  f.close();

  toolchains::toolchain_input input{"atlas", {}, {{"images", file_path}}, output_dir};

  std::vector<std::filesystem::path> outputs;
  std::string error;
  EXPECT_FALSE(toolchain.process(input, outputs, error));
  EXPECT_FALSE(error.empty());
}

// ── Filter and padding (spec/26_genie_app_and_demos G1) ─────────────────

namespace {

std::string read_manifest_filter(const std::filesystem::path& output_dir) {
  std::string text = manifest_as_json(output_dir);
  auto manifest = extensions::from_json(text);
  return manifest ? manifest->get_as<std::string>("filter"_key, std::string{"<missing>"}) : "<unparsed>";
}

} // namespace

TEST_F(TextureAtlasToolchainTest, FilterDefaultsToLinearInManifest) {
  write_solid_png(images_dir / "chair_color.png", 8, 8, 255, 0, 0, 255);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(), outputs, error)) << error;
  EXPECT_EQ(read_manifest_filter(output_dir), "linear");
}

TEST_F(TextureAtlasToolchainTest, NearestFilterIsRecordedInManifest) {
  write_solid_png(images_dir / "chair_color.png", 8, 8, 255, 0, 0, 255);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(256, ", \"filter\": \"nearest\""), outputs, error)) << error;
  EXPECT_EQ(read_manifest_filter(output_dir), "nearest");
}

TEST_F(TextureAtlasToolchainTest, UnknownFilterFailsCleanly) {
  write_solid_png(images_dir / "chair_color.png", 8, 8, 255, 0, 0, 255);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  EXPECT_FALSE(toolchain.process(make_input(256, ", \"filter\": \"cubic\""), outputs, error));
  EXPECT_NE(error.find("filter"), std::string::npos);
}

TEST_F(TextureAtlasToolchainTest, OutOfRangePaddingFailsCleanly) {
  write_solid_png(images_dir / "chair_color.png", 8, 8, 255, 0, 0, 255);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  EXPECT_FALSE(toolchain.process(make_input(256, ", \"padding\": -1"), outputs, error));
  EXPECT_NE(error.find("padding"), std::string::npos);
}

TEST_F(TextureAtlasToolchainTest, PaddingExtrudesEdgePixelsAndKeepsRectSize) {
  // 4x4 image: left column red, everything else blue.
  constexpr int kW = 4, kPadding = 3;
  std::vector<uint8_t> pixels(kW * kW * 4);
  for (int y = 0; y < kW; ++y)
    for (int x = 0; x < kW; ++x) {
      uint8_t* p = &pixels[static_cast<size_t>((y * kW + x) * 4)];
      p[0] = x == 0 ? 255 : 0;
      p[1] = 0;
      p[2] = x == 0 ? 0 : 255;
      p[3] = 255;
    }
  ASSERT_TRUE(stbi_write_png((images_dir / "tile_color.png").string().c_str(), kW, kW, 4, pixels.data(), kW * 4));

  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(64, ", \"padding\": 3, \"filter\": \"nearest\""), outputs, error))
      << error;

  std::string text = manifest_as_json(output_dir);
  auto manifest = extensions::from_json(text);
  ASSERT_NE(manifest, nullptr);
  auto* images = manifest->findField<dynamic_ptr>("images"_key);
  ASSERT_NE(images, nullptr);
  // "images" is a JSON array of {"name", "page", "x", "y", "w", "h"}.
  const dynamic_ptr* tile = (*images)->findField<dynamic_ptr>(bdg::bison::key_t{0U});
  ASSERT_NE(tile, nullptr);
  ASSERT_EQ((*tile)->get_as<std::string>("name"_key, ""), "tile");
  const int x0 = (*tile)->get_as<int32_t>("x"_key, -1);
  const int y0 = (*tile)->get_as<int32_t>("y"_key, -1);
  EXPECT_EQ((*tile)->get_as<int32_t>("w"_key, -1), kW);
  EXPECT_EQ((*tile)->get_as<int32_t>("h"_key, -1), kW);
  ASSERT_GE(x0, kPadding);
  ASSERT_GE(y0, kPadding);

  int pw = 0, ph = 0, comp = 0;
  unsigned char* page = stbi_load((output_dir / "atlas.albedo.0.png").string().c_str(), &pw, &ph, &comp, 4);
  ASSERT_NE(page, nullptr);
  auto px = [&](int x, int y) { return page + (static_cast<size_t>(y) * static_cast<size_t>(pw) + static_cast<size_t>(x)) * 4; };
  // The full padding band left of the image repeats the red left column...
  for (int d = 1; d <= kPadding; ++d) {
    EXPECT_EQ(px(x0 - d, y0 + 1)[0], 255) << "left padding column " << d;
    EXPECT_EQ(px(x0 - d, y0 + 1)[2], 0) << "left padding column " << d;
  }
  // ...right of it repeats the blue right column, including the corners.
  EXPECT_EQ(px(x0 + kW + kPadding - 1, y0 + kW + kPadding - 1)[2], 255);
  EXPECT_EQ(px(x0 - kPadding, y0 - kPadding)[0], 255);
  stbi_image_free(page);
}

TEST_F(TextureAtlasToolchainTest, PixelArtFilterIsRecordedInManifest) {
  write_solid_png(images_dir / "chair_color.png", 8, 8, 255, 0, 0, 255);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(256, ", \"filter\": \"pixel_art\""), outputs, error)) << error;
  EXPECT_EQ(read_manifest_filter(output_dir), "pixel_art");
}

// ── Mipmaps (spec/73_texture_filtering) ────────────────────────────────────

TEST_F(TextureAtlasToolchainTest, AnAtlasHasMipmapsOnlyIfItAsksForThem) {
  write_solid_png(images_dir / "chair_color.png", 8, 8, 255, 0, 0, 255);
  const std::pair<const char*, int> cases[] = {
      {"", 0}, {", \"padding\": 8", 0}, {", \"mipmaps\": 2", 2}, {", \"padding\": 2, \"mipmaps\": 3", 3}};
  for (const auto& [fields, levels] : cases) {
    std::vector<std::filesystem::path> outputs;
    std::string error;
    ASSERT_TRUE(toolchain.process(make_input(256, fields), outputs, error)) << error;
    const auto bytes = bdg::genie::baked::read_file(output_dir / "atlas.atlas");
    EXPECT_EQ(bdg::genie::baked::decode_atlas(bytes.data(), bytes.size()).mip_levels, levels) << fields;
  }
  for (const char* fields : {", \"mipmaps\": -1", ", \"mipmaps\": 7"}) {
    std::vector<std::filesystem::path> outputs;
    std::string error;
    EXPECT_FALSE(toolchain.process(make_input(256, fields), outputs, error));
    EXPECT_NE(error.find("mipmaps"), std::string::npos);
  }
}

TEST_F(TextureAtlasToolchainTest, NoTexelOfAMipmapMixesTwoImages) {
  // Odd sizes, each image one colour.
  constexpr int kImages = 12, kLevels = 3, kTexel = 1 << kLevels;
  for (int i = 0; i < kImages; ++i)
    write_solid_png(images_dir / ("tile" + std::to_string(i) + "_color.png"), 5 + i * 3, 27 - i * 2,
        static_cast<uint8_t>(20 + i * 20), 0, 0, 255);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(512, ", \"mipmaps\": 3"), outputs, error)) << error;
  const auto bytes = bdg::genie::baked::read_file(output_dir / "atlas.atlas");
  const auto data = bdg::genie::baked::decode_atlas(bytes.data(), bytes.size());
  ASSERT_EQ(data.albedo_pages, 1);
  ASSERT_EQ(data.images.size(), size_t{kImages});

  int pw = 0, ph = 0, comp = 0;
  unsigned char* page = stbi_load((output_dir / "atlas.albedo.0.png").string().c_str(), &pw, &ph, &comp, 4);
  ASSERT_NE(page, nullptr);
  const auto red = [&](int x, int y) { return int{page[(y * pw + x) * 4]}; };
  for (const auto& img : data.images) {
    // Every texel of the smallest mipmap that filtering inside the image reads.
    const int x0 = (img.x - kTexel / 2) / kTexel * kTexel, y0 = (img.y - kTexel / 2) / kTexel * kTexel;
    const int x1 = (img.x + img.w + kTexel / 2 + kTexel - 1) / kTexel * kTexel;
    const int y1 = (img.y + img.h + kTexel / 2 + kTexel - 1) / kTexel * kTexel;
    ASSERT_LE(x1, pw);
    ASSERT_LE(y1, ph);
    int wrong = 0;
    for (int y = y0; y < y1; ++y)
      for (int x = x0; x < x1; ++x)
        wrong += red(x, y) != red(img.x, img.y);
    EXPECT_EQ(wrong, 0) << img.name;
  }
  stbi_image_free(page);
}

TEST_F(TextureAtlasToolchainTest, TransparentPixelsTakeTheColourBesideThem) {
  // A red dot in the middle of transparent black, and a far corner.
  constexpr int kW = 17;
  std::vector<uint8_t> pixels(kW * kW * 4);
  uint8_t* dot = &pixels[(8 * kW + 8) * 4];
  dot[0] = dot[3] = 255;
  ASSERT_TRUE(stbi_write_png((images_dir / "dot_color.png").string().c_str(), kW, kW, 4, pixels.data(), kW * 4));
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(64), outputs, error)) << error;
  const auto bytes = bdg::genie::baked::read_file(output_dir / "atlas.atlas");
  const auto img = bdg::genie::baked::decode_atlas(bytes.data(), bytes.size()).images.at(0);
  int pw = 0, ph = 0, comp = 0;
  unsigned char* page = stbi_load((output_dir / "atlas.albedo.0.png").string().c_str(), &pw, &ph, &comp, 4);
  ASSERT_NE(page, nullptr);
  const auto px = [&](int x, int y) { return page + ((img.y + y) * pw + img.x + x) * 4; };
  EXPECT_EQ(px(8, 8)[3], 255);
  EXPECT_EQ(px(7, 7)[0], 255); // its neighbours would darken the edge as black
  EXPECT_EQ(px(7, 7)[3], 0);
  EXPECT_EQ(px(10, 8)[0], 255);
  EXPECT_EQ(px(0, 0)[0], 0); // too far to be blended with it
  stbi_image_free(page);
}

// ── Pivots (spec/27_sprite_sorting step 1) ─────────────────────────────────

namespace {

std::string read_manifest_text(const std::filesystem::path& output_dir) {
  return manifest_as_json(output_dir);
}

/// @brief The manifest's `"pivot"` of image @p name as `{x, y}`, or
///        `{-1, -1}` when the entry has no `"pivot"` (or doesn't exist).
std::pair<float, float> manifest_pivot(const std::filesystem::path& output_dir, const std::string& name) {
  auto manifest = extensions::from_json(read_manifest_text(output_dir));
  if (!manifest)
    return {-2.0f, -2.0f};
  auto* images = manifest->findField<dynamic_ptr>("images"_key);
  if (!images)
    return {-2.0f, -2.0f};
  for (size_t i = 0; i < (*images)->size(); ++i) {
    const field& f = (**images)[i];
    if (!f.is<dynamic_ptr>())
      continue;
    const dynamic_ptr& entry = f.as<dynamic_ptr>();
    if (entry->get_as<std::string>("name"_key, "") != name)
      continue;
    const field* p = entry->findField("pivot"_key);
    if (!p || !p->is<std::vector<float>>())
      return {-1.0f, -1.0f};
    const auto& v = p->as<std::vector<float>>();
    return v.size() == 2 ? std::make_pair(v[0], v[1]) : std::make_pair(-3.0f, -3.0f);
  }
  return {-4.0f, -4.0f};
}

} // namespace

// ── Nine-slice borders (spec/44_game_ui section 9.1) ───────────────────────

TEST_F(TextureAtlasToolchainTest, BordersAreStoredPerImage) {
  write_solid_png(images_dir / "panel_color.png", 32, 32, 255, 0, 0, 255);
  write_solid_png(images_dir / "chair_color.png", 8, 8, 255, 0, 0, 255);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(
      make_input(256, ", \"borders\": [{\"image\": \"panel\", \"border\": [4, 6, 8, 10]}]"), outputs, error))
      << error;
  const auto bytes = bdg::genie::baked::read_file(output_dir / "atlas.atlas");
  const auto data = bdg::genie::baked::decode_atlas(bytes.data(), bytes.size());
  for (const auto& img : data.images) {
    if (img.name == "panel")
      EXPECT_EQ(img.border, (std::array<int32_t, 4>{4, 6, 8, 10}));
    else
      EXPECT_EQ(img.border, (std::array<int32_t, 4>{}));
  }
}

TEST_F(TextureAtlasToolchainTest, BadBordersFail) {
  write_solid_png(images_dir / "panel_color.png", 8, 8, 255, 0, 0, 255);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  EXPECT_FALSE(toolchain.process(
      make_input(256, ", \"borders\": [{\"image\": \"panel\", \"border\": [5, 0, 5, 0]}]"), outputs, error));
  EXPECT_NE(error.find("larger"), std::string::npos);
  EXPECT_FALSE(toolchain.process(
      make_input(256, ", \"borders\": [{\"image\": \"nope\", \"border\": [1, 1, 1, 1]}]"), outputs, error));
  EXPECT_FALSE(toolchain.process(
      make_input(256, ", \"borders\": [{\"image\": \"panel\", \"border\": [1, 1]}]"), outputs, error));
}

// ── Diamonds (spec/75_buildings/DESIGN.md section 3.7) ───────────────────────

TEST_F(TextureAtlasToolchainTest, DiamondsAreOpaqueAlongTheirEdgeWithNormalsTurnedToTheCell) {
  constexpr int kW = 32, kH = 16;
  // From the screen's edge of the diamond, in pixels; positive inside.
  const auto inside = [](int x, int y) {
    return (16.0f - std::abs(static_cast<float>(x) - 15.5f) - 2.0f * std::abs(static_cast<float>(y) - 7.5f)) /
        std::sqrt(5.0f);
  };
  // Drawn a pixel short of its edge, half transparent in the middle.
  std::vector<uint8_t> pixels(kW * kH * 4, 0);
  for (int y = 0; y < kH; ++y)
    for (int x = 0; x < kW; ++x)
      if (inside(x, y) > 1.0f) {
        uint8_t* p = &pixels[static_cast<size_t>(y * kW + x) * 4];
        p[0] = 200;
        p[3] = inside(x, y) > 2.5f ? 120 : 255;
      }
  for (const char* name : {"road", "road-edge"})
    ASSERT_TRUE(stbi_write_png(
        (images_dir / (std::string{name} + "_color.png")).string().c_str(), kW, kH, 4, pixels.data(), kW * 4));
  write_solid_png(images_dir / "road_normal.png", kW, kH, 255, 128, 128, 255); // to the right of the screen
  write_solid_png(images_dir / "plain_color.png", kW, kH, 9, 9, 9, 255);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(256, R"(, "diamonds": ["road*"])"), outputs, error)) << error;
  const auto bytes = bdg::genie::baked::read_file(output_dir / "atlas.atlas");
  const auto data = bdg::genie::baked::decode_atlas(bytes.data(), bytes.size());
  int w = 0, h = 0, n = 0;
  const auto load = [&](const char* file) {
    return std::unique_ptr<stbi_uc, decltype(&stbi_image_free)>(
        stbi_load((output_dir / file).string().c_str(), &w, &h, &n, 4), stbi_image_free);
  };
  const auto albedo = load("atlas.albedo.0.png");
  const auto normal = load("atlas.normal.0.png");
  ASSERT_TRUE(albedo && normal);
  for (const auto& img : data.images) {
    EXPECT_EQ(img.diamond, img.name != "plain") << img.name;
    if (img.name != "road")
      continue;
    for (int y = 0; y < kH; ++y)
      for (int x = 0; x < kW; ++x) {
        const size_t at = static_cast<size_t>((img.y + y) * w + img.x + x) * 4;
        const float d = inside(x, y);
        const int want = std::abs(d) <= 2.0f ? 255 : d < 0.0f ? 0 : d > 2.5f ? 120 : 255;
        ASSERT_EQ(albedo.get()[at + 3], want) << x << "," << y;
        if (want) {
          ASSERT_EQ(albedo.get()[at], 200) << x << "," << y;
        }
      }
    // The screen's right is between the cell's east and north.
    const size_t middle = static_cast<size_t>((img.y + 8) * w + img.x + 16) * 4;
    EXPECT_NEAR(normal.get()[middle], 128 + 90, 1);
    EXPECT_NEAR(normal.get()[middle + 1], 128 - 90, 1);
  }
}

TEST_F(TextureAtlasToolchainTest, BadDiamondsFail) {
  write_solid_png(images_dir / "road_color.png", 32, 16, 9, 9, 9, 255);
  write_solid_png(images_dir / "square_color.png", 16, 16, 9, 9, 9, 255);
  for (const auto& [value, part] : std::vector<std::pair<std::string, std::string>>{{R"(["square"])", "twice as wide"},
           {R"(["roof"])", "matches no image"}, {R"("road")", "array"}, {"[]", "array"}, {R"(["road", ""])", "array"}}) {
    std::vector<std::filesystem::path> outputs;
    std::string error;
    EXPECT_FALSE(toolchain.process(make_input(256, ", \"diamonds\": " + value), outputs, error)) << value;
    EXPECT_NE(error.find(part), std::string::npos) << value << ": " << error;
  }
}

TEST_F(TextureAtlasToolchainTest, NoPivotsBakesUnchangedManifest) {
  write_solid_png(images_dir / "chair_color.png", 8, 8, 255, 0, 0, 255);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(), outputs, error)) << error;
  EXPECT_EQ(read_manifest_text(output_dir).find("pivot"), std::string::npos);
}

TEST_F(TextureAtlasToolchainTest, BaseNamePivotAppliesToAllFrames) {
  write_solid_png(images_dir / "fire_color_burn_01.png", 8, 8, 255, 0, 0, 255);
  write_solid_png(images_dir / "fire_color_burn_02.png", 8, 8, 255, 0, 0, 255);
  write_solid_png(images_dir / "fire_color.png", 8, 8, 255, 0, 0, 255);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(
      make_input(256, ", \"pivots\": [{\"image\": \"fire\", \"pivot\": [0.5, 0.875]}]"), outputs, error))
      << error;
  for (const char* name : {"fire", "fire_burn_01", "fire_burn_02"}) {
    auto p = manifest_pivot(output_dir, name);
    EXPECT_FLOAT_EQ(p.first, 0.5f) << name;
    EXPECT_FLOAT_EQ(p.second, 0.875f) << name;
  }
}

TEST_F(TextureAtlasToolchainTest, MostSpecificPivotWins) {
  write_solid_png(images_dir / "fire_color_burn_01.png", 8, 8, 255, 0, 0, 255);
  write_solid_png(images_dir / "fire_color_burn_02.png", 8, 8, 255, 0, 0, 255);
  write_solid_png(images_dir / "fire_color_idle_01.png", 8, 8, 255, 0, 0, 255);
  write_solid_png(images_dir / "rock_color.png", 8, 8, 255, 0, 0, 255);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(256,
                                    ", \"default_pivot\": [0.25, 0.25], \"pivots\": ["
                                    "{\"image\": \"fire\", \"pivot\": [0.5, 1.0]},"
                                    "{\"image\": \"fire_burn\", \"pivot\": [0.5, 0.75]},"
                                    "{\"image\": \"fire_burn_02\", \"pivot\": [0.5, 0.625]}]"),
      outputs, error))
      << error;
  EXPECT_FLOAT_EQ(manifest_pivot(output_dir, "fire_burn_01").second, 0.75f);  // animation
  EXPECT_FLOAT_EQ(manifest_pivot(output_dir, "fire_burn_02").second, 0.625f); // frame
  EXPECT_FLOAT_EQ(manifest_pivot(output_dir, "fire_idle_01").second, 1.0f);   // base
  EXPECT_FLOAT_EQ(manifest_pivot(output_dir, "rock").first, 0.25f);           // default
  EXPECT_FLOAT_EQ(manifest_pivot(output_dir, "rock").second, 0.25f);
}

TEST_F(TextureAtlasToolchainTest, PivotPxIsNormalizedPerImage) {
  write_solid_png(images_dir / "house_color.png", 16, 8, 255, 0, 0, 255);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(
      make_input(256, ", \"pivots\": [{\"image\": \"house\", \"pivot_px\": [4, 6]}]"), outputs, error))
      << error;
  auto p = manifest_pivot(output_dir, "house");
  EXPECT_FLOAT_EQ(p.first, 0.25f);
  EXPECT_FLOAT_EQ(p.second, 0.75f);
}

TEST_F(TextureAtlasToolchainTest, DefaultPivotAppliesToUnlistedImages) {
  write_solid_png(images_dir / "chair_color.png", 8, 8, 255, 0, 0, 255);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(256, ", \"default_pivot\": [0.5, 1]"), outputs, error)) << error;
  auto p = manifest_pivot(output_dir, "chair");
  EXPECT_FLOAT_EQ(p.first, 0.5f);
  EXPECT_FLOAT_EQ(p.second, 1.0f);
}

TEST_F(TextureAtlasToolchainTest, CentrePivotIsNotWritten) {
  write_solid_png(images_dir / "chair_color.png", 8, 8, 255, 0, 0, 255);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(
      make_input(256, ", \"pivots\": [{\"image\": \"chair\", \"pivot\": [0.5, 0.5]}]"), outputs, error))
      << error;
  EXPECT_EQ(read_manifest_text(output_dir).find("pivot"), std::string::npos);
}

TEST_F(TextureAtlasToolchainTest, UnknownPivotImageFails) {
  write_solid_png(images_dir / "chair_color.png", 8, 8, 255, 0, 0, 255);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  EXPECT_FALSE(toolchain.process(
      make_input(256, ", \"pivots\": [{\"image\": \"chiar\", \"pivot\": [0.5, 1.0]}]"), outputs, error));
  EXPECT_NE(error.find("chiar"), std::string::npos);
}

TEST_F(TextureAtlasToolchainTest, PivotWithBothFormsFails) {
  write_solid_png(images_dir / "chair_color.png", 8, 8, 255, 0, 0, 255);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  EXPECT_FALSE(toolchain.process(
      make_input(256, ", \"pivots\": [{\"image\": \"chair\", \"pivot\": [0.5, 1.0], \"pivot_px\": [4, 8]}]"), outputs,
      error));
  EXPECT_NE(error.find("exactly one"), std::string::npos);
}

TEST_F(TextureAtlasToolchainTest, MalformedPivotFails) {
  write_solid_png(images_dir / "chair_color.png", 8, 8, 255, 0, 0, 255);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  EXPECT_FALSE(toolchain.process(
      make_input(256, ", \"pivots\": [{\"image\": \"chair\", \"pivot\": [0.5]}]"), outputs, error));
  EXPECT_NE(error.find("two finite numbers"), std::string::npos);
}

// ── Named pivots and colliders (spec/27_sprite_sorting sections 3.6, 3.7) ──

namespace {

/// @brief The baked record of image @p name, or a default one named "".
bdg::genie::baked::atlas_image_record baked_image(const std::filesystem::path& output_dir, const std::string& name) {
  const auto bytes = bdg::genie::baked::read_file(output_dir / "atlas.atlas");
  const auto data = bdg::genie::baked::decode_atlas(bytes.data(), bytes.size());
  for (const auto& img : data.images)
    if (img.name == name)
      return img;
  return {};
}

} // namespace

TEST_F(TextureAtlasToolchainTest, NamedPivotsResolvePerNameMostSpecificFirst) {
  write_solid_png(images_dir / "hero_color_punch_01.png", 16, 8, 255, 0, 0, 255);
  write_solid_png(images_dir / "hero_color_punch_02.png", 16, 8, 255, 0, 0, 255);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(256,
                                    ", \"pivots\": ["
                                    "{\"image\": \"hero\", \"pivot\": [0.5, 1.0]},"
                                    "{\"image\": \"hero\", \"name\": \"head\", \"pivot\": [0.5, 0.0]},"
                                    "{\"image\": \"hero_punch\", \"name\": \"fist\", \"pivot\": [0.75, 0.5]},"
                                    "{\"image\": \"hero_punch_02\", \"name\": \"fist\", \"pivot_px\": [20, -4]}]"),
      outputs, error))
      << error;
  const auto first = baked_image(output_dir, "hero_punch_01");
  ASSERT_EQ(first.points.size(), 2u);
  EXPECT_EQ(first.points[0].name, "fist");
  EXPECT_FLOAT_EQ(first.points[0].x, 0.75f);
  EXPECT_EQ(first.points[1].name, "head");
  EXPECT_FLOAT_EQ(first.points[1].y, 0.0f);
  EXPECT_FLOAT_EQ(first.pivot_y, 1.0f); // the ground pivot is unaffected
  // pivot_px outside the image: normalized, not clamped.
  const auto second = baked_image(output_dir, "hero_punch_02");
  ASSERT_EQ(second.points.size(), 2u);
  EXPECT_FLOAT_EQ(second.points[0].x, 1.25f);
  EXPECT_FLOAT_EQ(second.points[0].y, -0.5f);
}

TEST_F(TextureAtlasToolchainTest, DuplicateNamedPivotFails) {
  write_solid_png(images_dir / "hero_color.png", 8, 8, 255, 0, 0, 255);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  EXPECT_FALSE(toolchain.process(make_input(256,
                                     ", \"pivots\": [{\"image\": \"hero\", \"name\": \"fist\", \"pivot\": [0, 0]},"
                                     "{\"image\": \"hero\", \"name\": \"fist\", \"pivot\": [1, 1]}]"),
      outputs, error));
  EXPECT_NE(error.find("duplicate"), std::string::npos);
  // The same image with a different name, and the unnamed pivot, are fine.
  EXPECT_TRUE(toolchain.process(make_input(256,
                                    ", \"pivots\": [{\"image\": \"hero\", \"name\": \"fist\", \"pivot\": [0, 0]},"
                                    "{\"image\": \"hero\", \"pivot\": [0.5, 1]}]"),
      outputs, error))
      << error;
}

TEST_F(TextureAtlasToolchainTest, CollidersResolveMostSpecificFirst) {
  write_solid_png(images_dir / "hero_color_jump_01.png", 16, 16, 255, 0, 0, 255);
  write_solid_png(images_dir / "hero_color_jump_02.png", 16, 16, 255, 0, 0, 255);
  write_solid_png(images_dir / "coin_color.png", 8, 8, 255, 0, 0, 255);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(256,
                                    ", \"colliders\": ["
                                    "{\"image\": \"hero\", \"box_px\": [2, 4, 12, 12]},"
                                    "{\"image\": \"hero_jump_02\", \"none\": true},"
                                    "{\"image\": \"coin\", \"circle_px\": [4, 4, 3.5]}]"),
      outputs, error))
      << error;
  const auto hero = baked_image(output_dir, "hero_jump_01");
  ASSERT_TRUE(hero.collider);
  EXPECT_EQ(hero.collider->shape, "box");
  EXPECT_EQ(hero.collider->values, (std::vector<float>{2, 4, 12, 12}));
  EXPECT_FALSE(baked_image(output_dir, "hero_jump_02").collider);
  const auto coin = baked_image(output_dir, "coin");
  ASSERT_TRUE(coin.collider);
  EXPECT_EQ(coin.collider->shape, "circle");
  EXPECT_EQ(coin.collider->values, (std::vector<float>{4, 4, 3.5f}));
}

TEST_F(TextureAtlasToolchainTest, BadCollidersFail) {
  write_solid_png(images_dir / "coin_color.png", 8, 8, 255, 0, 0, 255);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  EXPECT_FALSE(toolchain.process(
      make_input(256, ", \"colliders\": [{\"image\": \"coin\", \"box_px\": [0, 0, 0, 4]}]"), outputs, error));
  EXPECT_FALSE(toolchain.process(
      make_input(256, ", \"colliders\": [{\"image\": \"coin\", \"box_px\": [0, 0, 4, 4], \"none\": true}]"), outputs,
      error));
  EXPECT_NE(error.find("exactly one"), std::string::npos);
  EXPECT_FALSE(toolchain.process(
      make_input(256, ", \"colliders\": [{\"image\": \"nope\", \"circle_px\": [1, 1, 1]}]"), outputs, error));
  EXPECT_NE(error.find("matches no image"), std::string::npos);
}

// ── Occluders (spec/50_light_occlusion DESIGN 3.2.1) ───────────────────────

TEST_F(TextureAtlasToolchainTest, OccludersResolveMostSpecificFirst) {
  write_solid_png(images_dir / "crate_color_idle_01.png", 16, 16, 255, 0, 0, 255);
  write_solid_png(images_dir / "crate_color_idle_02.png", 16, 16, 255, 0, 0, 255);
  write_solid_png(images_dir / "post_color.png", 8, 8, 255, 0, 0, 255);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(256,
                                    ", \"occluders\": ["
                                    "{\"image\": \"crate\", \"box_px\": [0, 8, 16, 8]},"
                                    "{\"image\": \"crate_idle_02\", \"none\": true},"
                                    "{\"image\": \"post\", \"circle_px\": [4, 4, 3]}]"),
      outputs, error))
      << error;
  const auto crate = baked_image(output_dir, "crate_idle_01");
  ASSERT_TRUE(crate.occluder);
  EXPECT_EQ(crate.occluder->shape, "box");
  EXPECT_EQ(crate.occluder->values, (std::vector<float>{0, 8, 16, 8}));
  EXPECT_FALSE(baked_image(output_dir, "crate_idle_02").occluder);
  const auto post = baked_image(output_dir, "post");
  ASSERT_TRUE(post.occluder);
  EXPECT_EQ(post.occluder->shape, "circle");
}

TEST_F(TextureAtlasToolchainTest, BadOccludersFail) {
  write_solid_png(images_dir / "post_color.png", 8, 8, 255, 0, 0, 255);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  // A box needs a positive size.
  EXPECT_FALSE(toolchain.process(
      make_input(256, ", \"occluders\": [{\"image\": \"post\", \"box_px\": [0, 0, 0, 4]}]"), outputs, error));
  EXPECT_NE(error.find("box_px"), std::string::npos);
  EXPECT_NE(error.find("occluder"), std::string::npos);
  EXPECT_FALSE(toolchain.process(make_input(256,
                                     ", \"occluders\": [{\"image\": \"post\", \"box_px\": [0, 0, 4, 4], \"none\": true}]"),
      outputs, error));
  EXPECT_NE(error.find("exactly one"), std::string::npos);
  EXPECT_FALSE(toolchain.process(make_input(256,
                                     ", \"occluders\": [{\"image\": \"nope\", \"circle_px\": [0, 0, 4]}]"),
      outputs, error));
  EXPECT_NE(error.find("matches no image"), std::string::npos);
}

// ── Slices (spec/30_tilemaps step 2) ───────────────────────────────────────

namespace {

/// @brief Writes a @p w x @p h RGBA PNG whose pixel (x, y) is
///        `(x, y, 7, alpha(x, y))`, so any packed sub-rect can be checked
///        against its source position.
void write_coord_png(const std::filesystem::path& path, int w, int h, uint8_t blue = 7,
    std::function<uint8_t(int, int)> alpha = [](int, int) { return uint8_t{255}; }) {
  std::vector<uint8_t> pixels(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      uint8_t* p = &pixels[(static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4];
      p[0] = static_cast<uint8_t>(x);
      p[1] = static_cast<uint8_t>(y);
      p[2] = blue;
      p[3] = alpha(x, y);
    }
  ASSERT_TRUE(stbi_write_png(path.string().c_str(), w, h, 4, pixels.data(), w * 4));
}

/// @brief The manifest entry of image @p name, or null.
dynamic_ptr manifest_entry(const std::filesystem::path& output_dir, const std::string& name) {
  auto manifest = extensions::from_json(read_manifest_text(output_dir));
  if (!manifest)
    return nullptr;
  auto* images = manifest->findField<dynamic_ptr>("images"_key);
  if (!images)
    return nullptr;
  for (size_t i = 0; i < (*images)->size(); ++i) {
    const field& f = (**images)[i];
    if (f.is<dynamic_ptr>() && f.as<dynamic_ptr>()->get_as<std::string>("name"_key, "") == name)
      return f.as<dynamic_ptr>();
  }
  return nullptr;
}

size_t manifest_image_count(const std::filesystem::path& output_dir) {
  auto manifest = extensions::from_json(read_manifest_text(output_dir));
  auto* images = manifest ? manifest->findField<dynamic_ptr>("images"_key) : nullptr;
  return images ? (*images)->size() : 0;
}

const std::string kHouseSlice = ", \"filter\": \"nearest\", \"slices\": [{\"image\": \"house\", \"tile_size\": [16, 16]}]";

} // namespace

TEST_F(TextureAtlasToolchainTest, SlicePiecesTakeTheirOwnColliderAndOccluderEntries) {
  write_coord_png(images_dir / "house_color.png", 32, 16);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(256,
                                    kHouseSlice +
                                        ", \"colliders\": [{\"image\": \"house@1,0\", \"box_px\": [0, 0, 16, 16]}],"
                                        " \"occluders\": [{\"image\": \"house@1,0\", \"box_px\": [0, 8, 16, 8]}]"),
      outputs, error))
      << error;
  const auto piece = baked_image(output_dir, "house@1,0");
  ASSERT_TRUE(piece.collider);
  ASSERT_TRUE(piece.occluder);
  EXPECT_EQ(piece.occluder->values, (std::vector<float>{0, 8, 16, 8}));
  EXPECT_FALSE(baked_image(output_dir, "house@0,0").occluder);
}

TEST_F(TextureAtlasToolchainTest, NoSlicesBakesUnchangedManifest) {
  write_solid_png(images_dir / "chair_color.png", 8, 8, 255, 0, 0, 255);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(), outputs, error)) << error;
  EXPECT_EQ(read_manifest_text(output_dir).find("slice"), std::string::npos);
  EXPECT_NE(manifest_entry(output_dir, "chair"), nullptr);
}

TEST_F(TextureAtlasToolchainTest, SliceCutsImageIntoNamedPieces) {
  write_coord_png(images_dir / "house_color.png", 64, 64);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(512, kHouseSlice), outputs, error)) << error;
  EXPECT_EQ(manifest_image_count(output_dir), 16u);
  EXPECT_EQ(manifest_entry(output_dir, "house"), nullptr);
  for (int row = 0; row < 4; ++row)
    for (int col = 0; col < 4; ++col) {
      std::string name = "house@" + std::to_string(col) + "," + std::to_string(row);
      auto entry = manifest_entry(output_dir, name);
      ASSERT_NE(entry, nullptr) << name;
      EXPECT_EQ(entry->get_as<int32_t>("w"_key, -1), 16);
      EXPECT_EQ(entry->get_as<int32_t>("h"_key, -1), 16);
      auto* slice = entry->findField<dynamic_ptr>("slice"_key);
      ASSERT_NE(slice, nullptr) << name;
      EXPECT_EQ((*slice)->get_as<std::string>("source"_key, ""), "house");
      EXPECT_EQ((*slice)->get_as<int32_t>("col"_key, -1), col);
      EXPECT_EQ((*slice)->get_as<int32_t>("row"_key, -1), row);
      EXPECT_EQ((*slice)->get_as<int32_t>("cols"_key, -1), 4);
      EXPECT_EQ((*slice)->get_as<int32_t>("rows"_key, -1), 4);
      EXPECT_TRUE(std::filesystem::exists(output_dir / "atlas.thumbnails" / (name + ".png")));
    }
}

TEST_F(TextureAtlasToolchainTest, SlicePiecesMatchSourcePixels) {
  write_coord_png(images_dir / "house_color.png", 64, 32);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(512, kHouseSlice), outputs, error)) << error;
  int pw = 0, ph = 0, comp = 0;
  unsigned char* page = stbi_load((output_dir / "atlas.albedo.0.png").string().c_str(), &pw, &ph, &comp, 4);
  ASSERT_NE(page, nullptr);
  for (int row = 0; row < 2; ++row)
    for (int col = 0; col < 4; ++col) {
      auto entry = manifest_entry(output_dir, "house@" + std::to_string(col) + "," + std::to_string(row));
      ASSERT_NE(entry, nullptr);
      int x0 = entry->get_as<int32_t>("x"_key, -1);
      int y0 = entry->get_as<int32_t>("y"_key, -1);
      for (int y = 0; y < 16; y += 5)
        for (int x = 0; x < 16; x += 5) {
          const unsigned char* p = page + (static_cast<size_t>(y0 + y) * static_cast<size_t>(pw) + static_cast<size_t>(x0 + x)) * 4;
          EXPECT_EQ(p[0], col * 16 + x);
          EXPECT_EQ(p[1], row * 16 + y);
        }
    }
  stbi_image_free(page);
}

TEST_F(TextureAtlasToolchainTest, SliceCutsNormalChannelIdentically) {
  write_coord_png(images_dir / "house_color.png", 32, 32, 7);
  write_coord_png(images_dir / "house_normal.png", 32, 32, 200);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(512, kHouseSlice), outputs, error)) << error;
  int pw = 0, ph = 0, comp = 0;
  unsigned char* page = stbi_load((output_dir / "atlas.normal.0.png").string().c_str(), &pw, &ph, &comp, 4);
  ASSERT_NE(page, nullptr);
  auto entry = manifest_entry(output_dir, "house@1,1");
  ASSERT_NE(entry, nullptr);
  int x0 = entry->get_as<int32_t>("x"_key, -1);
  int y0 = entry->get_as<int32_t>("y"_key, -1);
  const unsigned char* p = page + (static_cast<size_t>(y0 + 3) * static_cast<size_t>(pw) + static_cast<size_t>(x0 + 2)) * 4;
  EXPECT_EQ(p[0], 16 + 2);
  EXPECT_EQ(p[1], 16 + 3);
  EXPECT_EQ(p[2], 200);
  stbi_image_free(page);
}

TEST_F(TextureAtlasToolchainTest, TransparentSlicePiecesAreSkipped) {
  // Only the left half is opaque: the right column of pieces is skipped.
  write_coord_png(images_dir / "house_color.png", 32, 32, 7, [](int x, int) { return uint8_t(x < 16 ? 255 : 0); });
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(512, kHouseSlice), outputs, error)) << error;
  EXPECT_EQ(manifest_image_count(output_dir), 2u);
  EXPECT_NE(manifest_entry(output_dir, "house@0,0"), nullptr);
  EXPECT_NE(manifest_entry(output_dir, "house@0,1"), nullptr);
  EXPECT_EQ(manifest_entry(output_dir, "house@1,0"), nullptr);
}

TEST_F(TextureAtlasToolchainTest, SlicedAnimationKeepsFrames) {
  write_coord_png(images_dir / "mill_color_spin_01.png", 32, 16);
  write_coord_png(images_dir / "mill_color_spin_02.png", 32, 16);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(
      make_input(512, ", \"slices\": [{\"image\": \"mill\", \"tile_size\": [16, 16]}]"), outputs, error))
      << error;
  EXPECT_EQ(manifest_image_count(output_dir), 4u);
  auto entry = manifest_entry(output_dir, "mill@1,0_spin_02");
  ASSERT_NE(entry, nullptr);
  EXPECT_EQ(entry->get_as<std::string>("anim"_key, ""), "mill@1,0_spin");
  EXPECT_EQ(entry->get_as<int32_t>("frame"_key, -1), 2);
  auto* slice = entry->findField<dynamic_ptr>("slice"_key);
  ASSERT_NE(slice, nullptr);
  EXPECT_EQ((*slice)->get_as<std::string>("source"_key, ""), "mill");
}

TEST_F(TextureAtlasToolchainTest, SlicedAnimationKeepsAPieceEmptyInSomeFrames) {
  // Left half opaque in frame 1, right half in frame 2, nothing in row 1.
  const auto frame = [](int half) {
    return [half](int x, int y) { return uint8_t(y < 16 && x / 16 == half ? 255 : 0); };
  };
  write_coord_png(images_dir / "door_color_open_01.png", 32, 32, 7, frame(0));
  write_coord_png(images_dir / "door_color_open_02.png", 32, 32, 7, frame(1));
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(
      make_input(512, ", \"slices\": [{\"image\": \"door\", \"tile_size\": [16, 16]}]"), outputs, error))
      << error;
  EXPECT_EQ(manifest_image_count(output_dir), 4u);
  for (const char* name : {"door@0,0_open_01", "door@0,0_open_02", "door@1,0_open_01", "door@1,0_open_02"})
    EXPECT_NE(manifest_entry(output_dir, name), nullptr) << name;
}

TEST_F(TextureAtlasToolchainTest, SliceSizeNotMultipleFails) {
  write_coord_png(images_dir / "house_color.png", 40, 32);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  EXPECT_FALSE(toolchain.process(make_input(512, kHouseSlice), outputs, error));
  EXPECT_NE(error.find("multiple"), std::string::npos) << error;
}

TEST_F(TextureAtlasToolchainTest, UnknownSliceImageFails) {
  write_coord_png(images_dir / "barn_color.png", 32, 32);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  EXPECT_FALSE(toolchain.process(make_input(512, kHouseSlice), outputs, error));
  EXPECT_NE(error.find("matches no image"), std::string::npos) << error;
}

TEST_F(TextureAtlasToolchainTest, ReservedCharacterInSourceNameFails) {
  write_solid_png(images_dir / "a@b_color.png", 8, 8, 255, 0, 0, 255);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  EXPECT_FALSE(toolchain.process(make_input(), outputs, error));
  EXPECT_NE(error.find("reserved"), std::string::npos) << error;
}

// ── Slices with offset and spacing, and named pieces ───────────────────────

namespace {

/// @brief The red and green of the top-left pixel of baked image @p name: its
///        place in a `write_coord_png()` source.
std::pair<int, int> source_corner(const std::filesystem::path& output_dir, const std::string& name) {
  const auto entry = manifest_entry(output_dir, name);
  if (!entry)
    return {-1, -1};
  int pw = 0, ph = 0, comp = 0;
  unsigned char* page = stbi_load((output_dir / "atlas.albedo.0.png").string().c_str(), &pw, &ph, &comp, 4);
  if (!page)
    return {-2, -2};
  const unsigned char* p =
      page + (entry->get_as<int32_t>("y"_key, 0) * pw + entry->get_as<int32_t>("x"_key, 0)) * 4;
  const std::pair<int, int> corner{p[0], p[1]};
  stbi_image_free(page);
  return corner;
}

const std::string kUiPieces =
    ", \"filter\": \"nearest\", \"slices\": [{\"image\": \"ui\", \"pieces\": ["
    "{\"name\": \"window\", \"rect\": [16, 8, 48, 24]}, {\"name\": \"bar\", \"rect\": [0, 40, 20, 5]}]}]";

} // namespace

TEST_F(TextureAtlasToolchainTest, SliceOffsetAndSpacingSkipPixels) {
  write_coord_png(images_dir / "ui_color.png", 50, 40);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(512,
                                    ", \"filter\": \"nearest\", \"slices\": [{\"image\": \"ui\", \"tile_size\": [16, 16],"
                                    " \"offset\": [3, 4], \"spacing\": [5, 2]}]"),
      outputs, error))
      << error;
  EXPECT_EQ(manifest_image_count(output_dir), 4u); // 3..19, 24..40; 4..20, 22..38
  EXPECT_EQ(source_corner(output_dir, "ui@0,0"), (std::pair{3, 4}));
  EXPECT_EQ(source_corner(output_dir, "ui@1,1"), (std::pair{24, 22}));
}

TEST_F(TextureAtlasToolchainTest, SliceOffsetThatLeavesNoPieceFails) {
  write_coord_png(images_dir / "house_color.png", 32, 32);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  EXPECT_FALSE(toolchain.process(
      make_input(512, ", \"slices\": [{\"image\": \"house\", \"tile_size\": [16, 16], \"offset\": [20, 0]}]"), outputs,
      error));
  EXPECT_NE(error.find("no piece fits"), std::string::npos) << error;
  EXPECT_FALSE(toolchain.process(
      make_input(512, ", \"slices\": [{\"image\": \"house\", \"tile_size\": [16, 16], \"offset\": [-1, 0]}]"), outputs,
      error));
  EXPECT_NE(error.find("non-negative"), std::string::npos) << error;
}

TEST_F(TextureAtlasToolchainTest, NamedPiecesAreImagesOfTheirOwn) {
  write_coord_png(images_dir / "ui_color.png", 64, 48);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(
      make_input(512, kUiPieces + ", \"borders\": [{\"image\": \"window\", \"border\": [4, 5, 6, 7]}],"
                                  " \"pivots\": [{\"image\": \"bar\", \"pivot_px\": [0, 5]}]"),
      outputs, error))
      << error;
  EXPECT_EQ(manifest_image_count(output_dir), 2u); // the sheet itself is not packed
  EXPECT_EQ(source_corner(output_dir, "window"), (std::pair{16, 8}));
  EXPECT_EQ(source_corner(output_dir, "bar"), (std::pair{0, 40}));
  const auto window = baked_image(output_dir, "window");
  EXPECT_EQ(window.w, 48);
  EXPECT_EQ(window.h, 24);
  EXPECT_EQ(window.border, (std::array<int32_t, 4>{4, 5, 6, 7}));
  EXPECT_FALSE(window.slice);
  EXPECT_FLOAT_EQ(baked_image(output_dir, "bar").pivot_y, 1.0f);
}

TEST_F(TextureAtlasToolchainTest, NamedPiecesKeepTheFramesOfAnAnimation) {
  write_coord_png(images_dir / "ui_color_blink_01.png", 64, 48, 1);
  write_coord_png(images_dir / "ui_color_blink_02.png", 64, 48, 2);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(512, kUiPieces), outputs, error)) << error;
  EXPECT_EQ(manifest_image_count(output_dir), 4u);
  const auto frame = baked_image(output_dir, "window_blink_02");
  EXPECT_EQ(frame.anim, "window_blink");
  EXPECT_EQ(frame.frame, 2);
}

TEST_F(TextureAtlasToolchainTest, AnEntryMayCutAGridAndNamedPieces) {
  write_coord_png(images_dir / "ui_color.png", 32, 32);
  std::vector<std::filesystem::path> outputs;
  std::string error;
  ASSERT_TRUE(toolchain.process(make_input(512,
                                    ", \"slices\": [{\"image\": \"ui\", \"tile_size\": [16, 16],"
                                    " \"pieces\": [{\"name\": \"all\", \"rect\": [0, 0, 32, 32]}]}]"),
      outputs, error))
      << error;
  EXPECT_EQ(manifest_image_count(output_dir), 5u);
  EXPECT_NE(manifest_entry(output_dir, "all"), nullptr);
  EXPECT_NE(manifest_entry(output_dir, "ui@1,1"), nullptr);
}

TEST_F(TextureAtlasToolchainTest, MalformedNamedPiecesFail) {
  write_coord_png(images_dir / "ui_color.png", 32, 32);
  write_coord_png(images_dir / "taken_color.png", 8, 8);
  const auto failure = [&](const std::string& image, const std::string& pieces) {
    std::vector<std::filesystem::path> outputs;
    std::string error;
    EXPECT_FALSE(toolchain.process(
        make_input(512, ", \"slices\": [{\"image\": \"" + image + "\"" + pieces + "}]"), outputs, error))
        << pieces;
    return error;
  };
  const auto piece = [](const std::string& name, const std::string& rect) {
    return ", \"pieces\": [{\"name\": \"" + name + "\", \"rect\": [" + rect + "]}]";
  };
  EXPECT_NE(failure("ui", "").find("\"pieces\""), std::string::npos);
  EXPECT_NE(failure("ui", ", \"pieces\": []").find("array"), std::string::npos);
  EXPECT_NE(failure("ui", piece("", "0, 0, 8, 8")).find("name"), std::string::npos);
  EXPECT_NE(failure("ui", piece("a_b", "0, 0, 8, 8")).find("name"), std::string::npos);
  EXPECT_NE(failure("ui", piece("a", "0, 0, 8")).find("rect"), std::string::npos);
  EXPECT_NE(failure("ui", piece("a", "0, 0, 0, 8")).find("rect"), std::string::npos);
  EXPECT_NE(failure("ui", piece("a", "30, 0, 8, 8")).find("outside"), std::string::npos);
  EXPECT_NE(failure("ui", piece("taken", "0, 0, 8, 8")).find("exists already"), std::string::npos);
  EXPECT_NE(failure("barn", piece("a", "0, 0, 8, 8")).find("matches no image"), std::string::npos);
}
