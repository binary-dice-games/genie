// MIT License © 2026 Binary Dice Games
/**
 * @file test_tileset_meta.cpp
 * @brief Tests of the `.meta` edits behind the Inspector's tileset editor
 *        (spec/51_tileset_editor/DESIGN.md).
 */
#include "src/editor/tileset_meta.hpp"

#include <gtest/gtest.h>

#include <nlohmann/json.hpp>

namespace genie = bdg::genie;
namespace tsm = bdg::genie::tileset_meta;
using ojson = nlohmann::ordered_json;

namespace {

/// A generated tileset: grass and water terrains, one transition, a 1 x 2 house.
genie::tileset_definition sample() {
  genie::tileset_definition def;
  std::string error;
  const bool ok = genie::parse_tileset(R"({
    "format": 1, "atlas": "textures/t.atlas",
    "grid": {"orientation": "Orthogonal", "tile_size": [16, 16]},
    "properties": [{"name": "footstep", "type": "string", "default": "dirt"}],
    "groups": [
      {"id": 1, "name": "grass", "kind": "Terrain"},
      {"id": 2, "name": "water", "kind": "Terrain", "properties": {"collision": "Full"}},
      {"id": 3, "name": "house", "kind": "Stamp", "size": [1, 2], "anchor": [0, 1], "variants": [[5, 6]]}
    ],
    "tiles": [
      {"id": 1, "image": "grass", "group": 1},
      {"id": 2, "image": "water", "group": 2},
      {"id": 4, "image": "edge-grass-water-01", "corners": [2, 1, 1, 1]},
      {"id": 5, "image": "house@0,0", "group": 3, "stamp_cell": [0, 0]},
      {"id": 6, "image": "house@0,1", "group": 3, "stamp_cell": [0, 1], "properties": {"collision": "Full"}}
    ],
    "next_tile_id": 7, "next_group_id": 4})",
      def, error);
  EXPECT_TRUE(ok) << error;
  return def;
}

const genie::tile_def& tile(const genie::tileset_definition& def, int32_t id) {
  for (const auto& t : def.tiles)
    if (t.id == id)
      return t;
  throw std::runtime_error("no tile");
}

genie::tile_property_value text(const char* s) {
  return std::string{s};
}

} // namespace

// ── Tile properties ─────────────────────────────────────────────────────────

TEST(TilesetMeta, OnlyTilesetToolchainMetasAreEditable) {
  EXPECT_TRUE(tsm::is_editable(ojson::parse(R"({"toolchain": "tileset"})")));
  EXPECT_FALSE(tsm::is_editable(ojson::parse(R"({"toolchain": "tileset_definition"})")));
  EXPECT_FALSE(tsm::is_editable(ojson::object()));
}

TEST(TilesetMeta, SetTilePropertyWritesAnOverrideByImageName) {
  ojson meta = ojson::object();
  const auto def = sample();
  ASSERT_TRUE(tsm::set_tile_property(meta, tile(def, 1), "collision", text("Full")));
  EXPECT_EQ(meta["tiles"]["grass"]["properties"], ojson::parse(R"({"collision": "Full"})"));
  EXPECT_TRUE(tsm::set_tile_property(meta, tile(def, 1), "collision", text("None"))) << "a different value is a change";
}

TEST(TilesetMeta, SettingTheSameValueAgainChangesNothing) {
  auto def = sample();
  std::string error;
  ojson meta = ojson::object();
  ASSERT_TRUE(tsm::set_tile_property(meta, tile(def, 1), "collision", text("Full")));
  ASSERT_TRUE(tsm::apply_meta(meta, def, error)) << error;
  EXPECT_FALSE(tsm::set_tile_property(meta, tile(def, 1), "collision", text("Full")));
}

TEST(TilesetMeta, AnOverrideKeepsTheTilesOtherOwnProperties) {
  // The toolchain replaces a tile's properties wholesale, so painting nav_cost
  // on the house's foot must not lose the collision a stamp row gave it.
  auto def = sample();
  ojson meta = ojson::object();
  ASSERT_TRUE(tsm::set_tile_property(meta, tile(def, 6), "nav_cost", genie::tile_property_value{3.0f}));
  EXPECT_EQ(meta["tiles"]["house@0,1"]["properties"], ojson::parse(R"({"collision": "Full", "nav_cost": 3.0})"));
}

TEST(TilesetMeta, ClearingRemovesOnlyThatProperty) {
  auto def = sample();
  ojson meta = ojson::object();
  EXPECT_FALSE(tsm::set_tile_property(meta, tile(def, 5), "collision", std::nullopt)) << "nothing to clear";
  ASSERT_TRUE(tsm::set_tile_property(meta, tile(def, 6), "collision", std::nullopt));
  EXPECT_EQ(meta["tiles"]["house@0,1"]["properties"], ojson::object())
      << "an empty map is written so the generator's value is replaced";
  std::string error;
  ASSERT_TRUE(tsm::apply_meta(meta, def, error)) << error;
  EXPECT_TRUE(tile(def, 6).properties.empty());
}

TEST(TilesetMeta, FloatsAreWrittenWithoutBinaryNoise) {
  ojson meta = ojson::object();
  const auto def = sample();
  ASSERT_TRUE(tsm::set_tile_property(meta, tile(def, 1), "nav_cost", genie::tile_property_value{0.3f}));
  EXPECT_EQ(meta["tiles"]["grass"]["properties"]["nav_cost"].dump(), "0.3");
}

TEST(TilesetMeta, WeightsAreOverridesToo) {
  ojson meta = ojson::object();
  auto def = sample();
  ASSERT_TRUE(tsm::set_tile_weight(meta, tile(def, 1), 0.25f));
  EXPECT_EQ(meta["tiles"]["grass"]["weight"].dump(), "0.25");
  EXPECT_FALSE(tsm::set_tile_weight(meta, tile(def, 1), 1.0f)) << "1 is already the weight";
  std::string error;
  ASSERT_TRUE(tsm::apply_meta(meta, def, error)) << error;
  EXPECT_FLOAT_EQ(tile(def, 1).weight, 0.25f);
  ASSERT_TRUE(tsm::set_tile_weight(meta, tile(def, 1), 1.0f));
  ASSERT_TRUE(tsm::apply_meta(meta, def, error)) << error;
  EXPECT_FLOAT_EQ(tile(def, 1).weight, 1.0f) << "clearing writes the default so the preview resets";
}

// ── Group properties ────────────────────────────────────────────────────────

TEST(TilesetMeta, GroupPropertiesGoToTheMatchingTerrainOrStampEntry) {
  auto meta = ojson::parse(R"({"terrains": [{"name": "grass"}, {"name": "water"}], "stamps": [{"name": "house"}]})");
  const auto def = sample();
  ASSERT_TRUE(tsm::set_group_property(meta, def.groups[0], "footstep", text("grass")));
  EXPECT_EQ(meta["terrains"][0]["properties"], ojson::parse(R"({"footstep": "grass"})"));
  ASSERT_TRUE(tsm::set_group_property(meta, def.groups[2], "occluder", text("Full")));
  EXPECT_EQ(meta["stamps"][0]["properties"], ojson::parse(R"({"occluder": "Full"})"));
  EXPECT_FALSE(meta["terrains"][1].contains("properties"));
}

TEST(TilesetMeta, ClearingTheLastGroupPropertyDropsTheMap) {
  auto meta = ojson::parse(R"({"terrains": [{"name": "water", "properties": {"collision": "Full"}}]})");
  const auto def = sample();
  ASSERT_TRUE(tsm::set_group_property(meta, def.groups[1], "collision", std::nullopt));
  EXPECT_FALSE(meta["terrains"][0].contains("properties"));
  EXPECT_FALSE(tsm::set_group_property(meta, def.groups[1], "collision", std::nullopt));
}

TEST(TilesetMeta, AGroupMissingFromTheMetaCannotBeEdited) {
  auto meta = ojson::parse(R"({"terrains": [{"name": "grass"}]})");
  const auto def = sample();
  EXPECT_FALSE(tsm::set_group_property(meta, def.groups[1], "collision", text("None")));
}

// ── Preview and resolution ──────────────────────────────────────────────────

TEST(TilesetMeta, ApplyMetaGivesWhatARebakeWould) {
  auto def = sample();
  auto meta = ojson::parse(R"({
    "terrains": [{"name": "grass", "properties": {"footstep": "grass"}}, {"name": "water"}],
    "tiles": {"grass": {"properties": {"nav_cost": 2.0}}}})");
  std::string error;
  ASSERT_TRUE(tsm::apply_meta(meta, def, error)) << error;
  const auto grass = tsm::resolve_property(def, tile(def, 1), "footstep");
  ASSERT_TRUE(grass);
  EXPECT_EQ(std::get<std::string>(grass->value), "grass");
  EXPECT_EQ(grass->source, tsm::property_source::Group);
  EXPECT_FLOAT_EQ(std::get<float>(tsm::resolve_property(def, tile(def, 1), "nav_cost")->value), 2.0f);
  // Water's collision is no longer declared in the meta, so it is gone.
  EXPECT_EQ(std::get<std::string>(tsm::resolve_property(def, tile(def, 2), "collision")->value), "None");
}

TEST(TilesetMeta, ApplyMetaRejectsAnInvalidValueAndKeepsTheDefinition) {
  auto def = sample();
  const auto before = def;
  auto meta = ojson::parse(R"({"tiles": {"grass": {"properties": {"no_such_property": 1}}}})");
  std::string error;
  EXPECT_FALSE(tsm::apply_meta(meta, def, error));
  EXPECT_FALSE(error.empty());
  EXPECT_TRUE(def == before);
}

TEST(TilesetMeta, ResolvePropertyFollowsTileGroupMajorityThenDefault) {
  const auto def = sample();
  auto own = tsm::resolve_property(def, tile(def, 6), "collision");
  ASSERT_TRUE(own);
  EXPECT_EQ(own->source, tsm::property_source::Tile);
  auto group = tsm::resolve_property(def, tile(def, 2), "collision");
  ASSERT_TRUE(group);
  EXPECT_EQ(group->source, tsm::property_source::Group);
  // The transition has one water and three grass corners: grass wins, which
  // sets no collision.
  auto transition = tsm::resolve_property(def, tile(def, 4), "collision");
  ASSERT_TRUE(transition);
  EXPECT_EQ(transition->source, tsm::property_source::Default);
  EXPECT_EQ(std::get<std::string>(transition->value), "None");
  EXPECT_EQ(std::get<std::string>(tsm::resolve_property(def, tile(def, 1), "footstep")->value), "dirt");
  EXPECT_FALSE(tsm::resolve_property(def, tile(def, 1), "unknown"));
}

// ── Direct edits (definition sources) ───────────────────────────────────────

TEST(TilesetMeta, ApplyEditSetsAndClearsTileAndGroupValues) {
  auto def = sample();
  EXPECT_TRUE(tsm::apply_edit(def, {false, 1, "collision", text("Full")}));
  EXPECT_FALSE(tsm::apply_edit(def, {false, 1, "collision", text("Full")})) << "no change";
  EXPECT_EQ(std::get<std::string>(def.tiles[0].properties["collision"]), "Full");
  EXPECT_TRUE(tsm::apply_edit(def, {false, 1, "collision", std::nullopt}));
  EXPECT_TRUE(def.tiles[0].properties.empty());
  EXPECT_TRUE(tsm::apply_edit(def, {true, 1, "footstep", text("grass")}));
  EXPECT_EQ(std::get<std::string>(def.groups[0].properties["footstep"]), "grass");
}

TEST(TilesetMeta, ApplyEditSetsWeightsAndRejectsBadInput) {
  auto def = sample();
  EXPECT_TRUE(tsm::apply_edit(def, {false, 1, "weight", genie::tile_property_value{0.5f}}));
  EXPECT_FLOAT_EQ(def.tiles[0].weight, 0.5f);
  EXPECT_FALSE(tsm::apply_edit(def, {true, 1, "weight", genie::tile_property_value{0.5f}})) << "groups have no weight";
  EXPECT_FALSE(tsm::apply_edit(def, {false, 99, "collision", text("Full")})) << "unknown tile";
  EXPECT_FALSE(tsm::apply_edit(def, {false, 1, "nope", text("x")})) << "not in the schema";
  EXPECT_FALSE(tsm::apply_edit(def, {false, 1, "nav_cost", text("x")})) << "wrong type";
}
