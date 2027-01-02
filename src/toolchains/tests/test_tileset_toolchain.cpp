// MIT License © 2026 Binary Dice Games
/// @file test_tileset_toolchain.cpp
#include "src/baked/baked_file.hpp"
#include "src/baked/tileset_definition.hpp"
#include "src/toolchains/asset_processor.hpp"
#include "src/toolchains/tests/test_support.hpp"
#include "src/toolchains/tileset_definition_toolchain.hpp"
#include "src/toolchains/tileset_toolchain.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <stb_image_write.h>

#include <vector>

namespace bdg::genie::toolchains {
namespace {

namespace fs = std::filesystem;
using json = nlohmann::json;

class TilesetToolchainTest : public ::testing::Test {
 protected:
  void SetUp() override {
    root_ = test::make_temp_dir("tileset");
    images_ = root_ / "assets" / "textures" / "t";
    fs::create_directories(images_);
    fs::create_directories(root_ / "assets" / "tilesets");
    write(root_ / "assets" / "textures" / "t.meta",
        R"({"toolchain": "texture_atlas", "sources": [{"role": "images", "path": "t"}],
            "slices": [{"image": "house", "tile_size": [2, 2]}]})");
  }

  void TearDown() override {
    std::error_code ec;
    fs::remove_all(root_, ec);
  }

  static void write(const fs::path& path, const std::string& text) {
    std::ofstream(path, std::ios::trunc) << text;
  }

  /// A w x h opaque PNG; `clear_left` makes the left half transparent.
  void image(const std::string& stem, int w = 2, int h = 2, bool clear_left = false) {
    std::vector<unsigned char> px(static_cast<size_t>(w * h * 4), 255);
    for (int y = 0; clear_left && y < h; ++y)
      for (int x = 0; x < w / 2; ++x)
        px[static_cast<size_t>((y * w + x) * 4 + 3)] = 0;
    stbi_write_png((images_ / (stem + ".png")).string().c_str(), w, h, 4, px.data(), w * 4);
  }

  /// Bakes `tilesets/set.meta` holding the extra @p fields.
  bool bake(const std::string& fields) {
    write(root_ / "assets" / "tilesets" / "set.meta",
        R"({"toolchain": "tileset", "sources": [{"role": "images", "path": "../textures/t"},
            {"role": "atlas", "path": "../textures/t.meta"}], "atlas": "textures/t.atlas", )" +
            fields + "}");
    toolchain_input in;
    in.output_name = "set";
    in.meta_path = root_ / "assets" / "tilesets" / "set.meta";
    in.sources = {{"images", images_}, {"atlas", root_ / "assets" / "textures" / "t.meta"}};
    in.output_dir = root_;
    std::vector<fs::path> outputs;
    error_.clear();
    if (!tileset_toolchain{}.process(in, outputs, error_))
      return false;
    // Re-expressed as definition JSON, so the checks read like the source.
    const auto bytes = baked::read_file(root_ / "set.tileset");
    out_ = json::parse(serialize_tileset(baked::decode_tileset(bytes.data(), bytes.size())));
    return true;
  }

  json tile(const std::string& image_name) const {
    for (const auto& t : out_["tiles"])
      if (t["image"] == image_name)
        return t;
    return {};
  }

  fs::path root_, images_;
  json out_;
  std::string error_;
};

TEST_F(TilesetToolchainTest, TerrainsTakeNumberedAndAnimatedImages) {
  image("tile-grass_color");
  image("tile-grass-1_color");
  image("tile-grass_normal");
  image("tile-water_color_flow_01");
  image("tile-water_color_flow_02");
  ASSERT_TRUE(bake(R"("frame_rate": 6, "terrains": [{"name": "grass"}, {"name": "water"}],
      "tiles": {"tile-grass-1": {"weight": 0.5}})")) << error_;
  ASSERT_EQ(out_["tiles"].size(), 3u);
  EXPECT_EQ(tile("tile-grass")["group"], 1);
  EXPECT_EQ(tile("tile-grass-1")["weight"], 0.5);
  EXPECT_EQ(tile("tile-water_flow_01")["animation"], "tile-water_flow");
  EXPECT_EQ(tile("tile-water_flow_01")["frame_rate"], 6);
}

TEST_F(TilesetToolchainTest, TheAtlasesNamePatternApplies) {
  write(root_ / "assets" / "textures" / "t.meta",
      R"({"toolchain": "texture_atlas", "sources": [{"role": "images", "path": "t"}],
          "name_pattern": "{name}[.{animation}.{frame}]"})");
  image("tile-grass");
  image("tile-water.flow.1");
  image("tile-water.flow.2");
  ASSERT_TRUE(bake(R"("terrains": [{"name": "grass"}, {"name": "water"}])")) << error_;
  EXPECT_FALSE(tile("tile-grass").is_null());
  EXPECT_EQ(tile("tile-water_flow_01")["animation"], "tile-water_flow");
}

TEST_F(TilesetToolchainTest, TransitionNamesGiveCornersAndFullTiles) {
  for (const char* name : {"edge-grass-sand-00", "edge-grass-sand-05", "edge-grass-sand-15"})
    image(std::string{name} + "_color");
  ASSERT_TRUE(bake(R"("terrains": [{"name": "grass"}, {"name": "sand"}],
      "transitions": ["edge-{a}-{b}-{bits:02}"])")) << error_;
  EXPECT_EQ(tile("edge-grass-sand-00")["group"], 1);
  EXPECT_EQ(tile("edge-grass-sand-15")["group"], 2);
  EXPECT_EQ(tile("edge-grass-sand-05")["corners"], (json{2, 1, 2, 1}));
}

TEST_F(TilesetToolchainTest, SlicedStampSkipsTransparentPieces) {
  image("house_color", 4, 4, /*clear_left=*/true);
  ASSERT_TRUE(bake(R"("stamps": [{"name": "house", "row_properties": {"1": {"collision": "Full"}}}])")) << error_;
  const auto& g = out_["groups"][0];
  EXPECT_EQ(g["size"], (json{2, 2}));
  EXPECT_EQ(g["variants"][0][0], 0);
  EXPECT_EQ(g["variants"][0][1], tile("house@1,0")["id"]);
  EXPECT_EQ(tile("house@1,1")["properties"]["collision"], "Full");
}

TEST_F(TilesetToolchainTest, SlicedStampFollowsOffsetAndSpacing) {
  write(root_ / "assets" / "textures" / "t.meta",
      R"({"toolchain": "texture_atlas", "sources": [{"role": "images", "path": "t"}],
          "slices": [{"image": "house", "tile_size": [2, 2], "offset": [1, 0], "spacing": [1, 1]}]})");
  image("house_color", 7, 5); // pieces at x 1 and 4, y 0 and 3
  ASSERT_TRUE(bake(R"("stamps": [{"name": "house"}])")) << error_;
  EXPECT_EQ(out_["groups"][0]["size"], json({2, 2}));
  EXPECT_FALSE(tile("house@1,1").is_null());
}

TEST_F(TilesetToolchainTest, AnimatedStampHoldsThePiecesOfEveryFrame) {
  image("house_color_burn_01", 4, 4, /*clear_left=*/true);
  image("house_color_burn_02", 4, 4);
  ASSERT_TRUE(bake(R"("stamps": [{"name": "house"}])")) << error_;
  EXPECT_NE(out_["groups"][0]["variants"][0][0], 0);
  const json piece = tile("house@0,0_burn_01");
  ASSERT_FALSE(piece.is_null());
  EXPECT_EQ(piece["animation"], "house@0,0_burn");

  image("house_color_burn_02", 4, 2);
  EXPECT_FALSE(bake(R"("stamps": [{"name": "house"}])"));
  EXPECT_NE(error_.find("differ in size"), std::string::npos) << error_;
}

TEST_F(TilesetToolchainTest, BlockDepthFailsNamingBuildings) {
  image("house_color", 4, 4);
  EXPECT_FALSE(bake(R"("stamps": [{"name": "house", "block_depth": 1}])"));
  EXPECT_NE(error_.find("make it a building"), std::string::npos) << error_;
}

// ── Buildings (spec/75_buildings/DESIGN.md sections 3.1, 7.1) ────────────────

TEST_F(TilesetToolchainTest, BuildingVariantsAreOneTileEach) {
  image("factory_color");
  image("factory-b-down-left_color");
  image("factory-b-down-right_color");
  image("factory-b-top_color");
  image("mill_color_turn_01");
  image("mill_color_turn_02");
  ASSERT_TRUE(bake(R"("grid": {"tile_size": [2, 2], "isometric_width": 8}, "buildings": [
      {"name": "factory", "box": [3, 2, 2], "shadow": "None", "solid": ["###", "##."], "color": [1, 0, 0, 1],
       "images": ["factory", {"isometric": "factory-b", "top": "factory-b-top"}]},
      {"name": "mill", "box": [1, 1, 3]}])")) << error_;
  EXPECT_EQ(out_["grid"]["isometric_width"], 8);
  const json& g = out_["groups"][0];
  EXPECT_EQ(g["kind"], "Building");
  EXPECT_EQ(g["box"], (json{3, 2, 2}));
  EXPECT_EQ(g["solid"], (json{"###", "##."}));
  EXPECT_EQ(g["shadow"], "None");
  ASSERT_EQ(g["variants"].size(), 2u);
  EXPECT_EQ(g["variants"][0], json::array({tile("factory")["id"]}));
  EXPECT_EQ(tile("factory-b")["image_top"], "factory-b-top");
  // An animated image goes by its animation, as the atlas names it.
  EXPECT_EQ(out_["groups"][1]["variants"][0], json::array({tile("mill_turn")["id"]}));
  EXPECT_EQ(out_["groups"][1]["shadow"], "Picture");
}

TEST_F(TilesetToolchainTest, BuildingsKeepTheirIdsWhateverTheirArt) {
  const std::string house = R"({"name": "house", "box": [2, 2, 1])";
  ::testing::internal::CaptureStderr();
  ASSERT_TRUE(bake(R"("buildings": [)" + house + "}]")) << error_; // no image at all
  EXPECT_NE(::testing::internal::GetCapturedStderr().find("no image \"house\""), std::string::npos);
  const json id = out_["groups"][0]["variants"][0][0];
  image("house_color");
  ASSERT_TRUE(bake(R"("buildings": [)" + house + "}]")) << error_;
  EXPECT_EQ(out_["groups"][0]["variants"][0][0], id);
  image("cottage-down_color");
  image("tile-grass_color");
  ASSERT_TRUE(bake(R"("terrains": [{"name": "grass"}], "buildings": [)" + house + R"(, "images": ["cottage"]}])"))
      << error_;
  EXPECT_EQ(out_["groups"][1]["variants"][0][0], id);
  EXPECT_EQ(tile("cottage")["id"], id);
}

TEST_F(TilesetToolchainTest, MalformedBuildingsFail) {
  const auto fails = [&](const std::string& fields, const std::string& why) {
    EXPECT_FALSE(bake(fields)) << fields;
    EXPECT_NE(error_.find(why), std::string::npos) << error_;
  };
  fails(R"("buildings": [{"name": "a"}])", "needs a \"box\"");
  fails(R"("buildings": [{"name": "a", "box": [2, 2]}])", "three integers");
  fails(R"("buildings": [{"name": "a", "box": [2, 0, 1]}])", "1 to 32");
  fails(R"("buildings": [{"name": "a", "box": [2, 33, 1]}])", "1 to 32");
  fails(R"("buildings": [{"name": "a", "box": [2, 2, 1], "solid": ["##"]}])", "2 rows of 2");
  fails(R"("buildings": [{"name": "a", "box": [2, 1, 1], "solid": ["#x"]}])", "1 rows of 2");
  fails(R"("buildings": [{"name": "a", "box": [2, 1, 1], "shadow": "Big"}])", "shadow");
  fails(R"("grid": {"tile_size": [2, 2], "isometric_width": 30}, "buildings": [])", "multiple of 4");
}

TEST_F(TilesetToolchainTest, AddingImagesKeepsExistingTileIds) {
  image("tile-grass_color");
  ASSERT_TRUE(bake(R"("terrains": [{"name": "grass"}])")) << error_;
  const auto id = tile("tile-grass")["id"];
  image("tile-grass-1_color");
  image("tile-aaa_color");
  ASSERT_TRUE(bake(R"("terrains": [{"name": "aaa"}, {"name": "grass"}])")) << error_;
  EXPECT_EQ(tile("tile-grass")["id"], id);
}

TEST_F(TilesetToolchainTest, MissingImagesFail) {
  image("tile-grass_color");
  EXPECT_FALSE(bake(R"("terrains": [{"name": "lava"}])"));
  EXPECT_FALSE(bake(R"("loose": ["nope"])"));
  EXPECT_FALSE(bake(R"("terrains": [{"name": "grass"}], "tiles": {"nope": {"weight": 0}})"));
}

TEST_F(TilesetToolchainTest, SourcesMayReachSiblingFoldersButNotOutsideAssets) {
  image("tile-grass_color");
  toolchain_registry registry;
  register_tileset_toolchain(registry);
  ASSERT_TRUE(bake(R"("terrains": [{"name": "grass"}])")) << error_;
  asset_processor_options options;
  options.assets_dir = root_ / "assets";
  options.output_dir = root_ / "resources";
  options.only_dir = "tilesets";
  auto results = asset_processor(options, registry).run();
  ASSERT_EQ(results.size(), 1u);
  EXPECT_TRUE(results[0].success) << results[0].error;
  EXPECT_TRUE(fs::exists(root_ / "resources" / "tilesets" / "set.tileset"));

  write(root_ / "assets" / "tilesets" / "set.meta",
      R"({"toolchain": "tileset", "sources": [{"role": "images", "path": "../../outside"}]})");
  results = asset_processor(options, registry).run();
  EXPECT_NE(results[0].error.find("escapes"), std::string::npos) << results[0].error;
}

// ── Hand-edited definitions (tileset_definition) ────────────────────────────

TEST_F(TilesetToolchainTest, SaveSourceEjectsAGeneratedTilesetAndRebakes) {
  image("tile-grass_color");
  ASSERT_TRUE(bake(R"("terrains": [{"name": "grass"}])")) << error_;
  const auto bytes = baked::read_file(root_ / "set.tileset");
  auto def = baked::decode_tileset(bytes.data(), bytes.size());
  def.groups[0].name = "meadow";  // an edit the generator cannot express

  const auto out = root_ / "resources";
  std::string error;
  ASSERT_TRUE(save_tileset_source(def, root_ / "assets", out, "tilesets/set.tileset", error)) << error;
  const auto source = root_ / "assets" / "tilesets" / "set.tileset.json";
  ASSERT_TRUE(fs::exists(source));
  std::ifstream meta_in(root_ / "assets" / "tilesets" / "set.meta");
  const auto meta = json::parse(meta_in);
  EXPECT_EQ(meta["toolchain"], "tileset_definition");
  EXPECT_EQ(meta["sources"][0]["path"], "set.tileset.json");
  EXPECT_EQ(meta["generated_from"]["toolchain"], "tileset");  // the rules are kept

  const auto rebaked = baked::read_file(out / "tilesets" / "set.tileset");
  EXPECT_EQ(baked::decode_tileset(rebaked.data(), rebaked.size()), def);

  // A second save keeps the (already ejected) .meta as it is.
  def.groups[0].name = "field";
  ASSERT_TRUE(save_tileset_source(def, root_ / "assets", out, "tilesets/set.tileset", error)) << error;
  std::ifstream again_in(root_ / "assets" / "tilesets" / "set.meta");
  EXPECT_EQ(json::parse(again_in), meta);
  const auto third = baked::read_file(out / "tilesets" / "set.tileset");
  EXPECT_EQ(baked::decode_tileset(third.data(), third.size()).groups[0].name, "field");

  // The edit survives a full rebuild of the project.
  toolchain_registry registry;
  register_tileset_toolchain(registry);
  register_tileset_definition_toolchain(registry);
  asset_processor_options options;
  options.assets_dir = root_ / "assets";
  options.output_dir = root_ / "rebuilt";
  options.only_dir = "tilesets";
  options.force = true;
  for (const auto& r : asset_processor(options, registry).run())
    EXPECT_TRUE(r.success) << r.error;
  const auto rebuilt = baked::read_file(root_ / "rebuilt" / "tilesets" / "set.tileset");
  EXPECT_EQ(baked::decode_tileset(rebuilt.data(), rebuilt.size()), def);
}

TEST_F(TilesetToolchainTest, InvalidDefinitionSourceFailsNamingTheFile) {
  const auto source = root_ / "assets" / "tilesets" / "bad.tileset.json";
  write(source, R"({"groups": []})");  // no atlas
  toolchain_input in;
  in.output_name = "bad";
  in.sources = {{"definition", source}};
  in.output_dir = root_;
  std::vector<fs::path> outputs;
  std::string error;
  EXPECT_FALSE(tileset_definition_toolchain{}.process(in, outputs, error));
  EXPECT_NE(error.find("bad.tileset.json"), std::string::npos) << error;
  EXPECT_NE(error.find("atlas"), std::string::npos) << error;
}

} // namespace

TEST(TilesetToolchains, BakeAgainWhenTheBakedFormatChanges) {
  EXPECT_EQ(tileset_toolchain{}.output_version(), baked::kTilesetFormatVersion);
  EXPECT_EQ(tileset_definition_toolchain{}.output_version(), baked::kTilesetFormatVersion);
}

} // namespace bdg::genie::toolchains
