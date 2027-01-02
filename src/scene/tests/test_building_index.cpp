// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/assets/tileset_asset.hpp"
#include "src/logging/genie_log.hpp"
#include "src/scene/building_index.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/server/genie_registry.hpp"

#include <algorithm>
#include <set>

using namespace bdg::bison;

namespace genie = bdg::genie;

using genie::face_ref;
using genie::tile_coord;
using genie::tile_face;

namespace {

constexpr int32_t kHouse = 100;     ///< 1x1x1
constexpr int32_t kFactory = 200;   ///< 3x2x2, "#.#" over "###", a second variant at 201
constexpr int32_t kWall = 1;

genie::tileset_definition town() {
  genie::tileset_definition def;
  def.atlas = "a.atlas";
  genie::tile_def wall;
  wall.id = kWall;
  wall.image = "wall";
  def.tiles.push_back(wall);
  const auto add = [&](int32_t id, const char* name, std::array<int32_t, 3> box, std::vector<int32_t> tiles,
                       std::vector<std::string> solid) {
    genie::tile_group g;
    g.id = id;
    g.name = name;
    g.kind = genie::tile_group_kind::Building;
    g.box = box;
    g.solid = std::move(solid);
    for (int32_t t : tiles) {
      genie::tile_def tile;
      tile.id = t;
      tile.group = id;
      def.tiles.push_back(tile);
      g.variants.push_back({t});
    }
    def.groups.push_back(g);
  };
  add(1, "house", {1, 1, 1}, {kHouse}, {});
  add(2, "factory", {3, 2, 2}, {kFactory, kFactory + 1}, {"#.#", "###"});
  def.next_group_id = def.next_tile_id = 10000;
  return def;
}

struct BuildingIndex : public ::testing::Test {
  std::shared_ptr<genie::tileset_asset> ts;
  std::shared_ptr<genie::tilemap_component> map;

  void SetUp() override {
    genie::register_engine_classes();
    map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
    ts = dynamic::instantiate<genie::tileset_asset>("genie"_key, "TilesetAsset"_key);
    ts->set_definition(town());
    (*ts)["state"_key] = "loaded"_key;
    map->use_assets(ts, nullptr);
  }

  /// "x,y,level" of every cell an index lookup finds within [-4, 24)^2 x [-3, 5).
  std::set<std::string> covered() const {
    std::set<std::string> out;
    for (int32_t z = -3; z < 5; ++z)
      for (int32_t y = -4; y < 24; ++y)
        for (int32_t x = -4; x < 24; ++x)
          if (map->buildings().at({x, y}, z))
            out.insert(std::to_string(x) + "," + std::to_string(y) + "," + std::to_string(z));
    return out;
  }

  dynamic at(int32_t x, int32_t y, int32_t level, const char* name = "", const char* facing = "South") const {
    dynamic p;
    p["x"_key] = x;
    p["y"_key] = y;
    p["level"_key] = level;
    p["name"_key] = std::string{name};
    p["facing"_key] = std::string{facing};
    return p;
  }

  bool place(int32_t x, int32_t y, int32_t level, const char* name, const char* facing = "South") {
    const dynamic p = at(x, y, level, name, facing);
    const bool free = map->call("can_place_building"_key, p).get_as<bool>("free"_key, false);
    const bool placed = map->call("place_building"_key, p).get_as<bool>("placed"_key, false);
    EXPECT_EQ(free, placed);
    return placed;
  }
};

} // namespace

TEST_F(BuildingIndex, EveryFacingCoversItsCells) {
  // The anchor is the north-west cell of those covered, across a chunk edge
  // and below level 0 too.
  for (const tile_coord anchor : {tile_coord{0, 0}, tile_coord{15, 14}, tile_coord{-2, -1}})
    for (const int32_t level : {0, -2})
      for (int turns = 0; turns < 4; ++turns) {
        const auto b = genie::make_building(*genie::find_building(*ts, "factory"), anchor, level, turns);
        map->set_tiles({anchor}, {kFactory}, std::nullopt, b.face());
        const int32_t w = turns & 1 ? 2 : 3, d = turns & 1 ? 3 : 2;
        std::set<std::string> expected;
        for (int32_t z = 0; z < 2; ++z)
          for (int32_t y = 0; y < d; ++y)
            for (int32_t x = 0; x < w; ++x)
              expected.insert(std::to_string(anchor.x + x) + "," + std::to_string(anchor.y + y) + "," +
                  std::to_string(level + z));
        EXPECT_EQ(covered(), expected) << turns;
        const auto box = map->bounds(std::nullopt, b.face());
        ASSERT_TRUE(box);
        EXPECT_EQ(*box, (std::array<int32_t, 4>{anchor.x, anchor.y, anchor.x + w - 1, anchor.y + d - 1}));
        map->set_tiles({anchor}, {0}, std::nullopt, b.face());
        EXPECT_TRUE(map->buildings().empty());
      }
}

TEST_F(BuildingIndex, TurningCarriesTheSolidPattern) {
  // "#.#" over "###": the open cell is in the middle of the back wall.
  const genie::tile_group& g = *genie::find_building(*ts, "factory");
  const auto open = [&](int turns) {
    std::vector<std::pair<int32_t, int32_t>> out;
    const auto b = genie::make_building(g, {0, 0}, 0, turns);
    for (int32_t y = 0; y < b.size[1]; ++y)
      for (int32_t x = 0; x < b.size[0]; ++x) {
        if (!b.solid_at({x, y}, 0))
          out.emplace_back(x, y);
        EXPECT_TRUE(b.solid_at({x, y}, 1)); // only the lowest level has holes
      }
    return out;
  };
  using cells = std::vector<std::pair<int32_t, int32_t>>;
  EXPECT_EQ(open(0), (cells{{1, 0}})); // front south: the back is north
  EXPECT_EQ(open(1), (cells{{1, 1}})); // front west: east
  EXPECT_EQ(open(2), (cells{{1, 1}})); // front north: south
  EXPECT_EQ(open(3), (cells{{0, 1}})); // front east: west
  EXPECT_EQ(genie::building_front(0), genie::facing::south);
  EXPECT_EQ(genie::building_front(1), genie::facing::west);
  EXPECT_EQ(genie::building_front(2), genie::facing::north);
  EXPECT_EQ(genie::building_front(3), genie::facing::east);
}

TEST_F(BuildingIndex, PlacingClearsItsBoxAndRefusesAnotherBuilding) {
  const auto count = [&](face_ref at) {
    int32_t n = 0;
    map->for_each_chunk([&](tile_coord, const int32_t* ids) {
      n += static_cast<int32_t>(std::count_if(ids, ids + genie::kTileChunkCells, [](int32_t id) { return id != 0; }));
    }, std::nullopt, at);
    return n;
  };
  // A 4x3 field of blocks with walls, floors under, between and on top.
  std::vector<tile_coord> field;
  for (int32_t y = 0; y < 3; ++y)
    for (int32_t x = 0; x < 4; ++x)
      field.push_back({x, y});
  const std::vector<int32_t> walls(field.size(), kWall);
  for (int32_t z = 0; z < 3; ++z)
    map->set_tiles(field, walls, std::nullopt, {tile_face::floor, z});
  for (int32_t z = 0; z < 2; ++z) {
    map->set_blocks(field, z, {*genie::parse_block_shape("cube"), 0, false, genie::block_collision::standard, 1});
    map->set_tiles(field, walls, std::nullopt, {tile_face::south, z});
  }
  EXPECT_TRUE(place(0, 0, 0, "factory"));
  EXPECT_EQ(count({tile_face::floor, 0}), 12); // the floor it stands on
  EXPECT_EQ(count({tile_face::floor, 1}), 6);
  EXPECT_EQ(count({tile_face::floor, 2}), 12); // and the one on top
  for (int32_t z = 0; z < 2; ++z) {
    EXPECT_EQ(count({tile_face::block, z}), 6);
    EXPECT_EQ(count({tile_face::south, z}), 6);
  }

  const uint64_t before = map->revision();
  EXPECT_FALSE(place(2, 1, 1, "house")); // covered by the factory's second level
  EXPECT_EQ(map->revision(), before);
  EXPECT_TRUE(place(2, 1, 2, "house")); // on its roof
  EXPECT_TRUE(place(3, 0, 0, "house"));
  EXPECT_EQ(map->buildings().all().size(), 3u);
}

TEST_F(BuildingIndex, ScriptsReadAndRemoveFromAnyCell) {
  ASSERT_TRUE(place(5, 5, 1, "factory", "east"));
  const dynamic b = map->call("get_building"_key, at(6, 7, 2));
  EXPECT_EQ(b.get_as<std::string>("name"_key, ""), "factory");
  EXPECT_EQ(b.get_as<std::string>("facing"_key, ""), "East");
  EXPECT_EQ(b.get_as<int32_t>("x"_key, 0), 5);
  EXPECT_EQ(b.get_as<int32_t>("y"_key, 0), 5);
  EXPECT_EQ(b.get_as<int32_t>("level"_key, 0), 1);
  EXPECT_EQ(b.get_as<std::vector<int32_t>>("size"_key, {}), (std::vector<int32_t>{2, 3, 2}));
  EXPECT_GE(b.get_as<int32_t>("variant"_key, -1), 0);
  EXPECT_EQ(map->call("get_building"_key, at(7, 7, 2)).findField("name"_key), nullptr);
  EXPECT_EQ(map->call("building_cells"_key, dynamic{}).get_as<std::vector<int32_t>>("cells"_key, {}),
      (std::vector<int32_t>{5, 5, 1}));

  EXPECT_FALSE(map->call("remove_building"_key, at(7, 7, 2)).get_as<bool>("removed"_key, true));
  EXPECT_TRUE(map->call("remove_building"_key, at(6, 7, 2)).get_as<bool>("removed"_key, false));
  EXPECT_TRUE(map->buildings().empty());

  dynamic second = at(0, 0, 0, "factory");
  second["variant"_key] = int32_t{1};
  map->call("place_building"_key, second);
  EXPECT_EQ(map->get_tile({0, 0}, std::nullopt, {tile_face::building_south, 0}), kFactory + 1);

  EXPECT_THROW(map->call("place_building"_key, at(9, 9, 0, "castle")), std::runtime_error);
  EXPECT_THROW(map->call("place_building"_key, at(9, 9, 0, "house", "up")), std::runtime_error);
  auto fine = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  (*fine)["cell_divisions"_key] = int32_t{2};
  fine->use_assets(ts, nullptr);
  EXPECT_THROW(fine->call("place_building"_key, at(0, 0, 0, "house")), std::runtime_error);
}

TEST_F(BuildingIndex, OfTwoThatOverlapTheFirstCounts) {
  map->set_tiles({{1, 1}}, {kHouse}, std::nullopt, {tile_face::building_south, 0});
  map->set_tiles({{0, 0}}, {kFactory}, std::nullopt, {tile_face::building_south, 0});
  const auto warnings = [] {
    return genie::log_snapshot({genie::log_level::warning, genie::kLogScene, "overlap"}).size();
  };
  const size_t warned = warnings();
  ASSERT_EQ(map->buildings().all().size(), 1u);
  EXPECT_EQ(map->buildings().at({1, 1}, 0)->tile, kFactory);
  EXPECT_EQ(warnings(), warned + 1); // once, not per lookup

  // A box that grows in the tileset overlaps its neighbour.
  map->set_tiles({{1, 1}, {3, 0}}, {0, kHouse}, std::nullopt, {tile_face::building_south, 0});
  EXPECT_EQ(map->buildings().all().size(), 2u);
  auto def = town();
  def.groups[1].box = {4, 2, 2};
  def.groups[1].solid.clear();
  ts->set_definition(def);
  EXPECT_EQ(map->buildings().all().size(), 1u);
}

TEST_F(BuildingIndex, PagesClonesAndUndoKeepTheirOwn) {
  ASSERT_TRUE(place(0, 0, 0, "factory"));
  map->add_page("winter");
  dynamic p = at(8, 8, 0, "house", "West");
  p["page"_key] = std::string{"winter"};
  EXPECT_TRUE(map->call("place_building"_key, p).get_as<bool>("placed"_key, false));
  EXPECT_EQ(map->buildings().all().size(), 1u);
  EXPECT_EQ(map->buildings(nullptr, "winter").all()[0].at, (tile_coord{8, 8}));

  auto copy = std::static_pointer_cast<genie::tilemap_component>(std::shared_ptr<dynamic>(map->clone_ptr()));
  copy->use_assets(ts, nullptr);
  copy->call("remove_building"_key, at(0, 0, 0));
  EXPECT_TRUE(copy->buildings().empty());
  EXPECT_EQ(map->buildings().all().size(), 1u);

  // The face is written back by name, as an undo step does.
  dynamic w;
  w["cells"_key] = std::vector<int32_t>{0, 0};
  w["ids"_key] = std::vector<int32_t>{0};
  w["face"_key] = std::string{"building_south"};
  const dynamic r = map->call("set_tiles"_key, w);
  EXPECT_TRUE(map->buildings().empty());
  w["ids"_key] = r.get_as<std::vector<int32_t>>("previous"_key, {});
  map->call("set_tiles"_key, w);
  EXPECT_EQ(map->buildings().all().size(), 1u);
}

TEST_F(BuildingIndex, TheSurfacesListBuildingsOnlyAsFilled) {
  ASSERT_TRUE(place(0, 0, 0, "house", "North"));
  EXPECT_TRUE(map->faces().empty());
  EXPECT_TRUE(map->block_levels().empty());
  EXPECT_EQ(map->filled(), (std::vector<face_ref>{{tile_face::building_north, 0}}));
  EXPECT_TRUE(map->has_structure());
  EXPECT_FALSE(genie::parse_tile_face("building_north")); // no tile surface
}
