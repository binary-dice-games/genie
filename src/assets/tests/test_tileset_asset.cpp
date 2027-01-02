// MIT License © 2026 Binary Dice Games
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "src/assets/atlas_asset.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/baked/baked_file.hpp"
#include "src/server/genie_registry.hpp"

#include <atomic>
#include <fstream>
#include <string>

using namespace bdg::bison;

namespace genie = bdg::genie;

namespace {

/// The DESIGN 5.2 example.
const char* kDesignExample = R"({
  "format": 1,
  "atlas": "textures/terrain.atlas",
  "grid": {"tile_size": [32, 32]},
  "properties": [{"name": "footstep", "type": "string", "default": "grass"}],
  "groups": [
    {"id": 1, "name": "grass", "kind": "Terrain", "color": [0.3, 0.7, 0.3, 1]},
    {"id": 2, "name": "water", "kind": "Terrain", "color": [0.2, 0.4, 0.9, 1],
     "properties": {"collision": "Full", "footstep": "splash"}},
    {"id": 3, "name": "well", "kind": "Stamp", "color": [0.6, 0.6, 0.6, 1],
     "variants": [[5]], "properties": {"collision": "Full"}},
    {"id": 4, "name": "house", "kind": "Stamp", "size": [2, 2], "anchor": [0, 1],
     "variants": [[6, 7, 8, 9]]}
  ],
  "tiles": [
    {"id": 1, "image": "tile-grass", "group": 1, "corners": [1, 1, 1, 1]},
    {"id": 2, "image": "tile-grass-1", "group": 1, "corners": [1, 1, 1, 1], "weight": 0.3},
    {"id": 3, "image": "tile-water", "animation": "tile-water_flow", "group": 2, "corners": [2, 2, 2, 2]},
    {"id": 4, "image": "edge-grass-water-01", "corners": [2, 1, 1, 1]},
    {"id": 5, "image": "well", "group": 3, "stamp_cell": [0, 0]},
    {"id": 6, "image": "house@0,0", "group": 4, "stamp_cell": [0, 0]},
    {"id": 7, "image": "house@1,0", "group": 4, "stamp_cell": [1, 0]},
    {"id": 8, "image": "house@0,1", "group": 4, "stamp_cell": [0, 1], "properties": {"collision": "Full"}},
    {"id": 9, "image": "house@1,1", "group": 4, "stamp_cell": [1, 1], "properties": {"collision": "Full"}}
  ],
  "next_tile_id": 10
})";

class TilesetAssetTest : public ::testing::Test {
 protected:
  void SetUp() override {
    genie::register_engine_classes();
  }

  std::filesystem::path temp_path(const std::string& ext) {
    static std::atomic<int> counter{0};
    return std::filesystem::temp_directory_path() /
        ("genie_tileset_test_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()) + "_" +
         std::to_string(counter++) + ext);
  }

  std::shared_ptr<genie::tileset_asset> load(const std::string& text) {
    auto path = temp_path(".tileset");
    bdg::genie::test::write_baked_tileset(path, text);
    auto ts = dynamic::instantiate<genie::tileset_asset>("genie"_key, "TilesetAsset"_key);
    EXPECT_TRUE(ts->load_contents(path));
    std::filesystem::remove(path);
    return ts;
  }

  bool parses(const std::string& text, std::string* error_out = nullptr) {
    genie::tileset_definition def;
    std::string error;
    bool ok = genie::parse_tileset(text, def, error);
    if (error_out)
      *error_out = error;
    return ok;
  }

  std::shared_ptr<genie::atlas_asset> atlas(const std::string& manifest) {
    auto path = temp_path(".atlas");
    std::ofstream(path, std::ios::binary) << bdg::genie::test::baked_atlas(manifest);
    auto a = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
    EXPECT_TRUE(a->load_contents(path));
    std::filesystem::remove(path);
    return a;
  }
};

std::string image_entry(const std::string& name, int x) {
  return "{\"name\": \"" + name + "\", \"page\": 0, \"x\": " + std::to_string(x) + ", \"y\": 0, \"w\": 16, \"h\": 16}";
}

genie::tile_property_value str(const char* s) {
  return std::string{s};
}

} // namespace

// ── Format ───────────────────────────────────────────────────────────────────

TEST_F(TilesetAssetTest, LoadsMinimalFile) {
  auto ts = load(R"({"atlas": "a.atlas"})");
  EXPECT_EQ(ts->definition().atlas, "a.atlas");
  EXPECT_TRUE(ts->definition().tiles.empty());
  EXPECT_GT(ts->revision(), 0);
}

TEST_F(TilesetAssetTest, LoadsDesignExample) {
  auto ts = load(kDesignExample);
  const auto& def = ts->definition();
  EXPECT_EQ(def.groups.size(), 4u);
  EXPECT_EQ(def.tiles.size(), 9u);
  EXPECT_EQ(def.next_tile_id, 10);
  ASSERT_NE(ts->group(4), nullptr);
  EXPECT_EQ(ts->group(4)->kind, genie::tile_group_kind::Stamp);
  EXPECT_EQ(ts->group(4)->size, (std::array<int32_t, 2>{2, 2}));
  ASSERT_NE(ts->tile(3), nullptr);
  EXPECT_EQ(ts->tile(3)->animation, "tile-water_flow");
  // Mirrored into bison fields.
  EXPECT_EQ(ts->get_as<std::string>("atlas"_key, ""), "textures/terrain.atlas");
  auto* tiles = ts->findField<dynamic_ptr>("tiles"_key);
  ASSERT_TRUE(tiles && *tiles);
  EXPECT_EQ((*tiles)->size(), 9u);
}

TEST_F(TilesetAssetTest, SaveLoadRoundTrip) {
  genie::tileset_definition def;
  std::string error;
  ASSERT_TRUE(genie::parse_tileset(kDesignExample, def, error)) << error;
  genie::tileset_definition again;
  ASSERT_TRUE(genie::parse_tileset(genie::serialize_tileset(def), again, error)) << error;
  EXPECT_EQ(def, again);
}

TEST_F(TilesetAssetTest, OnlyOrthogonalGridsAreAccepted) {
  EXPECT_TRUE(parses(R"({"atlas": "a", "grid": {"orientation": "Orthogonal", "tile_size": [32, 32]}})"));
  for (const char* orientation : {"Isometric", "Hexagonal", "Staggered"}) {
    std::string error;
    EXPECT_FALSE(parses(std::string{R"({"atlas": "a", "grid": {"orientation": ")"} + orientation +
            R"(", "tile_size": [64, 32]}})", &error)) << orientation;
    EXPECT_NE(error.find("View Pitch"), std::string::npos) << error;
  }
}

TEST_F(TilesetAssetTest, BakedRoundTripKeepsEveryField) {
  genie::tileset_definition def;
  std::string error;
  ASSERT_TRUE(genie::parse_tileset(kDesignExample, def, error)) << error;
  def.groups[2].variant_weights = {0.5f};
  def.groups[3].variants[0][1] = 0; // the corner of a block without a face
  def.groups[3].block_depth = 1;
  def.groups[3].anchor = {0, 0};
  def.tiles[0].properties["ramp_heights"] = std::vector<float>{0.25f, 0.75f};
  def.tiles[1].properties["nav_cost"] = 2.5f;
  const auto bytes = genie::baked::encode_tileset(def);
  EXPECT_EQ(genie::baked::decode_tileset(bytes.data(), bytes.size()), def);
}

// ── Buildings (spec/75_buildings/DESIGN.md sections 3.1, 3.4) ─────────────────

/// Building "house" whose variants show @p tiles (JSON members of each).
static std::string building_tileset(const std::vector<std::string>& tiles, int isometric_width = 64) {
  std::string layouts, list;
  for (size_t i = 0; i < tiles.size(); ++i) {
    const std::string id = std::to_string(i + 1);
    layouts += (i ? ", [" : "[") + id + "]";
    list += (i ? "," : "") + ("{\"id\": " + id) + ", \"group\": 1, " + tiles[i] + "}";
  }
  return R"({"atlas": "a.atlas", "grid": {"tile_size": [16, 16], "isometric_width": )" + std::to_string(isometric_width) +
      R"(}, "groups": [{"id": 1, "name": "house", "kind": "Building", "box": [3, 2, 1], "solid": ["###", "#.#"],
      "shadow": "None", "variants": [)" + layouts + "]}], \"tiles\": [" + list + "]}";
}

TEST_F(TilesetAssetTest, BuildingsSurviveEveryForm) {
  genie::tileset_definition def;
  std::string error;
  ASSERT_TRUE(genie::parse_tileset(
      building_tileset({R"("image": "a", "image_top": "b", "image_side": "c", "frame_rate": 4)", R"("image": "")"}), def, error))
      << error;
  def.groups[0].variant_weights = {1.0f, 0.5f};
  const auto bytes = genie::baked::encode_tileset(def);
  EXPECT_EQ(genie::baked::decode_tileset(bytes.data(), bytes.size()), def);
  genie::tileset_definition again;
  ASSERT_TRUE(genie::parse_tileset(genie::serialize_tileset(def), again, error)) << error;
  EXPECT_EQ(def, again);
}

TEST_F(TilesetAssetTest, BuildingPicturesAreTheDrawnDirectionsOnly) {
  using genie::view_pitch;
  const auto a = atlas(R"({"page_size": 256, "channels": {"albedo": 1}, "directions": [{"image": "fort", "mirror": true}],
      "images": [)" + image_entry("plain", 0) + "," + image_entry("hut-down-left", 16) + "," + image_entry("hut-down-right", 32) +
      "," + image_entry("hut-right", 48) + "," + image_entry("lone-up-left", 64) + "," + image_entry("fort-down-left", 80) +
      "," + image_entry("roof", 96) + "]}");
  const auto ts = load(building_tileset({R"("image": "plain")", R"("image": "hut")", R"("image": "lone")",
      R"("image": "fort")", R"("image": "plain", "image_top": "roof", "image_side": "hut")", R"("image": "gone")"}));
  const auto shown = [&](int variant, view_pitch pitch) {
    std::map<int, std::string> out;
    const auto& p = ts->pictures_of(*ts->tile(variant), *a, pitch);
    for (int slot = 0; slot < genie::kDirectionSlots; ++slot)
      if (p.first[static_cast<size_t>(slot)] >= 0)
        out[slot] = a->image(p.first[static_cast<size_t>(slot)]).name + (p.mirrored >> slot & 1 ? " mirrored" : "");
    return out;
  };
  using slots = std::map<int, std::string>;
  EXPECT_EQ(shown(1, view_pitch::isometric), (slots{{14, "plain"}}));
  EXPECT_EQ(shown(1, view_pitch::top), (slots{{14, "plain"}})) << "no top view shows a diagonal";
  EXPECT_EQ(shown(2, view_pitch::isometric), (slots{{2, "hut-down-right"}, {4, "hut-right"}, {14, "hut-down-left"}}));
  EXPECT_EQ(shown(3, view_pitch::isometric), (slots{{10, "lone-up-left"}})) << "one direction forms no set";
  EXPECT_EQ(shown(4, view_pitch::isometric), (slots{{2, "fort-down-left mirrored"}, {14, "fort-down-left"}}));
  EXPECT_EQ(shown(5, view_pitch::top), (slots{{0, "roof"}}));
  EXPECT_EQ(shown(5, view_pitch::side), (slots{{2, "hut-down-right"}, {4, "hut-right"}, {14, "hut-down-left"}}));
  EXPECT_EQ(shown(1, view_pitch::side), slots{});
  EXPECT_EQ(shown(6, view_pitch::isometric), slots{});
  // Without isometric art a picture without a direction is a top view's.
  const auto top = load(building_tileset({R"("image": "plain")"}, 0));
  EXPECT_EQ(top->pictures_of(*top->tile(1), *a, view_pitch::top).first[0], a->image_index("plain"));
}

TEST_F(TilesetAssetTest, LoadRejectsJsonStaleAndTruncatedFiles) {
  auto try_load = [&](const std::string& bytes) {
    auto path = temp_path(".tileset");
    std::ofstream(path, std::ios::binary) << bytes;
    auto ts = dynamic::instantiate<genie::tileset_asset>("genie"_key, "TilesetAsset"_key);
    bool ok = ts->load_contents(path);
    std::filesystem::remove(path);
    return ok;
  };
  EXPECT_FALSE(try_load(kDesignExample));  // a JSON source is not a baked file
  std::string baked = bdg::genie::test::baked_tileset(kDesignExample);
  EXPECT_TRUE(try_load(baked));
  EXPECT_FALSE(try_load(baked.substr(0, baked.size() / 2)));
  std::string stale = baked;
  stale[4] = static_cast<char>(stale[4] + 1);  // version
  EXPECT_FALSE(try_load(stale));
  std::string foreign = baked;
  foreign[0] = 'X';  // magic
  EXPECT_FALSE(try_load(foreign));
}

TEST_F(TilesetAssetTest, DecodeRejectsAnInvalidDefinition) {
  genie::tileset_definition def;
  def.atlas = "a.atlas";
  def.tiles.push_back({});
  def.tiles.back().id = 5;  // next_tile_id stays 1: invalid
  const auto bytes = genie::baked::encode_tileset(def);
  EXPECT_THROW(genie::baked::decode_tileset(bytes.data(), bytes.size()), genie::baked::baked_error);
}

TEST_F(TilesetAssetTest, FutureFormatFails) {
  std::string error;
  EXPECT_FALSE(parses(R"({"format": 2, "atlas": "a.atlas"})", &error));
  EXPECT_NE(error.find("format"), std::string::npos);
}

TEST_F(TilesetAssetTest, MissingAtlasFails) {
  EXPECT_FALSE(parses(R"({"groups": []})"));
}

TEST_F(TilesetAssetTest, DuplicateIdFails) {
  EXPECT_FALSE(parses(R"({"atlas": "a", "groups": [{"id": 1, "name": "a"}, {"id": 1, "name": "b"}]})"));
  EXPECT_FALSE(parses(R"({"atlas": "a", "tiles": [{"id": 3, "image": "x"}, {"id": 3, "image": "y"}]})"));
}

TEST_F(TilesetAssetTest, CornerCountMustBeFour) {
  const char* square_with_six = R"({"atlas": "a", "groups": [{"id": 1, "name": "g"}],
    "tiles": [{"id": 1, "image": "x", "corners": [1, 1, 1, 1, 1, 1]}]})";
  EXPECT_FALSE(parses(square_with_six));
}

TEST_F(TilesetAssetTest, CornersMustNameTerrainGroups) {
  EXPECT_FALSE(parses(R"({"atlas": "a", "groups": [{"id": 1, "name": "s", "kind": "Stamp"}],
    "tiles": [{"id": 1, "image": "x", "corners": [1, 1, 1, 1]}]})"));
}

TEST_F(TilesetAssetTest, StampVariantValidated) {
  // Wrong size.
  EXPECT_FALSE(parses(R"({"atlas": "a", "groups": [{"id": 1, "name": "s", "kind": "Stamp", "size": [2, 1], "variants": [[1]]}],
    "tiles": [{"id": 1, "image": "x", "group": 1, "stamp_cell": [0, 0]}]})"));
  // A piece listed at the wrong cell.
  EXPECT_FALSE(parses(R"({"atlas": "a", "groups": [{"id": 1, "name": "s", "kind": "Stamp", "size": [2, 1], "variants": [[0, 1]]}],
    "tiles": [{"id": 1, "image": "x", "group": 1, "stamp_cell": [0, 0]}]})"));
  // A tile of another group.
  EXPECT_FALSE(parses(R"({"atlas": "a", "groups": [{"id": 1, "name": "s", "kind": "Stamp", "variants": [[1]]},
    {"id": 2, "name": "t", "kind": "Stamp"}], "tiles": [{"id": 1, "image": "x", "group": 2, "stamp_cell": [0, 0]}]})"));
}

TEST_F(TilesetAssetTest, BlockStampValidated) {
  const auto block = [this](const std::string& fields, const std::string& layout = "1, 0, 2, 3") {
    return parses(R"({"atlas": "a", "groups": [{"id": 1, "name": "s", "kind": "Stamp", "size": [2, 2], )" + fields +
        R"(, "variants": [[)" + layout + R"(]]}], "tiles": [
        {"id": 1, "image": "x", "group": 1, "stamp_cell": [0, 0]}, {"id": 2, "image": "x", "group": 1, "stamp_cell": [0, 1]},
        {"id": 3, "image": "x", "group": 1, "stamp_cell": [1, 1]}, {"id": 4, "image": "x", "group": 1, "stamp_cell": [1, 0]}]})");
  };
  EXPECT_TRUE(block(R"("block_depth": 1)")); // the default anchor is on the top
  EXPECT_TRUE(block(R"("block_depth": 1, "anchor": [0, 0])"));
  EXPECT_FALSE(block(R"("block_depth": 1, "anchor": [0, 1])"));
  EXPECT_FALSE(block(R"("block_depth": 2)")); // no room for a south or east face
  EXPECT_FALSE(block(R"("block_depth": -1)"));
  EXPECT_FALSE(block(R"("block_depth": 1)", "1, 4, 2, 3")); // a piece on no face
}

TEST_F(TilesetAssetTest, UnknownPropertyFails) {
  EXPECT_FALSE(parses(R"({"atlas": "a", "tiles": [{"id": 1, "image": "x", "properties": {"nope": 1}}]})"));
}

// ── Lookup ───────────────────────────────────────────────────────────────────

TEST_F(TilesetAssetTest, CandidatesMatchCorners) {
  auto ts = load(kDesignExample);
  const auto& grass = ts->candidates({1, 1, 1, 1});
  ASSERT_EQ(grass.size(), 2u);
  EXPECT_EQ(grass[0].id, 1);
  EXPECT_EQ(grass[1].id, 2);
  EXPECT_FLOAT_EQ(grass[1].weight, 0.3f);
  EXPECT_EQ(ts->candidates({2, 1, 1, 1}).size(), 1u);
  EXPECT_TRUE(ts->candidates({2, 2, 1, 1}).empty());
}

TEST_F(TilesetAssetTest, TransitionPathFindsIntermediateGroup) {
  auto ts = load(R"({"atlas": "a", "groups": [
      {"id": 1, "name": "forest"}, {"id": 2, "name": "field"}, {"id": 3, "name": "beach"}, {"id": 4, "name": "lava"}],
    "tiles": [{"id": 1, "image": "fe", "corners": [1, 2, 2, 2]}, {"id": 2, "image": "fb", "corners": [2, 3, 3, 3]}]})");
  EXPECT_TRUE(ts->has_transition(1, 2));
  EXPECT_TRUE(ts->has_transition(2, 1));
  EXPECT_FALSE(ts->has_transition(1, 3));
  EXPECT_EQ(ts->transition_path(1, 3), (std::vector<int32_t>{1, 2, 3}));
  EXPECT_EQ(ts->transition_path(3, 3), (std::vector<int32_t>{3}));
  EXPECT_TRUE(ts->transition_path(1, 4).empty());
}

TEST_F(TilesetAssetTest, PropertyInheritance) {
  auto ts = load(kDesignExample);
  EXPECT_EQ(ts->property(1, "footstep"), str("grass"));  // schema default
  EXPECT_EQ(ts->property(3, "footstep"), str("splash")); // group value
  EXPECT_EQ(ts->collision(3), genie::tile_collision::Full);
  EXPECT_EQ(ts->collision(6), genie::tile_collision::None);  // house roof
  EXPECT_EQ(ts->collision(8), genie::tile_collision::Full);  // tile override
  EXPECT_FALSE(ts->property(1, "missing").has_value());
}

TEST_F(TilesetAssetTest, TransitionTileInheritsMajorityCorner) {
  auto ts = load(kDesignExample);
  // Tile 4: corners [water, grass, grass, grass] -> grass majority.
  EXPECT_EQ(ts->collision(4), genie::tile_collision::None);
  auto tie = load(R"({"atlas": "a", "groups": [
      {"id": 1, "name": "grass"}, {"id": 2, "name": "water", "properties": {"collision": "Full"}}],
    "tiles": [{"id": 1, "image": "e", "corners": [2, 2, 1, 1]}]})");
  // A tie goes to the later group in palette order (water).
  EXPECT_EQ(tie->collision(1), genie::tile_collision::Full);
}

TEST_F(TilesetAssetTest, BuiltInPropertiesAlwaysPresent) {
  auto ts = load(R"({"atlas": "a"})");
  for (const char* name : {"collision", "ramp_heights", "nav_cost"})
    EXPECT_NE(ts->property_def(name), nullptr) << name;
  EXPECT_EQ(ts->ramp_heights(123), (std::array<float, 2>{0.0f, 1.0f}));
  EXPECT_EQ(ts->property(1, "nav_cost"), genie::tile_property_value{1.0f});
}

TEST_F(TilesetAssetTest, SaveToWritesLoadableFile) {
  auto ts = load(kDesignExample);
  auto path = temp_path(".tileset");
  ts->save_to(path);
  auto again = dynamic::instantiate<genie::tileset_asset>("genie"_key, "TilesetAsset"_key);
  ASSERT_TRUE(again->load_contents(path));
  EXPECT_EQ(again->definition(), ts->definition());
  std::filesystem::remove(path);
}

TEST_F(TilesetAssetTest, CloneKeepsDefinition) {
  auto ts = load(kDesignExample);
  auto clone = std::dynamic_pointer_cast<genie::tileset_asset>(ts->clone_ptr());
  ASSERT_NE(clone, nullptr);
  EXPECT_EQ(clone->definition(), ts->definition());
  EXPECT_EQ(clone->candidates({1, 1, 1, 1}).size(), 2u);
}

// ── Editing ──────────────────────────────────────────────────────────────────

TEST_F(TilesetAssetTest, IdsAreNeverReused) {
  auto ts = load(kDesignExample);
  ts->remove_tile(9 - 0);  // highest id
  genie::tile_def t;
  t.image = "rock";
  int32_t id = ts->add_tile(t);
  EXPECT_EQ(id, 10);
  int32_t g = ts->add_group("dirt", genie::tile_group_kind::Terrain);
  ts->remove_group(g);
  EXPECT_GT(ts->add_group("sand", genie::tile_group_kind::Terrain), g);
}

TEST_F(TilesetAssetTest, AddTileToTerrainGroupFillsCorners) {
  auto ts = load(kDesignExample);
  genie::tile_def t;
  t.image = "tile-grass-2";
  t.group = 1;
  int32_t id = ts->add_tile(t);
  EXPECT_EQ(ts->tile(id)->corners, (std::vector<int32_t>{1, 1, 1, 1}));
  EXPECT_EQ(ts->candidates({1, 1, 1, 1}).size(), 3u);
}

TEST_F(TilesetAssetTest, RemoveTileClearsStampCells) {
  auto ts = load(kDesignExample);
  ts->remove_tile(7);
  EXPECT_EQ(ts->group(4)->variants[0], (std::vector<int32_t>{6, 0, 8, 9}));
}

TEST_F(TilesetAssetTest, RemovingUsedTerrainGroupIsRefused) {
  auto ts = load(kDesignExample);
  EXPECT_THROW(ts->remove_group(2), std::runtime_error);  // used by transition tile 4
  EXPECT_NE(ts->group(2), nullptr);
  ts->remove_group(3);  // a stamp: its tile becomes loose
  EXPECT_EQ(ts->group(3), nullptr);
  EXPECT_EQ(ts->tile(5)->group, 0);
}

TEST_F(TilesetAssetTest, EveryEditBumpsRevision) {
  auto ts = load(kDesignExample);
  int32_t r = ts->revision();
  ts->set_property(true, 1, "footstep", str("moss"));
  EXPECT_GT(ts->revision(), r);
  r = ts->revision();
  ts->add_group("x", genie::tile_group_kind::Stamp);
  EXPECT_GT(ts->revision(), r);
  EXPECT_EQ(ts->get_as<int32_t>("revision"_key, -1), ts->revision());
}

TEST_F(TilesetAssetTest, InvalidEditLeavesDefinitionUnchanged) {
  auto ts = load(kDesignExample);
  auto before = ts->definition();
  genie::tile_def bad = *ts->tile(1);
  bad.corners = {1, 2, 3};
  EXPECT_THROW(ts->set_tile(1, bad), std::runtime_error);
  EXPECT_EQ(ts->definition(), before);
}

TEST_F(TilesetAssetTest, StampFromSlicesKeepsSourceOrder) {
  std::string images;
  int x = 0;
  for (int row = 0; row < 8; ++row)
    for (int col = 0; col < 8; ++col) {
      if (row == 0 && col == 7)
        continue;  // a transparent piece the toolchain skipped
      std::string name = "house@" + std::to_string(col) + "," + std::to_string(row);
      if (!images.empty())
        images += ",";
      images += "{\"name\": \"" + name + "\", \"page\": 0, \"x\": " + std::to_string(x) +
          ", \"y\": 0, \"w\": 16, \"h\": 16, \"slice\": {\"source\": \"house\", \"col\": " + std::to_string(col) +
          ", \"row\": " + std::to_string(row) + ", \"cols\": 8, \"rows\": 8}}";
      x += 16;
    }
  auto a = atlas("{\"page_size\": 2048, \"channels\": {\"albedo\": 1}, \"images\": [" + images + "]}");
  auto ts = load(R"({"atlas": "a"})");
  int32_t g = ts->add_stamp_from_slices(*a, "house", "House");
  const genie::tile_group* group = ts->group(g);
  ASSERT_NE(group, nullptr);
  EXPECT_EQ(group->name, "House");
  EXPECT_EQ(group->size, (std::array<int32_t, 2>{8, 8}));
  EXPECT_EQ(group->anchor, (std::array<int32_t, 2>{0, 7}));
  ASSERT_EQ(group->variants.size(), 1u);
  const auto& layout = group->variants[0];
  ASSERT_EQ(layout.size(), 64u);
  EXPECT_EQ(layout[7], 0);
  for (int row = 0; row < 8; ++row)
    for (int col = 0; col < 8; ++col) {
      int32_t id = layout[static_cast<size_t>(row * 8 + col)];
      if (row == 0 && col == 7)
        continue;
      const genie::tile_def* t = ts->tile(id);
      ASSERT_NE(t, nullptr);
      EXPECT_EQ(t->image, "house@" + std::to_string(col) + "," + std::to_string(row));
      EXPECT_EQ(t->stamp_cell, (std::array<int32_t, 2>{col, row}));
    }
}

TEST_F(TilesetAssetTest, StampVariantSizeMustMatch) {
  auto a = atlas("{\"page_size\": 256, \"channels\": {\"albedo\": 1}, \"images\": ["
                 "{\"name\": \"a@0,0\", \"page\": 0, \"x\": 0, \"y\": 0, \"w\": 16, \"h\": 16, \"slice\": {\"source\": \"a\", \"col\": 0, \"row\": 0, \"cols\": 1, \"rows\": 1}},"
                 "{\"name\": \"b@0,0\", \"page\": 0, \"x\": 16, \"y\": 0, \"w\": 16, \"h\": 16, \"slice\": {\"source\": \"b\", \"col\": 0, \"row\": 0, \"cols\": 2, \"rows\": 1}},"
                 "{\"name\": \"c@0,0\", \"page\": 0, \"x\": 32, \"y\": 0, \"w\": 16, \"h\": 16, \"slice\": {\"source\": \"c\", \"col\": 0, \"row\": 0, \"cols\": 1, \"rows\": 1}}]}");
  auto ts = load(R"({"atlas": "a"})");
  int32_t g = ts->add_stamp_from_slices(*a, "a", "rock");
  EXPECT_THROW(ts->add_stamp_from_slices(*a, "b", "", g), std::runtime_error);
  ts->add_stamp_from_slices(*a, "c", "", g);
  EXPECT_EQ(ts->group(g)->variants.size(), 2u);
  EXPECT_THROW(ts->add_stamp_variant(g, {1, 2}), std::runtime_error);
}

TEST_F(TilesetAssetTest, FillTransitionsFromDemoPattern) {
  std::vector<std::string> images{"tile-grass", "tile-water"};
  for (int bits = 1; bits <= 14; ++bits)
    images.push_back("edge-grass-water-" + std::string(bits < 10 ? "0" : "") + std::to_string(bits));
  auto ts = load(R"({"atlas": "a", "groups": [{"id": 1, "name": "grass"}, {"id": 2, "name": "water"}]})");
  EXPECT_EQ(ts->fill_transitions_from_pattern(images, 1, 2, "edge-{a}-{b}-{bits:02}"), 14);
  // bits 5 = TL + BR are water.
  const auto& c = ts->candidates({2, 1, 2, 1});
  ASSERT_EQ(c.size(), 1u);
  EXPECT_EQ(ts->tile(c[0].id)->image, "edge-grass-water-05");
  // Running it again adds nothing.
  EXPECT_EQ(ts->fill_transitions_from_pattern(images, 1, 2, "edge-{a}-{b}-{bits:02}"), 0);
  EXPECT_TRUE(ts->has_transition(1, 2));
}

TEST_F(TilesetAssetTest, SetPropertyRejectsWrongType) {
  auto ts = load(kDesignExample);
  EXPECT_THROW(ts->set_property(false, 1, "nav_cost", str("fast")), std::runtime_error);
  EXPECT_THROW(ts->set_property(false, 1, "unknown", genie::tile_property_value{true}), std::runtime_error);
  ts->set_property(false, 1, "nav_cost", genie::tile_property_value{int32_t{2}});  // int coerces to float
  EXPECT_EQ(ts->property(1, "nav_cost"), genie::tile_property_value{2.0f});
  ts->set_property(false, 1, "nav_cost", std::nullopt);
  EXPECT_EQ(ts->property(1, "nav_cost"), genie::tile_property_value{1.0f});
}

TEST_F(TilesetAssetTest, BuiltInPropertiesCannotBeRemoved) {
  auto ts = load(kDesignExample);
  EXPECT_THROW(ts->set_property_schema({}), std::runtime_error);
  auto schema = genie::builtin_tile_properties();
  schema.push_back({"damage", genie::tile_property_type::Int, int32_t{0}});
  ts->set_property_schema(schema);  // drops "footstep" and its values
  EXPECT_EQ(ts->property_def("footstep"), nullptr);
  EXPECT_TRUE(ts->group(2)->properties.count("collision"));
  EXPECT_FALSE(ts->group(2)->properties.count("footstep"));
}

TEST_F(TilesetAssetTest, BisonMethodsEditTheDefinition) {
  auto ts = load(kDesignExample);
  dynamic params;
  params["name"_key] = std::string{"sand"};
  params["kind"_key] = std::string{"Terrain"};
  dynamic r = ts->call("add_group"_key, params);
  int32_t id = r.get_as<int32_t>("id"_key, 0);
  ASSERT_NE(ts->group(id), nullptr);
  dynamic prop;
  prop["target"_key] = std::string{"group"};
  prop["id"_key] = id;
  prop["name"_key] = std::string{"collision"};
  prop["value"_key] = std::string{"Full"};
  ts->call("set_property"_key, prop);
  EXPECT_EQ(ts->collision(0), genie::tile_collision::None);
  dynamic tile;
  tile["image"_key] = std::string{"tile-sand"};
  tile["group"_key] = id;
  int32_t tid = ts->call("add_tile"_key, tile).get_as<int32_t>("id"_key, 0);
  EXPECT_EQ(ts->collision(tid), genie::tile_collision::Full);
}

TEST_F(TilesetAssetTest, TerrainTileWithoutCornersIsFullTile) {
  auto ts = load(R"({"atlas": "a", "groups": [{"id": 1, "name": "grass"}], "tiles": [{"id": 1, "image": "g", "group": 1}]})");
  EXPECT_EQ(ts->tile(1)->corners, (std::vector<int32_t>{1, 1, 1, 1}));
  EXPECT_EQ(ts->candidates({1, 1, 1, 1}).size(), 1u);
}
