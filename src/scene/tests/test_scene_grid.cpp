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
#include "src/scene/tilemap_component.hpp"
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
    (*sc)["space"_key] = "Volume"_key;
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

TEST_F(SceneGrid, PlanarSceneHasOneSlice) {
  auto sc = make_scene("Floor");
  (*sc)["space"_key] = "Planar"_key;
  EXPECT_EQ(sc->slice_of(add(0.0f, 400.0f, 7.0f)), 0);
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
