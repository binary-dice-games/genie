// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/assets/tileset_asset.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/server/genie_registry.hpp"

#include <context/context.hpp>

#include <atomic>
#include <cmath>
#include <filesystem>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace wish = bdg::wish;

using genie::tile_coord;

namespace {

struct TilemapComponentTest : public ::testing::Test {
  void SetUp() override {
    genie::register_engine_classes();
  }

  std::shared_ptr<genie::tilemap_component> make() {
    return dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  }

  /// A tileset whose only content is its grid.
  std::shared_ptr<genie::tileset_asset> tileset(genie::tile_orientation o, genie::vec2 size, float hex_side = 0.0f) {
    auto ts = dynamic::instantiate<genie::tileset_asset>("genie"_key, "TilesetAsset"_key);
    genie::tileset_definition def;
    def.atlas = "a.atlas";
    def.grid.orientation = o;
    def.grid.tile_size = size;
    def.grid.hex_side = hex_side;
    ts->set_definition(def);
    return ts;
  }

  size_t chunk_count(const genie::tilemap_component& tm) {
    const auto* f = tm.findField<dynamic_ptr>("chunks"_key);
    return f && *f ? (*f)->size() : 0;
  }
};

} // namespace

TEST_F(TilemapComponentTest, EmptyMapReadsZero) {
  auto tm = make();
  EXPECT_EQ(tm->get_tile({0, 0}), 0);
  EXPECT_EQ(tm->get_tile({-100, 7}), 0);
  EXPECT_FALSE(tm->bounds().has_value());
  EXPECT_TRUE(tm->chunk_coords().empty());
}

TEST_F(TilemapComponentTest, SetTilesReturnsPreviousIds) {
  auto tm = make();
  auto prev = tm->set_tiles({{1, 2}, {3, 4}}, {5, 6});
  EXPECT_EQ(prev, (std::vector<int32_t>{0, 0}));
  EXPECT_EQ(tm->get_tile({1, 2}), 5);
  EXPECT_EQ(tm->get_tile({3, 4}), 6);
  prev = tm->set_tiles({{1, 2}}, {9});
  EXPECT_EQ(prev, (std::vector<int32_t>{5}));
  EXPECT_EQ(tm->get_tile({1, 2}), 9);
}

TEST_F(TilemapComponentTest, ChunksCreatedAndErased) {
  auto tm = make();
  tm->set_tiles({{0, 0}, {-1, -1}, {16, 0}, {-17, 40}}, {1, 2, 3, 4});
  EXPECT_EQ(chunk_count(*tm), 4u);
  EXPECT_EQ(tm->chunk_coords(),
      (std::vector<tile_coord>{{-2, 2}, {-1, -1}, {0, 0}, {1, 0}}));
  EXPECT_EQ(tm->get_tile({-1, -1}), 2);
  EXPECT_EQ(tm->get_tile({-17, 40}), 4);
  auto bounds = tm->bounds();
  ASSERT_TRUE(bounds.has_value());
  EXPECT_EQ(*bounds, (std::array<int32_t, 4>{-17, -1, 16, 40}));
  uint64_t rev = tm->revision();
  tm->set_tiles({{-1, -1}, {16, 0}}, {0, 0});
  EXPECT_GT(tm->revision(), rev);
  EXPECT_EQ(chunk_count(*tm), 2u);
  EXPECT_EQ(tm->get_tile({0, 0}), 1);
  EXPECT_EQ(tm->get_tile({-17, 40}), 4);
  EXPECT_EQ(tm->get_tile({-1, -1}), 0);
}

TEST_F(TilemapComponentTest, ChunkRevisionTracksChanges) {
  auto tm = make();
  tm->set_tiles({{0, 0}}, {1});
  uint64_t r0 = tm->chunk_revision({0, 0});
  EXPECT_GT(r0, 0u);
  tm->set_tiles({{0, 0}}, {1});  // no change
  EXPECT_EQ(tm->chunk_revision({0, 0}), r0);
  tm->set_tiles({{20, 0}}, {2});  // another chunk
  EXPECT_EQ(tm->chunk_revision({0, 0}), r0);
  tm->set_tiles({{3, 3}}, {7});
  EXPECT_GT(tm->chunk_revision({0, 0}), r0);
}

TEST_F(TilemapComponentTest, OutOfRangeCellsAreSkipped) {
  auto tm = make();
  auto prev = tm->set_tiles({{40000, 0}}, {1});
  EXPECT_EQ(prev, (std::vector<int32_t>{0}));
  EXPECT_EQ(tm->get_tile({40000, 0}), 0);
  EXPECT_TRUE(tm->chunk_coords().empty());
}

TEST_F(TilemapComponentTest, SaveLoadRoundTrip) {
  static std::atomic<uint32_t> next_id{1000};
  auto sync_sess = std::make_shared<wish::sync_context>(
      std::in_place, std::make_unique<wish::context>(bdg::bison::key_t{next_id.fetch_add(1)}));
  auto resource_dir = wish::context_wlock{*sync_sess}->resource_dir;

  auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto tm = make();
  tm->set_tileset("tilesets/terrain.tileset");
  tm->set_tiles({{0, 0}, {-5, 3}, {31, 31}}, {1, 2, 3});
  obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(tm)});
  lyr->add_object("ground"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  s->add_layer("world"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  s->save("tilemap.scene", resource_dir);

  auto loaded = genie::scene::load("tilemap.scene", resource_dir);
  ASSERT_NE(loaded, nullptr);
  auto* layers = loaded->findField<dynamic_ptr>("layers"_key);
  ASSERT_TRUE(layers && *layers);
  auto* world = dynamic_cast<genie::layer*>((*layers)->findField<dynamic_ptr>("world"_key)->get());
  ASSERT_NE(world, nullptr);
  auto* ground = dynamic_cast<genie::object*>(world->findField<dynamic_ptr>("objects"_key)->get()
                                                   ->findField<dynamic_ptr>("ground"_key)->get());
  ASSERT_NE(ground, nullptr);
  auto* loaded_tm = dynamic_cast<genie::tilemap_component*>(ground->find_component("TilemapComponent"_key));
  ASSERT_NE(loaded_tm, nullptr);
  EXPECT_EQ(loaded_tm->tileset_path(), "tilesets/terrain.tileset");
  EXPECT_EQ(loaded_tm->get_tile({0, 0}), 1);
  EXPECT_EQ(loaded_tm->get_tile({-5, 3}), 2);
  EXPECT_EQ(loaded_tm->get_tile({31, 31}), 3);
}

TEST_F(TilemapComponentTest, MalformedChunkIsRepaired) {
  auto tm = make();
  auto chunks = dynamic_ptr{bdg::bison::key_t{0U}, {}};
  (*chunks)[0] = std::vector<int32_t>{0, 0, 5};     // too short: padded
  (*chunks)[1] = std::string{"garbage"};           // dropped
  (*chunks)[2] = std::vector<int32_t>{0, 0, 9};     // duplicate coordinate: dropped
  std::vector<int32_t> long_chunk(300, 1);
  long_chunk[0] = 1;
  long_chunk[1] = 0;
  (*chunks)[3] = long_chunk;                       // too long: truncated
  (*tm)["chunks"_key] = chunks;
  tm->invalidate();
  EXPECT_EQ(chunk_count(*tm), 2u);
  EXPECT_EQ(tm->get_tile({0, 0}), 5);
  EXPECT_EQ(tm->get_tile({1, 0}), 0);
  EXPECT_EQ(tm->get_tile({16, 0}), 1);
  EXPECT_EQ(tm->get_tile({31, 15}), 1);
}

TEST_F(TilemapComponentTest, RawFieldWriteIsPickedUp) {
  auto tm = make();
  tm->set_tiles({{0, 0}}, {1});
  // A prefab revert replaces the field with a new array object.
  auto chunks = dynamic_ptr{bdg::bison::key_t{0U}, {}};
  std::vector<int32_t> values(2 + 256, 0);
  values[2 + 1] = 42;
  (*chunks)[0] = values;
  (*tm)["chunks"_key] = chunks;
  EXPECT_EQ(tm->get_tile({1, 0}), 42);
  EXPECT_EQ(tm->get_tile({0, 0}), 0);
}

TEST_F(TilemapComponentTest, WorldToCellUnderRotatedScaledParent) {
  struct grid_case {
    genie::tile_orientation o;
    genie::vec2 size;
    float hex_side;
  };
  for (const auto& gc : {grid_case{genie::tile_orientation::Orthogonal, {32, 32}, 0},
           grid_case{genie::tile_orientation::Isometric, {64, 32}, 0},
           grid_case{genie::tile_orientation::Hexagonal, {32, 28}, 14}}) {
    auto ts = tileset(gc.o, gc.size, gc.hex_side);
    auto parent = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
    auto parent_pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    parent_pose->set_position(100.0f, -50.0f);
    parent_pose->set_rotation(0.7f);
    parent_pose->set_scale(2.0f, 1.5f);
    parent->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(parent_pose)});
    auto child = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    pose->set_position(10.0f, 20.0f);
    child->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    auto tm = make();
    child->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(tm)});
    parent->add_child("child"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(child)});
    genie::link_parents(*parent);
    for (tile_coord c : {tile_coord{0, 0}, tile_coord{3, -2}, tile_coord{-7, 5}}) {
      genie::vec2 w = tm->cell_to_world(ts.get(), c);
      EXPECT_EQ(tm->world_to_cell(ts.get(), w), c) << static_cast<int>(gc.o);
    }
  }
}

TEST_F(TilemapComponentTest, CellSizeDefaultsToTilesetTileSize) {
  auto tm = make();
  auto ts = tileset(genie::tile_orientation::Orthogonal, {16, 24});
  EXPECT_EQ(tm->cell_size(ts.get()).x, 16.0f);
  EXPECT_EQ(tm->cell_size(ts.get()).y, 24.0f);
  (*tm)["cell_size"_key] = std::vector<float>{64.0f, 64.0f};
  EXPECT_EQ(tm->cell_size(ts.get()).x, 64.0f);
  EXPECT_EQ(tm->grid(ts.get()).cell_size().y, 64.0f);
}

TEST_F(TilemapComponentTest, CloneCopiesTilesNotDerivedState) {
  auto tm = make();
  tm->set_tiles({{2, 2}}, {8});
  auto clone = std::dynamic_pointer_cast<genie::tilemap_component>(tm->clone_ptr());
  ASSERT_NE(clone, nullptr);
  EXPECT_EQ(clone->get_tile({2, 2}), 8);
  clone->set_tiles({{2, 2}}, {9});
  EXPECT_EQ(tm->get_tile({2, 2}), 8);
  EXPECT_EQ(clone->get_tile({2, 2}), 9);
}

TEST_F(TilemapComponentTest, BisonMethods) {
  auto tm = make();
  dynamic p;
  p["cells"_key] = std::vector<int32_t>{1, 1, 2, 1};
  p["ids"_key] = std::vector<int32_t>{3, 4};
  auto r = tm->call("set_tiles"_key, p);
  EXPECT_EQ(r.get_as<std::vector<int32_t>>("previous"_key, {}), (std::vector<int32_t>{0, 0}));
  dynamic q;
  q["x"_key] = int32_t{2};
  q["y"_key] = int32_t{1};
  EXPECT_EQ(tm->call("get_tile"_key, q).get_as<int32_t>("tile"_key, -1), 4);
  auto b = tm->call("bounds"_key, dynamic{});
  EXPECT_EQ(b.get_as<std::vector<int32_t>>("bounds"_key, {}), (std::vector<int32_t>{1, 1, 2, 1}));
}

// ── Shadows (spec/33_2d_shadows/DESIGN.md section 5.3) ───────────────────────

TEST_F(TilemapComponentTest, ShadowFieldsDefaultToReceivingFloor) {
  auto tm = make();
  EXPECT_FALSE(tm->casts_shadows());
  EXPECT_TRUE(tm->receives_shadows());
  EXPECT_TRUE(tm->shadow_surface_flat());
  EXPECT_FLOAT_EQ(tm->shadow_height_override(), 0.0f);
}

TEST_F(TilemapComponentTest, ShadowFieldsReadBackAndSurviveClone) {
  auto tm = make();
  (*tm)["cast_shadows"_key] = true;
  (*tm)["receive_shadows"_key] = false;
  (*tm)["shadow_surface"_key] = bdg::bison::key_t{"Upright"};
  (*tm)["shadow_height"_key] = 24.0f;
  EXPECT_TRUE(tm->casts_shadows());
  EXPECT_FALSE(tm->receives_shadows());
  EXPECT_FALSE(tm->shadow_surface_flat());
  EXPECT_FLOAT_EQ(tm->shadow_height_override(), 24.0f);
  auto copy = std::dynamic_pointer_cast<genie::tilemap_component>(tm->clone_ptr());
  ASSERT_NE(copy, nullptr);
  EXPECT_TRUE(copy->casts_shadows());
  EXPECT_FALSE(copy->shadow_surface_flat());
  EXPECT_FLOAT_EQ(copy->shadow_height_override(), 24.0f);
}
