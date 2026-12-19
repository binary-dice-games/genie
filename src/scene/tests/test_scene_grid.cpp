// MIT License © 2026 Binary Dice Games
// Tests of the scene grid and its slice rule (spec/56_scene_grid/DESIGN.md
// sections 3.1 and 3.3).
#include <gtest/gtest.h>

#include "src/math/scene_grid.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/scene_codec.hpp"
#include "src/scene/scene_migrate.hpp"
#include "src/scene/prefab_codec.hpp"
#include "src/scene/sort_order.hpp"
#include "src/scene/tile_sprite_component.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/tilemap_draw.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/server/genie_registry.hpp"

#include <functional>
#include <string>

using namespace bdg::bison;

namespace genie = bdg::genie;

namespace {

struct SceneGrid : public ::testing::Test {
  void SetUp() override { genie::register_engine_classes(); }

  std::shared_ptr<genie::scene> make_scene(const char* plane) {
    auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    (*sc)["physics_plane"_key] = bdg::bison::key_t{plane};
    (*sc)["cell_size"_key] = 16.0f;
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    layer_ = lyr.get();
    scene_ = sc.get();
    return sc;
  }

  /// An object at (@p x, @p y) with @p elevation levels, in the scene's layer.
  genie::object& add(float x, float y, float elevation) {
    auto obj = genie::object::create("O" + std::to_string(count_));
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    pose->set_position(x, y);
    pose->set_z(elevation * scene_->cell_size());
    obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    const bdg::bison::key_t key{("O" + std::to_string(count_++)).c_str()};
    layer_->add_object(key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    return *obj;
  }

  /// A map with authored cell @p cell on an object at (@p x, @p y).
  std::shared_ptr<genie::tilemap_component> add_map(float x, float y, float cell, float elevation = 0.0f) {
    genie::object& obj = add(x, y, elevation);
    auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
    (*map)["cell_size"_key] = std::vector<float>{cell, cell};
    obj.set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
    map->bind_owner(obj);
    return map;
  }

  genie::layer* layer_ = nullptr;
  genie::scene* scene_ = nullptr;
  int count_ = 0;
};

} // namespace

// ── grid_index ──

TEST(SceneGridIndex, FloorsWithToleranceAtBoundaries) {
  EXPECT_EQ(genie::grid_index(0.0, 16.0f), 0);
  EXPECT_EQ(genie::grid_index(15.99, 16.0f), 0);
  EXPECT_EQ(genie::grid_index(16.0, 16.0f), 1);
  // A coordinate a rounding error below a boundary stays on the upper side.
  EXPECT_EQ(genie::grid_index(32.0 - 1e-5, 16.0f), 2);
  EXPECT_EQ(genie::grid_index(-0.5, 16.0f), -1);
  EXPECT_EQ(genie::grid_index(-16.0, 16.0f), -1);
  // A non-positive cell falls back to 32.
  EXPECT_EQ(genie::grid_index(40.0, 0.0f), 1);
}

// ── Scene slices ──

TEST_F(SceneGrid, CellOfIsTheCellHoldingThePoint) {
  auto sc = make_scene("Floor");
  EXPECT_FLOAT_EQ(sc->cell_size(), 16.0f);
  EXPECT_EQ(sc->cell_of(17.0f, -1.0f, 32.0f), (genie::grid_cell{1, -1, 2}));
}

TEST_F(SceneGrid, FloorPlaneSliceIsTheLevelOfTheHeight) {
  auto sc = make_scene("Floor");
  EXPECT_EQ(sc->slice_of(add(0.0f, 100.0f, 0.0f)), 0);
  // Standing on the floor of level 2 is level 2; rising less than a level
  // above it stays there.
  EXPECT_EQ(sc->slice_of(add(0.0f, 0.0f, 2.0f)), 2);
  EXPECT_EQ(sc->slice_of(add(0.0f, 0.0f, 2.9f)), 2);
  EXPECT_EQ(sc->slice_of(add(0.0f, 0.0f, 3.0f)), 3);
  EXPECT_EQ(sc->slice_of(add(0.0f, 0.0f, -0.5f)), -1);
}

TEST_F(SceneGrid, VerticalPlaneSliceIsTheDepthRow) {
  auto sc = make_scene("Vertical");
  EXPECT_EQ(sc->slice_of(add(0.0f, 0.0f, 5.0f)), 0);
  EXPECT_EQ(sc->slice_of(add(0.0f, 15.0f, 0.0f)), 0);
  EXPECT_EQ(sc->slice_of(add(0.0f, 16.0f, 0.0f)), 1);
  EXPECT_EQ(sc->slice_of(add(0.0f, -1.0f, 0.0f)), -1);
}

TEST_F(SceneGrid, EverySceneHasSlices) {
  // There is no planar space (spec/56_scene_grid/DESIGN.md 3.6).
  auto sc = make_scene("Floor");
  EXPECT_EQ(sc->slice_of(add(0.0f, 400.0f, 0.0f)), 0);
  EXPECT_EQ(sc->slice_of(add(0.0f, 400.0f, 2.5f)), 2); // 2.5 levels up
}

TEST_F(SceneGrid, ChildSliceFollowsItsParent) {
  auto sc = make_scene("Floor");
  genie::object& parent = add(0.0f, 0.0f, 2.0f);
  auto child = genie::object::create("Child");
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  pose->set_z(8.0f);
  child->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
  parent.add_child("Child"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(child)});
  EXPECT_EQ(sc->slice_of(*child), 2);
  pose->set_z(16.0f);
  EXPECT_EQ(sc->slice_of(*child), 3);
}

// ── Loading old scenes ──

TEST_F(SceneGrid, LevelHeightLoadsAsCellSize) {
  const genie::json doc = genie::json::parse(R"({"genie_scene": 1,
      "fields": {"space": "Volume", "level_height": 24.0}, "layers": []})");
  auto sc = genie::from_scene_json(doc);
  ASSERT_TRUE(sc);
  EXPECT_FLOAT_EQ(sc->cell_size(), 24.0f);
  EXPECT_EQ(sc->findField("level_height"_key), nullptr);
  EXPECT_FALSE(genie::to_scene_json(*sc)["fields"].contains("level_height"));
}

// ── Snapping maps (spec/56_scene_grid/DESIGN.md 3.4) ──

TEST_F(SceneGrid, MapCellsSnapToTheNearestLatticePoint) {
  auto sc = make_scene("Floor");
  auto map = add_map(21.0f, -7.0f, 16.0f);
  ASSERT_TRUE(map->on_scene_grid(nullptr));
  EXPECT_EQ(map->grid_origin(), (genie::grid_cell{1, 0, 0}));
  const genie::transform2d world = map->world_transform();
  EXPECT_FLOAT_EQ(world.tx, 16.0f);
  EXPECT_FLOAT_EQ(world.ty, 0.0f);
  // The authored position is kept.
  auto* pose = dynamic_cast<genie::pose_component*>(map->owner()->find_component("PoseComponent"_key));
  EXPECT_FLOAT_EQ(pose->position().x, 21.0f);
}

TEST_F(SceneGrid, OffsetMapsShareCells) {
  auto sc = make_scene("Floor");
  auto a = add_map(0.0f, 0.0f, 16.0f);
  auto b = add_map(5.0f, -6.0f, 16.0f);
  EXPECT_EQ(a->world_to_cell(nullptr, {20.0f, 3.0f}), b->world_to_cell(nullptr, {20.0f, 3.0f}));
  EXPECT_EQ(a->cell_to_world(nullptr, {2, 1}), b->cell_to_world(nullptr, {2, 1}));
}

TEST_F(SceneGrid, MovingLessThanHalfACellKeepsTheTiles) {
  auto sc = make_scene("Floor");
  auto map = add_map(0.0f, 0.0f, 16.0f);
  auto* pose = dynamic_cast<genie::pose_component*>(map->owner()->find_component("PoseComponent"_key));
  pose->set_position(7.9f, 0.0f);
  EXPECT_FLOAT_EQ(map->world_transform().tx, 0.0f);
  pose->set_position(8.1f, 0.0f);
  EXPECT_FLOAT_EQ(map->world_transform().tx, 16.0f);
}

TEST_F(SceneGrid, SmallerTilesSubdivideTheSceneCell) {
  auto sc = make_scene("Floor");
  (*sc)["cell_size"_key] = 32.0f;
  auto detail = add_map(0.0f, 0.0f, 16.0f);
  EXPECT_EQ(detail->divisions(nullptr), 2);
  EXPECT_FLOAT_EQ(detail->cell_size(nullptr).x, 16.0f);
  // An explicit division count wins over the authored cell.
  (*detail)["cell_divisions"_key] = int32_t{4};
  EXPECT_FLOAT_EQ(detail->cell_size(nullptr).y, 8.0f);
  // A cell that does not divide the scene cell takes the nearest that does.
  auto odd = add_map(0.0f, 0.0f, 20.0f);
  EXPECT_FLOAT_EQ(odd->cell_size(nullptr).x, 16.0f);
}

TEST_F(SceneGrid, SubdividedMapLevelIsItsSceneLevel) {
  auto sc = make_scene("Floor");
  (*sc)["cell_size"_key] = 32.0f;
  // 1.25 levels = 40 units = 2.5 map cells, snapped to 3 = 1.5 levels.
  auto map = add_map(0.0f, 0.0f, 16.0f, 1.25f);
  EXPECT_EQ(map->grid_origin().z, 3);
  EXPECT_FLOAT_EQ(map->grid_elevation(), 1.5f);
  EXPECT_EQ(map->grid_level(), 1);
}

TEST_F(SceneGrid, VolumeMapsUseTheSceneCell) {
  auto sc = make_scene("Floor");
  auto map = add_map(0.0f, 0.0f, 8.0f, 2.4f);
  (*map)["volume"_key] = true;
  EXPECT_EQ(map->divisions(nullptr), 1);
  EXPECT_FLOAT_EQ(map->cell_size(nullptr).x, 16.0f);
  EXPECT_EQ(map->grid_level(), 2);
}

TEST_F(SceneGrid, SnappedMapsIgnoreRotationAndScale) {
  auto sc = make_scene("Floor");
  auto map = add_map(16.0f, 0.0f, 16.0f);
  auto* pose = dynamic_cast<genie::pose_component*>(map->owner()->find_component("PoseComponent"_key));
  pose->set_rotation(0.5f);
  pose->set_scale(2.0f, 2.0f);
  const genie::transform2d world = map->world_transform();
  EXPECT_FLOAT_EQ(world.m00, 1.0f);
  EXPECT_FLOAT_EQ(world.m01, 0.0f);
  EXPECT_FLOAT_EQ(world.m11, 1.0f);
  EXPECT_FLOAT_EQ(world.tx, 16.0f);
}

TEST_F(SceneGrid, DetachedMapKeepsItsOwnCell) {
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  (*map)["cell_size"_key] = std::vector<float>{20.0f, 10.0f};
  EXPECT_FALSE(map->on_scene_grid(nullptr));
  EXPECT_FLOAT_EQ(map->cell_size(nullptr).x, 20.0f);
  EXPECT_FLOAT_EQ(map->cell_size(nullptr).y, 10.0f);
}

// ── (x, y, z) positions (spec/56_scene_grid/DESIGN.md 3.2) ──

TEST(PosePosition, TwoComponentSettersKeepTheHeight) {
  genie::register_engine_classes();
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  pose->set_position(1.0f, 2.0f, 3.0f);
  pose->set_position(4.0f, 5.0f);
  EXPECT_EQ(pose->position(), (genie::vec3{4.0f, 5.0f, 3.0f}));
  pose->set_z(-6.0f);
  EXPECT_FLOAT_EQ(pose->z(), -6.0f);
  EXPECT_EQ(pose->get_as<std::vector<float>>("position"_key).size(), 3u);
}

TEST(PosePosition, AnOldTwoFloatPositionReadsZeroHeight) {
  genie::register_engine_classes();
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  (*pose)["position"_key] = std::vector<float>{7.0f, 8.0f};
  EXPECT_EQ(pose->position(), (genie::vec3{7.0f, 8.0f, 0.0f}));
  pose->set_z(2.0f);
  EXPECT_EQ(pose->position(), (genie::vec3{7.0f, 8.0f, 2.0f}));
}

TEST_F(SceneGrid, HeightIsTheSumOfPoseZ) {
  auto sc = make_scene("Floor");
  genie::object& parent = add(0.0f, 0.0f, 1.0f);
  auto child = genie::object::create("Child");
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  pose->set_position(0.0f, 0.0f, 5.0f);
  child->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
  parent.add_child("Child"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(child)});
  EXPECT_FLOAT_EQ(genie::height_of(parent), 16.0f);
  EXPECT_FLOAT_EQ(genie::height_of(*child), 21.0f);
}

TEST_F(SceneGrid, ElevationLoadsAsZInWorldUnits) {
  const genie::json doc = genie::json::parse(R"({"genie_scene": 1,
      "fields": {"space": "Volume", "level_height": 24.0},
      "layers": [{"class": "Layer", "key": "L", "fields": {"name": "L"}, "objects": [
        {"class": "Object", "key": "Hero", "fields": {"name": "Hero"}, "children": [],
         "components": [{"class": "PoseComponent",
           "fields": {"position": [1.0, 2.0], "elevation": 2.0}}]}]}]})");
  auto sc = genie::from_scene_json(doc);
  ASSERT_TRUE(sc);
  genie::object* hero = nullptr;
  sc->for_each_layer_ordered([&](bdg::bison::key_t, genie::layer& l) {
    if (auto* objects = l.findField<dynamic_ptr>("objects"_key); objects && *objects)
      (*objects)->forEachChild<genie::object>([&](bdg::bison::key_t, genie::object& o) { hero = &o; });
  });
  ASSERT_NE(hero, nullptr);
  auto* pose = dynamic_cast<genie::pose_component*>(hero->find_component("PoseComponent"_key));
  ASSERT_NE(pose, nullptr);
  EXPECT_EQ(pose->position(), (genie::vec3{1.0f, 2.0f, 48.0f}));
  EXPECT_EQ(pose->findField("elevation"_key), nullptr);
  EXPECT_EQ(sc->slice_of(*hero), 2);
}

// ── The Depth sort mode (spec/56_scene_grid/DESIGN.md 3.7) ──

namespace {

/// A layer object with pose @p depth in a scene document.
genie::json depth_object(const char* key, float depth, genie::json children = genie::json::array()) {
  return {{"class", "Object"}, {"key", key}, {"fields", {{"name", key}}}, {"children", children},
      {"components", {{{"class", "PoseComponent"}, {"fields", {{"position", {0.0, 0.0}}, {"depth", depth}}}}}}};
}

/// The pose sort order of object @p name in @p sc.
int32_t sort_order_of(genie::scene& sc, const std::string& name) {
  int32_t found = -999;
  std::function<void(genie::object&)> visit = [&](genie::object& o) {
    if (o.get_as<std::string>("name"_key, "") == name)
      if (auto* pose = dynamic_cast<genie::pose_component*>(o.find_component("PoseComponent"_key)))
        found = pose->sort_order();
    if (auto* kids = o.findField<dynamic_ptr>("children"_key); kids && *kids)
      (*kids)->forEachChild<genie::object>([&](bdg::bison::key_t, genie::object& c) { visit(c); });
  };
  sc.for_each_layer_ordered([&](bdg::bison::key_t, genie::layer& l) {
    if (auto* objects = l.findField<dynamic_ptr>("objects"_key); objects && *objects)
      (*objects)->forEachChild<genie::object>([&](bdg::bison::key_t, genie::object& o) { visit(o); });
  });
  return found;
}

} // namespace

TEST(DepthMigration, ADepthLayerLoadsAsIndexOrderedByItsDepths) {
  genie::register_engine_classes();
  // No "sort_mode": the old default, Depth.
  genie::json doc = {{"genie_scene", 1}, {"fields", genie::json::object()},
      {"layers", {{{"class", "Layer"}, {"key", "L"}, {"fields", {{"name", "L"}}},
          {"objects", {depth_object("Back", 0.9f), depth_object("Mid", 0.5f, {depth_object("Kid", 0.1f)}),
                          depth_object("Mid2", 0.5f), depth_object("Front", 0.1f)}}}}}};
  auto sc = genie::from_scene_json(doc);
  ASSERT_TRUE(sc);
  genie::layer* lyr = nullptr;
  sc->for_each_layer_ordered([&](bdg::bison::key_t, genie::layer& l) { lyr = &l; });
  ASSERT_NE(lyr, nullptr);
  EXPECT_EQ(lyr->sort_mode_key(), "Index"_key);
  // The most common depth (0.5) is order 0; larger depths draw first.
  EXPECT_EQ(sort_order_of(*sc, "Back"), -1);
  EXPECT_EQ(sort_order_of(*sc, "Mid"), 0);
  EXPECT_EQ(sort_order_of(*sc, "Mid2"), 0);
  EXPECT_EQ(sort_order_of(*sc, "Front"), 1);
  EXPECT_EQ(sort_order_of(*sc, "Kid"), 0) << "an only child keeps order 0";

  // "depth" is neither kept nor saved.
  const genie::json saved = genie::to_scene_json(*sc);
  EXPECT_EQ(saved.dump().find("\"depth\""), std::string::npos);
  EXPECT_EQ(saved["layers"][0]["fields"]["sort_mode"], "Index");
}

TEST(DepthMigration, OtherModesOnlyLoseTheirDepth) {
  genie::json doc = {{"genie_scene", 1}, {"fields", genie::json::object()},
      {"layers", {{{"class", "Layer"}, {"key", "L"}, {"fields", {{"name", "L"}, {"sort_mode", "YSort"}}},
          {"objects", {depth_object("A", 0.9f), depth_object("B", 0.1f)}}}}}};
  genie::migrate_scene_document(doc);
  const genie::json& objects = doc["layers"][0]["objects"];
  EXPECT_EQ(doc["layers"][0]["fields"]["sort_mode"], "YSort");
  for (const auto& o : objects) {
    EXPECT_FALSE(o["components"][0]["fields"].contains("depth"));
    EXPECT_FALSE(o["components"][0]["fields"].contains("sort_order"));
  }
}

// ── Tile sprites (spec/56_scene_grid/DESIGN.md 3.5) ──

namespace {

/// A 3x2 tile sprite with 16-unit cells on @p obj.
std::shared_ptr<genie::tile_sprite_component> attach_sprite(genie::object& obj) {
  auto map = dynamic::instantiate<genie::tile_sprite_component>("genie"_key, "TileSpriteComponent"_key);
  (*map)["cell_size"_key] = std::vector<float>{16.0f, 16.0f};
  std::vector<genie::tile_coord> cells;
  for (int32_t y = 0; y < 2; ++y)
    for (int32_t x = 0; x < 3; ++x)
      cells.push_back({x, y});
  map->set_tiles(cells, std::vector<int32_t>(cells.size(), 1));
  obj.set_component("TileSpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  map->bind_owner(obj);
  return map;
}

} // namespace

TEST_F(SceneGrid, TileSpriteIsFoundAsATilemap) {
  auto sc = make_scene("Floor");
  genie::object& obj = add(0.0f, 0.0f, 0.0f);
  auto map = attach_sprite(obj);
  EXPECT_EQ(obj.find_component("TilemapComponent"_key), map.get());
  int found = 0;
  layer_->for_each_component<genie::tilemap_component>("TilemapComponent"_key,
      [&](genie::object&, genie::tilemap_component& m) { found += m.tile_sprite() ? 1 : 0; });
  EXPECT_EQ(found, 1);
  // A plain tilemap is not a tile sprite.
  EXPECT_FALSE(add_map(0.0f, 0.0f, 16.0f)->tile_sprite());
}

TEST_F(SceneGrid, TileSpriteIsUprightAndNeverAVolume) {
  auto sc = make_scene("Floor");
  auto map = attach_sprite(add(0.0f, 0.0f, 0.0f));
  (*map)["volume"_key] = true;
  EXPECT_FALSE(map->volume());
  EXPECT_FALSE(map->flat_on_ground());
  EXPECT_FALSE(map->sort_per_tile()) << "a new tile sprite sorts as one card";
}

TEST_F(SceneGrid, TileSpriteKeepsItsPoseTransform) {
  auto sc = make_scene("Floor");
  genie::object& obj = add(21.0f, -7.0f, 0.0f);
  auto map = attach_sprite(obj);
  EXPECT_FALSE(map->on_scene_grid(nullptr));
  auto* pose = dynamic_cast<genie::pose_component*>(obj.find_component("PoseComponent"_key));
  pose->set_rotation(0.5f);
  const genie::transform2d world = map->world_transform();
  EXPECT_FLOAT_EQ(world.tx, 21.0f);
  EXPECT_FLOAT_EQ(world.ty, -7.0f);
  EXPECT_NE(world.m01, 0.0f) << "rotation is kept";
}

TEST_F(SceneGrid, OneCardTileSpriteStandsOnItsBottomEdge) {
  auto sc = make_scene("Floor");
  genie::object& obj = add(100.0f, 50.0f, 0.0f);
  auto map = attach_sprite(obj);
  // Every tile stands on the bottom row's lower edge (y = 32), billboarded
  // about the middle of the floor line (x = 24).
  EXPECT_FLOAT_EQ(genie::tile_floor_y(*map, {1, 0}), 32.0f);
  const genie::vec2 p = genie::tile_floor_point(*map, {2, 0});
  EXPECT_FLOAT_EQ(p.x, 24.0f);
  EXPECT_FLOAT_EQ(p.y, 32.0f);
  const genie::vec2 sp = genie::sort_point(obj);
  EXPECT_FLOAT_EQ(sp.x, 124.0f);
  EXPECT_FLOAT_EQ(sp.y, 82.0f);
  // Per tile, each tile keeps its own floor line.
  (*map)["sort_per_tile"_key] = true;
  EXPECT_FLOAT_EQ(genie::tile_floor_y(*map, {1, 0}), 16.0f);
}

namespace {

genie::json upright_map_object(const char* key, bool volume) {
  genie::json fields = {{"ground_orientation", "Upright"}, {"cell_size", {16.0, 16.0}}};
  if (volume)
    fields["volume"] = true;
  return {{"class", "Object"}, {"key", key}, {"fields", {{"name", key}}}, {"children", genie::json::array()},
      {"components", {{{"class", "TilemapComponent"}, {"fields", fields}}}}};
}

} // namespace

TEST(UprightMigration, AnUprightMapLoadsAsATileSpriteSortedPerTile) {
  genie::register_engine_classes();
  genie::json doc = {{"genie_scene", 1}, {"fields", genie::json::object()},
      {"layers", {{{"class", "Layer"}, {"key", "L"}, {"fields", {{"name", "L"}, {"sort_mode", "YSort"}}},
          {"objects", {upright_map_object("Wall", false), upright_map_object("Box", true)}}}}}};
  genie::migrate_scene_document(doc);
  const genie::json& objects = doc["layers"][0]["objects"];
  const genie::json& wall = objects[0]["components"][0];
  EXPECT_EQ(wall["class"], "TileSpriteComponent");
  EXPECT_EQ(wall["fields"]["sort_per_tile"], true) << "per-tile walls keep their look";
  EXPECT_FALSE(wall["fields"].contains("ground_orientation"));
  // A volume map was never upright: it stays a tilemap.
  const genie::json& box = objects[1]["components"][0];
  EXPECT_EQ(box["class"], "TilemapComponent");
  EXPECT_FALSE(box["fields"].contains("ground_orientation"));

  auto sc = genie::from_scene_json(doc);
  ASSERT_TRUE(sc);
  int sprites = 0;
  sc->for_each_layer_ordered([&](bdg::bison::key_t, genie::layer& l) {
    l.for_each_component<genie::tilemap_component>("TilemapComponent"_key,
        [&](genie::object&, genie::tilemap_component& m) { sprites += m.tile_sprite() ? 1 : 0; });
  });
  EXPECT_EQ(sprites, 1);
}

TEST(UprightMigration, AnUprightPrefabLoadsAsATileSprite) {
  genie::register_engine_classes();
  genie::json doc = {{"genie_prefab", 1}, {"root", upright_map_object("Wall", false)}};
  auto obj = genie::from_prefab_json(doc);
  ASSERT_TRUE(obj);
  auto* map = dynamic_cast<genie::tilemap_component*>(obj->find_component("TilemapComponent"_key));
  ASSERT_NE(map, nullptr);
  EXPECT_TRUE(map->tile_sprite());
  EXPECT_TRUE(map->sort_per_tile());
}

// ── One space (spec/56_scene_grid/DESIGN.md 3.6) ──

namespace {

/// A scene document as an old planar scene saved it: a hero at (40, -48)
/// and a map with tiles at (2, 1) and (3, -1), with @p fields added.
genie::json planar_document(const genie::json& fields) {
  genie::register_engine_classes();
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto hero = genie::object::create("Hero");
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  pose->set_position(40.0f, -48.0f);
  hero->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
  auto map_obj = genie::object::create("Map");
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  map->set_tileset("tilesets/t.tileset");
  map->set_tiles({{2, 1}, {3, -1}}, {5, 6});
  map_obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  lyr->add_object("Hero"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(hero)});
  lyr->add_object("Map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map_obj)});
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  genie::json doc = genie::to_scene_json(*sc);
  for (const auto& [k, v] : fields.items())
    doc["fields"][k] = v;
  return doc;
}

genie::object* named(genie::scene& sc, const char* name) {
  genie::object* found = nullptr;
  sc.for_each_layer_ordered([&](bdg::bison::key_t, genie::layer& l) {
    l.for_each_descendant([&](genie::object& o) {
      if (o.get_as<std::string>("name"_key, "") == name)
        found = &o;
    });
  });
  return found;
}

} // namespace

TEST(OneSpace, APlanarTopDownSceneLoadsUnchangedInTheFloorPlane) {
  const genie::json doc = planar_document({{"space", "Planar"}, {"nav_mode", "Topdown"}});
  auto sc = genie::from_scene_json(doc);
  ASSERT_TRUE(sc);
  EXPECT_FALSE(sc->vertical_physics());
  EXPECT_EQ(sc->findField("space"_key), nullptr);
  EXPECT_EQ(sc->findField("nav_mode"_key), nullptr);
  auto* pose = dynamic_cast<genie::pose_component*>(named(*sc, "Hero")->find_component("PoseComponent"_key));
  EXPECT_FLOAT_EQ(pose->position().y, -48.0f);
  EXPECT_FLOAT_EQ(pose->z(), 0.0f);
  const genie::json saved = genie::to_scene_json(*sc);
  EXPECT_FALSE(saved["fields"].contains("space"));
  EXPECT_FALSE(saved["fields"].contains("nav_mode"));
}

TEST(OneSpace, APlanarSideScrollerLoadsInTheVerticalPlane) {
  const genie::json doc = planar_document({{"nav_mode", "Sideview"}});
  auto ts = dynamic::instantiate<genie::tileset_asset>("genie"_key, "TilesetAsset"_key);
  genie::tileset_definition def;
  def.atlas = "a.atlas";
  def.grid.tile_size = {16, 16};
  ts->set_definition(def);
  (*ts)["state"_key] = "loaded"_key;
  std::string asked;
  auto sc = genie::from_scene_json(doc, [&](const genie::tilemap_component& m) -> const genie::tileset_asset* {
    asked = m.get_as<std::string>("tileset"_key, "");
    return ts.get();
  });
  ASSERT_TRUE(sc);
  EXPECT_EQ(asked, "tilesets/t.tileset");
  EXPECT_TRUE(sc->vertical_physics());
  EXPECT_FLOAT_EQ(sc->cell_size(), 16.0f) << "the tile height";
  auto* pose = dynamic_cast<genie::pose_component*>(named(*sc, "Hero")->find_component("PoseComponent"_key));
  EXPECT_FLOAT_EQ(pose->position().x, 40.0f);
  EXPECT_FLOAT_EQ(pose->position().y, 0.0f);
  EXPECT_FLOAT_EQ(pose->z(), 48.0f);
  auto* map = dynamic_cast<genie::tilemap_component*>(named(*sc, "Map")->find_component("TilemapComponent"_key));
  ASSERT_TRUE(map->volume());
  EXPECT_EQ(map->get_tile({2, 0}, std::nullopt, {genie::tile_face::south, -2}), 5);
  EXPECT_EQ(map->get_tile({3, 0}, std::nullopt, {genie::tile_face::south, 0}), 6);
}

TEST(OneSpace, AVolumeSceneIsNotConvertedAgain) {
  const genie::json doc = planar_document({{"space", "Volume"}, {"nav_mode", "Sideview"}});
  auto sc = genie::from_scene_json(doc);
  ASSERT_TRUE(sc);
  EXPECT_FALSE(sc->vertical_physics());
  auto* pose = dynamic_cast<genie::pose_component*>(named(*sc, "Hero")->find_component("PoseComponent"_key));
  EXPECT_FLOAT_EQ(pose->position().y, -48.0f);
}
