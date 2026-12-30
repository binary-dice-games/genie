// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/scene/floor_agent_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/tile_sprite_component.hpp"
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
  std::shared_ptr<genie::tileset_asset> tileset(genie::vec2 size) {
    auto ts = dynamic::instantiate<genie::tileset_asset>("genie"_key, "TilesetAsset"_key);
    genie::tileset_definition def;
    def.atlas = "a.atlas";
    def.grid.tile_size = size;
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
  (*tm)["ambient_occlusion"_key] = true;
  (*tm)["ao_strength"_key] = 0.75f;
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
  EXPECT_TRUE(loaded_tm->ambient_occlusion());
  EXPECT_FLOAT_EQ(loaded_tm->ao_strength(), 0.75f);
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

TEST_F(TilemapComponentTest, TilesetFieldWriteDropsTheResolvedTileset) {
  const auto sync_sess = std::make_shared<wish::sync_context>(
      std::in_place, std::make_unique<wish::context>(bdg::bison::key_t{9001}));
  auto manager = genie::asset_manager::instantiate(std::filesystem::temp_directory_path(), sync_sess);
  auto tm = make();
  tm->set_tileset("a.tileset");
  auto first = tileset({16, 16});
  tm->use_assets(first, nullptr);
  EXPECT_EQ(tm->resolved_tileset(*manager), first.get());
  // As a script writes `map.tileset = ...`.
  (*tm)["tileset"_key] = std::string{"b.tileset"};
  EXPECT_NE(tm->resolved_tileset(*manager), first.get());
}

TEST_F(TilemapComponentTest, WorldToCellUnderRotatedScaledParent) {
  for (const genie::vec2 size : {genie::vec2{32, 32}, genie::vec2{64, 24}}) {
    auto ts = tileset(size);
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
      EXPECT_EQ(tm->world_to_cell(ts.get(), w), c) << size.x;
    }
  }
}

TEST_F(TilemapComponentTest, CellSizeDefaultsToTilesetTileSize) {
  auto tm = make();
  auto ts = tileset({16, 24});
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

TEST_F(TilemapComponentTest, BisonMethodsPlaceAndEraseBlockStamps) {
  // A 1 x 1 x 1 block stamp (spec/62_glb_import/DESIGN.md section 5).
  genie::tileset_definition def;
  def.atlas = "a.atlas";
  genie::tile_group crate;
  crate.id = 1;
  crate.name = "crate";
  crate.kind = genie::tile_group_kind::Stamp;
  crate.size = {2, 2};
  crate.block_depth = 1;
  crate.variants = {{1, 0, 2, 3}};
  def.groups.push_back(crate);
  for (int32_t id : {1, 2, 3}) {
    genie::tile_def t;
    t.id = id;
    t.image = "p";
    t.group = 1;
    t.stamp_cell = {id == 3 ? 1 : 0, id == 1 ? 0 : 1};
    def.tiles.push_back(t);
  }
  def.next_group_id = 2;
  def.next_tile_id = 4;
  auto ts = dynamic::instantiate<genie::tileset_asset>("genie"_key, "TilesetAsset"_key);
  ts->set_definition(def);
  (*ts)["state"_key] = "loaded"_key;
  auto tm = make();
  (*tm)["cell_divisions"_key] = int32_t{1};
  tm->use_assets(ts, nullptr);

  dynamic p;
  p["x"_key] = int32_t{2};
  p["y"_key] = int32_t{3};
  p["group"_key] = int32_t{1};
  p["level"_key] = int32_t{1};
  EXPECT_EQ(tm->call("place_stamp"_key, p).get_as<std::vector<int32_t>>("ids"_key, {}).size(), 3u);
  EXPECT_EQ(tm->get_tile({2, 3}, std::nullopt, {genie::tile_face::east, 1}), 3);

  dynamic e;
  e["cells"_key] = std::vector<int32_t>{2, 3};
  e["face"_key] = std::string{"south"};
  e["level"_key] = int32_t{1};
  EXPECT_EQ(tm->call("erase"_key, e).get_as<std::vector<int32_t>>("ids"_key, {}).size(), 3u);
  EXPECT_EQ(tm->get_tile({2, 3}, std::nullopt, {genie::tile_face::floor, 2}), 0);

  auto fine = make();
  (*fine)["cell_divisions"_key] = int32_t{2};
  fine->use_assets(ts, nullptr);
  EXPECT_THROW(fine->call("place_stamp"_key, p), std::runtime_error);
}

// ── Shadows (spec/33_2d_shadows/DESIGN.md section 5.3) ───────────────────────

TEST_F(TilemapComponentTest, ShadowFieldsDefaultToReceivingFloor) {
  auto tm = make();
  EXPECT_FALSE(tm->casts_shadows());
  EXPECT_TRUE(tm->receives_shadows());
  EXPECT_TRUE(tm->flat_on_ground());
  EXPECT_FLOAT_EQ(tm->shadow_height_override(), 0.0f);
}

TEST_F(TilemapComponentTest, ShadowFieldsReadBackAndSurviveClone) {
  auto tm = dynamic::instantiate<genie::tile_sprite_component>("genie"_key, "TileSpriteComponent"_key);
  (*tm)["cast_shadows"_key] = true;
  (*tm)["receive_shadows"_key] = false;
  (*tm)["shadow_height"_key] = 24.0f;
  EXPECT_TRUE(tm->casts_shadows());
  EXPECT_FALSE(tm->receives_shadows());
  EXPECT_FALSE(tm->flat_on_ground());
  EXPECT_FLOAT_EQ(tm->shadow_height_override(), 24.0f);
  auto copy = std::dynamic_pointer_cast<genie::tilemap_component>(tm->clone_ptr());
  ASSERT_NE(copy, nullptr);
  EXPECT_TRUE(copy->casts_shadows());
  EXPECT_FALSE(copy->flat_on_ground());
  EXPECT_FLOAT_EQ(copy->shadow_height_override(), 24.0f);
}

// ── Pages (spec/45_animated_tilemap) ─────────────────────────────────────────

TEST_F(TilemapComponentTest, AmbientOcclusionIsOffByDefaultAndItsSettingsAreClamped) {
  auto tm = make();
  EXPECT_FALSE(tm->ambient_occlusion());
  EXPECT_FLOAT_EQ(tm->ao_strength(), 0.5f);
  EXPECT_FLOAT_EQ(tm->ao_radius(), 0.35f);
  (*tm)["ao_strength"_key] = 3.0f;
  (*tm)["ao_radius"_key] = 3.0f;
  EXPECT_FLOAT_EQ(tm->ao_strength(), 1.0f);
  EXPECT_FLOAT_EQ(tm->ao_radius(), 0.5f);
  (*tm)["ao_strength"_key] = -1.0f;
  (*tm)["ao_radius"_key] = 0.0f;
  EXPECT_FLOAT_EQ(tm->ao_strength(), 0.0f);
  EXPECT_FLOAT_EQ(tm->ao_radius(), 0.05f);
}

TEST_F(TilemapComponentTest, PagesHoldSeparateTiles) {
  auto tm = make();
  tm->set_tiles({{0, 0}}, {1});
  tm->add_page("walk");
  tm->set_tiles({{0, 0}}, {2}, "walk");
  EXPECT_EQ(tm->get_tile({0, 0}), 1);
  EXPECT_EQ(tm->get_tile({0, 0}, "walk"), 2);

  tm->set_page("walk");
  EXPECT_EQ(tm->get_tile({0, 0}), 2);
  EXPECT_EQ(tm->get_tile({0, 0}, ""), 1);
  EXPECT_EQ(tm->page_names(), (std::vector<std::string>{"walk"}));
}

TEST_F(TilemapComponentTest, PageSwitchChangesRevisions) {
  auto tm = make();
  tm->set_tiles({{0, 0}}, {1});
  tm->add_page("walk");
  tm->set_tiles({{0, 0}}, {1}, "walk");
  const uint64_t before = tm->revision();
  const uint64_t chunk = tm->chunk_revision({0, 0});
  tm->set_page("walk");
  EXPECT_GT(tm->revision(), before);
  EXPECT_NE(tm->chunk_revision({0, 0}), chunk);
  // Writing a page that is not shown leaves the map's revision alone.
  const uint64_t shown = tm->revision();
  tm->set_tiles({{1, 0}}, {1}, "");
  EXPECT_EQ(tm->revision(), shown);
}

TEST_F(TilemapComponentTest, PageManagement) {
  auto tm = make();
  tm->add_page("a");
  tm->set_tiles({{0, 0}}, {7}, "a");
  tm->duplicate_page("a", "b");
  tm->add_page("first", 0);
  EXPECT_EQ(tm->page_names(), (std::vector<std::string>{"first", "a", "b"}));
  EXPECT_EQ(tm->get_tile({0, 0}, "b"), 7);
  tm->set_tiles({{0, 0}}, {8}, "b");
  EXPECT_EQ(tm->get_tile({0, 0}, "a"), 7);  // a deep copy

  tm->set_page("a");
  tm->rename_page("a", "idle");
  EXPECT_EQ(tm->page(), "idle");
  EXPECT_EQ(tm->get_tile({0, 0}), 7);

  EXPECT_THROW(tm->add_page(""), std::runtime_error);
  EXPECT_THROW(tm->add_page("b"), std::runtime_error);
  EXPECT_THROW(tm->rename_page("b", "idle"), std::runtime_error);
  EXPECT_THROW(tm->remove_page(""), std::runtime_error);
  EXPECT_THROW(tm->duplicate_page("nope", "c"), std::runtime_error);

  tm->remove_page("idle");
  EXPECT_EQ(tm->page(), "");
  EXPECT_FALSE(tm->has_page("idle"));
}

TEST_F(TilemapComponentTest, UnknownPageIsEmptyAndIgnoresWrites) {
  auto tm = make();
  tm->set_tiles({{0, 0}}, {1});
  tm->set_page("nope");
  EXPECT_EQ(tm->get_tile({0, 0}), 0);
  EXPECT_TRUE(tm->chunk_coords().empty());
  tm->set_tiles({{0, 0}}, {5});
  tm->set_page("");
  EXPECT_EQ(tm->get_tile({0, 0}), 1);
}

TEST_F(TilemapComponentTest, ClonedPagesAreIndependent) {
  auto tm = make();
  tm->add_page("walk");
  tm->set_tiles({{0, 0}}, {3}, "walk");
  tm->set_page("walk");
  auto copy_ptr = tm->clone_ptr();
  auto copy = std::static_pointer_cast<genie::tilemap_component>(
      std::shared_ptr<dynamic>(copy_ptr));
  EXPECT_EQ(copy->get_tile({0, 0}), 3);
  copy->set_tiles({{0, 0}}, {4});
  EXPECT_EQ(tm->get_tile({0, 0}), 3);
}

// ── Mirroring ────────────────────────────────────────────────────────────────

TEST_F(TilemapComponentTest, FlipMirrorsAroundThePivot) {
  auto tm = make();
  (*tm)["cell_size"_key] = std::vector<float>{10.0f, 10.0f};
  tm->set_tiles({{0, 0}, {1, 0}, {0, 2}}, {1, 1, 1});
  tm->center_flip_pivot(nullptr);
  EXPECT_FLOAT_EQ(tm->flip_pivot().x, 1.0f);
  EXPECT_FLOAT_EQ(tm->flip_pivot().y, 1.5f);

  (*tm)["flip_x"_key] = true;
  EXPECT_FLOAT_EQ(tm->cell_to_world(nullptr, {0, 0}).x, 15.0f);
  EXPECT_FLOAT_EQ(tm->cell_to_world(nullptr, {0, 0}).y, 5.0f);
  EXPECT_EQ(tm->world_to_cell(nullptr, {15.0f, 5.0f}), (tile_coord{0, 0}));

  (*tm)["flip_y"_key] = true;
  EXPECT_FLOAT_EQ(tm->cell_to_world(nullptr, {0, 0}).y, 25.0f);
}

TEST_F(TilemapComponentTest, CenterFlipPivotCoversEveryPage) {
  auto tm = make();
  (*tm)["cell_size"_key] = std::vector<float>{10.0f, 10.0f};
  tm->set_tiles({{0, 0}}, {1});
  tm->add_page("wide");
  tm->set_tiles({{3, 0}}, {1}, "wide");
  tm->center_flip_pivot(nullptr);
  EXPECT_FLOAT_EQ(tm->flip_pivot().x, 2.0f);
}

TEST_F(TilemapComponentTest, PagesAndMirrorSurviveSaveAndLoad) {
  const auto dir = std::filesystem::temp_directory_path() / "genie_tilemap_pages";
  std::filesystem::create_directories(dir);
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = genie::object::create("Map");
  auto tm = make();
  obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(tm)});
  lyr->add_object("Map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  tm->set_tiles({{0, 0}}, {1});
  tm->add_page("walk");
  tm->set_tiles({{2, 0}}, {5}, "walk");
  tm->set_page("walk");
  (*tm)["flip_x"_key] = true;
  sc->save("pages.scene", dir);

  auto loaded = genie::scene::load("pages.scene", dir);
  ASSERT_NE(loaded, nullptr);
  int found = 0;
  loaded->for_each_component<genie::tilemap_component>(
      "TilemapComponent"_key, [&](genie::layer&, genie::object&, genie::tilemap_component& back) {
        ++found;
        EXPECT_EQ(back.page(), "walk");
        EXPECT_TRUE(back.flip_x());
        EXPECT_EQ(back.page_names(), (std::vector<std::string>{"walk"}));
        EXPECT_EQ(back.get_tile({2, 0}), 5);
        EXPECT_EQ(back.get_tile({0, 0}, ""), 1);
      });
  EXPECT_EQ(found, 1);
  std::filesystem::remove_all(dir);
}

// -- Faces (spec/57_one_tilemap_model/DESIGN.md section 3) ------------------

TEST_F(TilemapComponentTest, EntriesAreLongAndShortOnesReadAsFloorsOfLevelZero) {
  auto tm = make();
  tm->set_tiles({{1, 0}}, {5});
  const auto* chunks = tm->findField<dynamic_ptr>("chunks"_key);
  ASSERT_TRUE(chunks && *chunks);
  const auto& entry = (**chunks)[size_t{0}].as<std::vector<int32_t>>();
  ASSERT_EQ(entry.size(), 4u + 256u);
  EXPECT_EQ(entry[2], 0); // floor
  EXPECT_EQ(entry[3], 0); // level 0
  EXPECT_EQ(entry[5], 5);
  EXPECT_FALSE(tm->has_structure());

  // An entry of an older file: [cx, cy, 256 ids].
  auto old = make();
  auto list = dynamic_ptr{bdg::bison::key_t{0U}, {}};
  std::vector<int32_t> legacy(2u + 256u, 0);
  legacy[0] = 1;
  legacy[2 + 3] = 7;
  (*list)[0] = legacy;
  (*old)["chunks"_key] = list;
  old->invalidate();
  EXPECT_EQ(old->get_tile({16 + 3, 0}), 7);
  EXPECT_FALSE(old->has_structure());
}

TEST_F(TilemapComponentTest, WallsRampsAndLevelsNeedAMapOfTheSceneCell) {
  auto tm = make();
  const genie::face_ref wall{genie::tile_face::south, 0};
  EXPECT_TRUE(tm->takes_structure());

  // A subdivided map holds floors of level 0 only.
  (*tm)["cell_divisions"_key] = 2;
  EXPECT_FALSE(tm->takes_structure());
  EXPECT_THROW(tm->set_tiles({{1, 0}}, {5}, std::nullopt, wall), std::runtime_error);
  EXPECT_THROW(tm->set_tiles({{1, 0}}, {5}, std::nullopt, {genie::tile_face::floor, 1}), std::runtime_error);
  EXPECT_EQ(tm->get_tile({1, 0}, std::nullopt, wall), 0); // reads are fine
  tm->set_tiles({{1, 0}}, {5});
  EXPECT_EQ(tm->get_tile({1, 0}), 5);

  // A tile sprite never takes them (spec/56_scene_grid/DESIGN.md 3.5).
  auto sprite = dynamic::instantiate<genie::tile_sprite_component>("genie"_key, "TileSpriteComponent"_key);
  EXPECT_FALSE(sprite->takes_structure());
  EXPECT_THROW(sprite->set_tiles({{0, 0}}, {1}, std::nullopt, wall), std::runtime_error);
}

TEST_F(TilemapComponentTest, AWallMakesTheMapUseTheSceneCellAndIgnoreMirroring) {
  auto tm = make();
  (*tm)["flip_x"_key] = true;
  (*tm)["cell_size"_key] = std::vector<float>{10.0f, 10.0f};
  tm->set_tiles({{3, 0}}, {5});
  EXPECT_FLOAT_EQ(tm->mirror(nullptr).m00, -1.0f);
  tm->set_tiles({{1, 0}}, {5}, std::nullopt, {genie::tile_face::south, 0});
  EXPECT_TRUE(tm->has_structure());
  EXPECT_TRUE(tm->takes_structure());
  EXPECT_FLOAT_EQ(tm->mirror(nullptr).m00, 1.0f);
  (*tm)["cell_divisions"_key] = 2;
  EXPECT_EQ(tm->divisions(nullptr), 1);
  EXPECT_TRUE(tm->takes_structure());

  // Erasing the last wall makes it flat again.
  tm->set_tiles({{1, 0}}, {0}, std::nullopt, {genie::tile_face::south, 0});
  EXPECT_FALSE(tm->has_structure());
}

TEST_F(TilemapComponentTest, VolumeMapsHoldFacesPerLevel) {
  auto tm = make();
  const genie::face_ref floor{};
  const genie::face_ref x0{genie::tile_face::south, 0}, x1{genie::tile_face::south, 1};
  const genie::face_ref y0{genie::tile_face::west, 0};
  tm->set_tiles({{2, 3}}, {1});
  tm->set_tiles({{2, 3}}, {2 | genie::kTileMirrored}, std::nullopt, x0);
  tm->set_tiles({{2, 3}}, {3}, std::nullopt, x1);
  tm->set_tiles({{2, 3}}, {4}, std::nullopt, y0);
  EXPECT_EQ(tm->get_tile({2, 3}), 1);
  EXPECT_EQ(tm->get_tile({2, 3}, std::nullopt, x0) & genie::kTileIdMask, 2);
  EXPECT_EQ(tm->get_tile({2, 3}, std::nullopt, x1), 3);
  EXPECT_EQ(tm->get_tile({2, 3}, std::nullopt, y0), 4);
  EXPECT_EQ(tm->faces(), (std::vector<genie::face_ref>{floor, x0, x1, y0}));
  EXPECT_EQ(tm->chunk_coords().size(), 1u); // the floor's only
  const uint64_t rev = tm->chunk_revision({0, 0});
  tm->set_tiles({{2, 3}}, {0}, std::nullopt, y0);
  EXPECT_EQ(tm->chunk_revision({0, 0}), rev); // another surface
  EXPECT_EQ(tm->chunk_revision({0, 0}, y0), 0u);
  EXPECT_EQ(tm->faces(), (std::vector<genie::face_ref>{floor, x0, x1})); // the dropped surface is gone
  EXPECT_TRUE(tm->flat_on_ground());

  // A page holds its own faces.
  tm->add_page("night");
  EXPECT_EQ(tm->get_tile({2, 3}, std::string{"night"}, x1), 0);
  tm->set_tiles({{2, 3}}, {9}, std::string{"night"}, x1);
  EXPECT_EQ(tm->get_tile({2, 3}, std::nullopt, x1), 3);
}

// -- Ramps (spec/54_tilemap_levels/DESIGN.md section 3.1) --------------------

TEST_F(TilemapComponentTest, ARampReplacesTheFloorOfItsCellAndLevel) {
  auto tm = make();
  const genie::face_ref floor1{genie::tile_face::floor, 1};
  const genie::face_ref north1{genie::tile_face::ramp_north, 1}, east1{genie::tile_face::ramp_east, 1};
  tm->set_tiles({{0, 0}, {1, 0}}, {5, 5}, std::nullopt, floor1);
  tm->set_tiles({{0, 0}}, {7});                                        // level 0 stays
  EXPECT_EQ(tm->set_tiles({{0, 0}}, {6}, std::nullopt, north1), std::vector<int32_t>{0});
  EXPECT_EQ(tm->get_tile({0, 0}, std::nullopt, floor1), 0);
  EXPECT_EQ(tm->get_tile({1, 0}, std::nullopt, floor1), 5);
  EXPECT_EQ(tm->get_tile({0, 0}), 7);
  EXPECT_EQ(tm->ramp_at({0, 0}, 1), genie::tile_face::ramp_north);
  tm->set_tiles({{0, 0}}, {8}, std::nullopt, east1); // another direction replaces it
  EXPECT_EQ(tm->get_tile({0, 0}, std::nullopt, north1), 0);
  EXPECT_EQ(tm->ramp_at({0, 0}, 1), genie::tile_face::ramp_east);
  tm->set_tiles({{0, 0}}, {0}, std::nullopt, floor1); // erasing a floor keeps the ramp
  EXPECT_EQ(tm->ramp_at({0, 0}, 1), genie::tile_face::ramp_east);
  EXPECT_EQ(tm->ramp_at({0, 0}, 0), genie::tile_face::floor);
}

TEST_F(TilemapComponentTest, ARampRunRisesOneLevelOverItsLength) {
  auto tm = make();
  // Three cells rising south (+y) on level 2, next to one rising east.
  const genie::face_ref south2{genie::tile_face::ramp_south, 2};
  tm->set_tiles({{4, 1}, {4, 2}, {4, 3}}, {1, 1, 1}, std::nullopt, south2);
  tm->set_tiles({{5, 2}}, {1}, std::nullopt, {genie::tile_face::ramp_east, 2});
  const auto run = tm->ramp_run_at({4, 2}, 2);
  ASSERT_TRUE(run.has_value());
  EXPECT_EQ(run->face, genie::tile_face::ramp_south);
  EXPECT_EQ(run->index, 1);
  EXPECT_EQ(run->length, 3);
  EXPECT_FLOAT_EQ(run->low(), 2.0f + 1.0f / 3.0f);
  EXPECT_FLOAT_EQ(run->high(), 2.0f + 2.0f / 3.0f);
  EXPECT_EQ(tm->ramp_run_at({5, 2}, 2)->length, 1);
  EXPECT_FALSE(tm->ramp_run_at({4, 2}, 1).has_value());

  // Heights: along the ramp, on a floor, on the ground, and in the air.
  EXPECT_FLOAT_EQ(*tm->floor_height_at({4.5f, 1.0f}, 2), 2.0f);
  EXPECT_FLOAT_EQ(*tm->floor_height_at({4.5f, 2.5f}, 2), 2.5f);
  EXPECT_NEAR(*tm->floor_height_at({4.5f, 3.999f}, 2), 3.0f, 1e-3f);
  tm->set_tiles({{0, 0}}, {1}, std::nullopt, {genie::tile_face::floor, 2});
  EXPECT_FLOAT_EQ(*tm->floor_height_at({0.5f, 0.5f}, 2), 2.0f);
  EXPECT_FLOAT_EQ(*tm->floor_height_at({9.5f, 9.5f}, 0), 0.0f);
  EXPECT_FALSE(tm->floor_height_at({9.5f, 9.5f}, 2).has_value());
}

TEST_F(TilemapComponentTest, AFloorAgentFollowsRampsFloorsAndDropsByTheLevelRule) {
  auto tm = make();
  // A ramp rising east over x 3..5 of row 2 up to a level-1 floor at x 6..7.
  tm->set_tiles({{3, 2}, {4, 2}, {5, 2}}, {1, 1, 1}, std::nullopt, {genie::tile_face::ramp_east, 0});
  tm->set_tiles({{6, 2}, {7, 2}}, {1, 1}, std::nullopt, {genie::tile_face::floor, 1});
  using kind = genie::floor_contact::kind;
  // Onto the ramp's low end, up it, and onto the floor above at its top end.
  auto c = genie::floor_contact_at(*tm, {3.05f, 2.5f}, 0.0f);
  EXPECT_EQ(c.on, kind::ramp);
  EXPECT_NEAR(c.elevation, 0.05f / 3.0f, 1e-5f);
  c = genie::floor_contact_at(*tm, {4.5f, 2.5f}, 0.49f);
  EXPECT_EQ(c.on, kind::ramp);
  EXPECT_FLOAT_EQ(c.elevation, 0.5f);
  EXPECT_EQ(c.level, 0);
  c = genie::floor_contact_at(*tm, {6.05f, 2.5f}, 0.99f);
  EXPECT_EQ(c.on, kind::floor);
  EXPECT_FLOAT_EQ(c.elevation, 1.0f);
  // Down from the floor onto the ramp's top end: still the level-0 ramp.
  c = genie::floor_contact_at(*tm, {5.95f, 2.5f}, 1.0f);
  EXPECT_EQ(c.on, kind::ramp);
  EXPECT_EQ(c.level, 0);
  // Walking on the ground under the ramp's high end does not climb it.
  c = genie::floor_contact_at(*tm, {5.5f, 2.5f}, 0.0f);
  EXPECT_EQ(c.on, kind::floor);
  EXPECT_FLOAT_EQ(c.elevation, 0.0f);
  // Off the floor's edge: down to the ground.
  c = genie::floor_contact_at(*tm, {6.5f, 3.5f}, 1.0f);
  EXPECT_EQ(c.on, kind::drop);
  EXPECT_FLOAT_EQ(c.elevation, 0.0f);
}

TEST_F(TilemapComponentTest, SurfaceBelowIsWhatAFallingAgentLandsOn) {
  auto tm = make();
  tm->set_tiles({{3, 2}, {4, 2}, {5, 2}}, {1, 1, 1}, std::nullopt, {genie::tile_face::ramp_east, 0});
  tm->set_tiles({{6, 2}, {7, 2}}, {1, 1}, std::nullopt, {genie::tile_face::floor, 1});
  EXPECT_FLOAT_EQ(genie::surface_below(*tm, {6.5f, 2.5f}, 1.7f), 1.0f);  // the floor of level 1
  EXPECT_FLOAT_EQ(genie::surface_below(*tm, {6.5f, 2.5f}, 1.0f), 1.0f);  // standing on it
  EXPECT_FLOAT_EQ(genie::surface_below(*tm, {6.5f, 2.5f}, 0.9f), 0.0f);  // under it
  EXPECT_FLOAT_EQ(genie::surface_below(*tm, {4.5f, 2.5f}, 0.9f), 0.5f);  // the ramp's height there
  EXPECT_FLOAT_EQ(genie::surface_below(*tm, {4.5f, 2.5f}, 0.3f), 0.0f);  // under the ramp
  EXPECT_FLOAT_EQ(genie::surface_below(*tm, {9.5f, 9.5f}, 2.5f), 0.0f);  // the ground
}

TEST(TileFaceNames, RampsAreNamedByTheSideTheyRiseToward) {
  using genie::tile_face;
  for (tile_face side : {tile_face::north, tile_face::east, tile_face::south, tile_face::west}) {
    const tile_face ramp = genie::ramp_toward(side);
    EXPECT_TRUE(genie::is_ramp(ramp));
    EXPECT_TRUE(genie::is_floor_like(ramp));
    EXPECT_EQ(genie::ramp_side(ramp), side);
    EXPECT_EQ(genie::parse_tile_face(genie::tile_face_name(ramp)), ramp);
  }
  EXPECT_EQ(std::string{genie::tile_face_name(tile_face::ramp_west)}, "ramp_west");
  EXPECT_EQ(genie::ramp_rise_step(tile_face::ramp_north), (genie::tile_coord{0, -1}));
  EXPECT_EQ(genie::ramp_rise_step(tile_face::ramp_east), (genie::tile_coord{1, 0}));
  EXPECT_FALSE(genie::is_floor_like(tile_face::south));
}

TEST_F(TilemapComponentTest, WorldToEdgePicksTheNearestLine) {
  auto tm = make();
  (*tm)["cell_size"_key] = std::vector<float>{10.0f, 10.0f};
  auto check = [&](genie::vec2 p, tile_coord cell, genie::tile_face face) {
    const genie::tile_edge e = tm->world_to_edge(nullptr, p);
    EXPECT_EQ(e.cell, cell) << p.x << "," << p.y;
    EXPECT_EQ(e.face, face) << p.x << "," << p.y;
  };
  check({15, 19}, {1, 1}, genie::tile_face::south);
  check({15, 11}, {1, 1}, genie::tile_face::north);
  check({11, 15}, {1, 1}, genie::tile_face::west);
  check({19, 15}, {1, 1}, genie::tile_face::east);
}

// Each block owns its faces (spec/53_view_directions/DESIGN.md section 3.3).
TEST(TileFaceNames, TopIsTheFloorOfTheLevelAbove) {
  EXPECT_EQ(genie::parse_face_ref("top", 0), (genie::face_ref{genie::tile_face::floor, 1}));
  EXPECT_EQ(genie::parse_face_ref("bottom", 1), (genie::face_ref{genie::tile_face::floor, 1}));
  EXPECT_EQ(genie::parse_face_ref("east", 2), (genie::face_ref{genie::tile_face::east, 2}));
  EXPECT_FALSE(genie::parse_face_ref("wall_x", 0));
}

TEST(TileFaceNames, FacesPaintedFromBehindMoveToTheirOwnSideOnLoad) {
  genie::register_engine_classes();
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  map->set_tiles({{2, 3}}, {5 | genie::kTileMirrored}, std::nullopt, {genie::tile_face::south, 0});
  map->set_tiles({{2, 3}}, {6 | genie::kTileMirrored}, std::nullopt, {genie::tile_face::west, 0});
  map->invalidate(); // a load
  EXPECT_EQ(map->get_tile({2, 3}, std::nullopt, {genie::tile_face::south, 0}), 0);
  EXPECT_EQ(map->get_tile({2, 4}, std::nullopt, {genie::tile_face::north, 0}), 5);
  EXPECT_EQ(map->get_tile({1, 3}, std::nullopt, {genie::tile_face::east, 0}), 6);
}

TEST_F(TilemapComponentTest, ChunkTilesLooksUpOneChunkOfOneSurface) {
  auto tm = make();
  const genie::face_ref wall{genie::tile_face::south, 1};
  tm->set_tiles({{2, 3}, {17, 0}}, {5, 6});
  tm->set_tiles({{2, 3}}, {7}, std::nullopt, wall);
  const int32_t* floor = tm->chunk_tiles({0, 0});
  ASSERT_NE(floor, nullptr);
  EXPECT_EQ(floor[3 * genie::kTileChunkSize + 2], 5);
  ASSERT_NE(tm->chunk_tiles({1, 0}), nullptr);
  EXPECT_EQ(tm->chunk_tiles({1, 0})[1], 6);
  ASSERT_NE(tm->chunk_tiles({0, 0}, wall), nullptr);
  EXPECT_EQ(tm->chunk_tiles({0, 0}, wall)[3 * genie::kTileChunkSize + 2], 7);
  EXPECT_EQ(tm->chunk_tiles({1, 0}, wall), nullptr);
  EXPECT_EQ(tm->chunk_tiles({5, 5}), nullptr);
  // An emptied chunk is dropped.
  tm->set_tiles({{17, 0}}, {0});
  EXPECT_EQ(tm->chunk_tiles({1, 0}), nullptr);
}

// ── Direction pages (spec/64_directional_sprites/DESIGN.md section 6) ───────

TEST_F(TilemapComponentTest, ATileSpritesPageNamesASetOfDirections) {
  auto obj = genie::object::create("Car");
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
  auto tm = dynamic::instantiate<genie::tile_sprite_component>("genie"_key, "TileSpriteComponent"_key);
  obj->set_component("TileSpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(tm)});
  tm->bind_owner(*obj);
  tm->add_page("car-down");
  EXPECT_TRUE(tm->page_sets().empty()) << "one page is no set";
  tm->add_page("car-right");
  tm->set_tiles({{0, 0}}, {1}, "car-down");
  tm->set_tiles({{0, 0}, {1, 0}}, {2, 3}, "car-right");
  EXPECT_EQ(tm->page_sets(), std::vector<std::string>{"car"});

  tm->set_page("car");
  ASSERT_TRUE(tm->directional());
  EXPECT_EQ(tm->shown_pages(), (std::vector<std::string>{"car-down", "car-right"}));
  // The simulation, and what names no page, uses the facing's page.
  EXPECT_EQ(tm->active_page(), "car-down");
  EXPECT_EQ(tm->get_tile({0, 0}), 1);
  const uint64_t revision = tm->revision();
  pose->set_facing(genie::facing::east);
  EXPECT_GT(tm->revision(), revision) << "colliders are rebuilt";
  EXPECT_EQ(tm->get_tile({0, 0}), 2);
  EXPECT_EQ(tm->bounds(), (std::array<int32_t, 4>{0, 0, 1, 0}));
  // Views look from their own side.
  EXPECT_EQ(tm->shown_page(genie::view_heading::north), "car-right");
  EXPECT_EQ(tm->shown_page(genie::view_heading::south), "car-down") << "left, filled with its neighbour";
  EXPECT_EQ(tm->active_page(), "car-right");

  EXPECT_EQ(tm->directions_shown(), 8);
  // face() turns to a page between two eighths once there is one.
  pose->face(0.45f, 1.0f);
  EXPECT_EQ(pose->facing(), genie::facing::south_east);
  tm->add_page("car-down-by-right");
  EXPECT_EQ(tm->directions_shown(), 16);
  pose->face(0.45f, 1.0f);
  EXPECT_EQ(pose->facing(), genie::facing::south_south_east);
  EXPECT_EQ(tm->active_page(), "car-down-by-right");
  tm->remove_page("car-down-by-right");
  pose->set_facing(genie::facing::east);

  // The table follows the list of pages.
  tm->add_page("car-left");
  EXPECT_EQ(tm->shown_page(genie::view_heading::south), "car-left");
  tm->remove_page("car-left");
  tm->add_page("car");
  EXPECT_FALSE(tm->directional()) << "a page of that name wins";
  EXPECT_EQ(tm->active_page(), "car");
  EXPECT_FALSE(tm->shown_page(genie::view_heading::south));
}

TEST_F(TilemapComponentTest, AMapsPagesAreNoDirections) {
  auto tm = make();
  tm->add_page("sea-down");
  tm->add_page("sea-right");
  tm->set_page("sea");
  EXPECT_FALSE(tm->directional());
  EXPECT_TRUE(tm->page_sets().empty());
}

// ── Blocks (spec/71_block_shapes) ────────────────────────────────────────────

using genie::block_ref;
using genie::tile_face;

TEST_F(TilemapComponentTest, BlocksAreKeptBesideTheTiles) {
  auto tm = make();
  EXPECT_EQ(tm->block_at({2, 3}, 0), block_ref{});
  EXPECT_TRUE(tm->block_levels().empty());
  tm->set_tiles({{2, 3}}, {7}, std::nullopt, {tile_face::south, 1});
  const block_ref wedge{*genie::parse_block_shape("wedge"), 3, false, genie::block_collision::none, 12};
  tm->set_blocks({{2, 3}, {40, 3}}, 1, wedge);
  EXPECT_EQ(tm->block_at({2, 3}, 1), wedge);
  EXPECT_EQ(tm->block_at({40, 3}, 1), wedge);
  EXPECT_EQ(tm->block_levels(), std::vector<int32_t>{1});
  EXPECT_TRUE(tm->has_structure());
  // Reshaping keeps the paint, and blocks are no tiles.
  EXPECT_EQ(tm->get_tile({2, 3}, std::nullopt, {tile_face::south, 1}), 7);
  EXPECT_EQ(tm->faces(), (std::vector<genie::face_ref>{{tile_face::south, 1}}));
  tm->set_blocks({{2, 3}, {40, 3}}, 1, {});
  EXPECT_EQ(tm->block_at({2, 3}, 1), block_ref{});
  EXPECT_TRUE(tm->block_levels().empty());
  EXPECT_EQ(tm->get_tile({2, 3}, std::nullopt, {tile_face::south, 1}), 7);
}

TEST_F(TilemapComponentTest, PaintedSidesAreThinWalls) {
  auto tm = make();
  EXPECT_EQ(tm->thin_wall_sides({0, 0}, 0), 0);
  tm->set_tiles({{0, 0}}, {5}, std::nullopt, {tile_face::south, 0});
  EXPECT_EQ(tm->thin_wall_sides({0, 0}, 0), genie::block_side_bit(tile_face::south));
  tm->set_blocks({{0, 0}}, 0, {genie::block_side_bit(tile_face::west)});
  EXPECT_EQ(tm->thin_wall_sides({0, 0}, 0),
      genie::block_side_bit(tile_face::south) | genie::block_side_bit(tile_face::west));
  tm->set_blocks({{0, 0}}, 0, {16});
  EXPECT_EQ(tm->thin_wall_sides({0, 0}, 0), 0);
}

TEST_F(TilemapComponentTest, ARampBlockGoesWithItsRamp) {
  auto tm = make();
  const block_ref ramp{genie::ramp_shape_id(), 1, false, {}, 4};
  tm->set_blocks({{0, 0}, {1, 0}}, 0, ramp);
  EXPECT_EQ(tm->ramp_at({0, 0}, 0), tile_face::ramp_east);
  EXPECT_EQ(tm->get_tile({0, 0}, std::nullopt, {tile_face::ramp_east, 0}), genie::kSolidRampTile);
  EXPECT_EQ(tm->ramp_run_at({1, 0}, 0)->length, 2);
  EXPECT_EQ(tm->block_at({0, 0}, 0), ramp);
  // Painting its slope keeps the block; turning it keeps the paint.
  tm->set_tiles({{0, 0}}, {9}, std::nullopt, {tile_face::ramp_east, 0});
  EXPECT_EQ(tm->block_at({0, 0}, 0), ramp);
  tm->set_blocks({{0, 0}}, 0, {genie::ramp_shape_id(), 0, false, {}, 4});
  EXPECT_EQ(tm->ramp_at({0, 0}, 0), tile_face::ramp_north);
  EXPECT_EQ(tm->get_tile({0, 0}, std::nullopt, {tile_face::ramp_north, 0}), 9);
  EXPECT_EQ(tm->block_at({0, 0}, 0).turns, 0);
  // Another block, a floor, another ramp or erasing the slope removes it.
  tm->set_blocks({{0, 0}}, 0, {16, 0, false, {}, 2});
  EXPECT_EQ(tm->ramp_at({0, 0}, 0), tile_face::floor);
  EXPECT_EQ(tm->block_at({0, 0}, 0).shape, 16);
  tm->set_tiles({{1, 0}}, {3});
  EXPECT_EQ(tm->block_at({1, 0}, 0), block_ref{});
  EXPECT_EQ(tm->ramp_at({1, 0}, 0), tile_face::floor);
  tm->set_blocks({{5, 0}}, 0, ramp);
  tm->set_tiles({{5, 0}}, {0}, std::nullopt, {tile_face::ramp_east, 0});
  EXPECT_EQ(tm->get_tile({5, 0}, std::nullopt, {tile_face::block, 0}), 0);
  tm->set_blocks({{5, 0}}, 0, ramp);
  tm->set_blocks({{5, 0}}, 0, {});
  EXPECT_EQ(tm->ramp_at({5, 0}, 0), tile_face::floor);
}

TEST_F(TilemapComponentTest, BlockHeightsFollowTheShape) {
  auto tm = make();
  (*tm)["cell_size"_key] = std::vector<float>{32.0f, 32.0f};
  EXPECT_FLOAT_EQ(tm->block_height_at({16, 16}, 0), 0.0f);
  EXPECT_FLOAT_EQ(tm->block_height_at({16, 16}, 2), 64.0f);
  tm->set_blocks({{0, 0}}, 0, {*genie::parse_block_shape("slab"), 0, false, {}, 1});
  tm->set_blocks({{1, 0}}, 1, {*genie::parse_block_shape("wedge"), 1, false, {}, 1});
  EXPECT_FLOAT_EQ(tm->block_height_at({16, 16}, 0), 16.0f);
  EXPECT_NEAR(tm->block_height_at({32 + 24, 16}, 1), 32.0f + 24.0f, 1e-3f);
  tm->set_blocks({{0, 1}, {1, 1}}, 0, {genie::ramp_shape_id(), 1, false, {}, 1});
  EXPECT_NEAR(tm->block_height_at({32, 48}, 0), 16.0f, 1e-3f);
}

TEST_F(TilemapComponentTest, BlockPaletteFallsBackToTheDefault) {
  auto tm = make();
  EXPECT_EQ(tm->block_colors().size(), 16u);
  tm->set_block_colors({{1.0f, 0.5f, 0.25f}, {0.0f, 0.0f, 1.0f}});
  ASSERT_EQ(tm->block_colors().size(), 2u);
  EXPECT_FLOAT_EQ(tm->block_colors()[0].g, 0.5f);
}

TEST_F(TilemapComponentTest, ScriptsSetAndReadBlocks) {
  auto tm = make();
  dynamic p;
  p["cells"_key] = std::vector<int32_t>{0, 0, 1, 0};
  p["shape"_key] = std::string{"stairs"};
  p["color"_key] = 3;
  p["turns"_key] = 2;
  tm->call("set_blocks"_key, p);
  dynamic q;
  q["x"_key] = 1;
  q["y"_key] = 0;
  const dynamic r = tm->call("get_block"_key, q);
  EXPECT_EQ(r.get_as<std::string>("shape"_key, ""), "stairs");
  EXPECT_EQ(r.get_as<int32_t>("color"_key, 0), 3);
  EXPECT_EQ(r.get_as<int32_t>("turns"_key, 0), 2);
  p["shape"_key] = std::string{""};
  tm->call("set_blocks"_key, p);
  EXPECT_EQ(tm->call("get_block"_key, q).get_as<std::string>("shape"_key, "?"), "");
  p["shape"_key] = std::string{"teapot"};
  EXPECT_THROW(tm->call("set_blocks"_key, p), std::exception);
}
