// MIT License © 2026 Binary Dice Games
// Tests for genie::nav_manager (spec/17_navigation/DESIGN.md).
// Mirrors test_physics_manager.cpp's PhysicsManagerTest fixture shape.
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/events/event_manager.hpp"
#include "src/navigation/nav_manager.hpp"
#include "src/physics/physics_manager.hpp"
#include "src/scene/block_shape.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/nav_blocking_component.hpp"
#include "src/scene/nav_terrain_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/rigidbody_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/server/genie_registry.hpp"

#include <context/context.hpp>

#include <algorithm>
#include <chrono>
#include <thread>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace bison = bdg::bison;

namespace {

struct NavManagerTest : public ::testing::Test {
  genie::event_manager_ptr events;
  genie::nav_manager_ptr nav;

  void SetUp() override {
    genie::register_engine_classes();
    events = genie::event_manager::instantiate();
    nav = genie::nav_manager::instantiate(events);
  }

  static std::shared_ptr<genie::object> make_object_with_pose(const std::string& name, float x, float y) {
    auto obj = genie::object::create(name);
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    pose->set_position(x, y);
    obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    return obj;
  }

  static void add_static_box(genie::object& obj, float width, float height) {
    auto rb = dynamic::instantiate<genie::rigidbody_component>("genie"_key, "RigidbodyComponent"_key);
    (*rb)["body_type"_key] = "Static"_key;
    (*rb)["width"_key] = width;
    (*rb)["height"_key] = height;
    obj.set_component("RigidbodyComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(rb)});
  }

  static void add_nav_terrain(genie::object& obj, float width, float height, float cost_multiplier) {
    auto nt = dynamic::instantiate<genie::nav_terrain_component>("genie"_key, "NavTerrainComponent"_key);
    (*nt)["width"_key] = width;
    (*nt)["height"_key] = height;
    (*nt)["cost_multiplier"_key] = cost_multiplier;
    obj.set_component("NavTerrainComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(nt)});
  }

  static std::shared_ptr<genie::nav_blocking_component> add_nav_blocking(genie::object& obj, float width,
                                                                          float height, bool blocking = true) {
    auto nb = dynamic::instantiate<genie::nav_blocking_component>("genie"_key, "NavBlockingComponent"_key);
    (*nb)["width"_key] = width;
    (*nb)["height"_key] = height;
    (*nb)["blocking"_key] = blocking;
    obj.set_component("NavBlockingComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(nb)});
    return nb;
  }

  static std::pair<genie::scene_ptr, std::shared_ptr<genie::layer>> make_scene() {
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    // The scene grid matches the test tilesets' tile size (spec/56_scene_grid).
    (*sc)["cell_size"_key] = 20.0f;
    sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    return {sc, lyr};
  }

  static float path_length(const std::vector<genie::vec2>& points) {
    float total = 0.0f;
    for (std::size_t i = 1; i < points.size(); ++i) {
      genie::vec2 d{points[i].x - points[i - 1].x, points[i].y - points[i - 1].y};
      total += std::sqrt(d.x * d.x + d.y * d.y);
    }
    return total;
  }
};

} // namespace

// ── construction / no-bake behavior ──────────────────────────────────────

TEST_F(NavManagerTest, ConstructionAndTickDoesNotThrowBeforeAnyBake) {
  auto [sc, lyr] = make_scene();
  EXPECT_NO_THROW(nav->tick(*sc));
  EXPECT_FALSE(nav->debug_is_baked(*sc));
  EXPECT_EQ(nav->debug_cell_count(*sc), 0u);
}

TEST_F(NavManagerTest, FindPathReturnsNulloptBeforeAnyBake) {
  auto [sc, lyr] = make_scene();
  EXPECT_FALSE(nav->find_path(*sc, {0.0f, 0.0f}, {10.0f, 10.0f}).has_value());
}

TEST_F(NavManagerTest, BakeWithNoGeometryLeavesTheSceneUnbaked) {
  auto [sc, lyr] = make_scene();
  nav->bake(*sc);
  EXPECT_FALSE(nav->debug_is_baked(*sc)) << "nothing to derive bounds from -- no static/terrain geometry exists";
}

// ── bake() rasterizes Static rigidbody_component geometry ───────────────

TEST_F(NavManagerTest, BakeMarksCellsInsideAStaticObstacleAsNotWalkable) {
  auto [sc, lyr] = make_scene();
  auto wall = make_object_with_pose("Wall", 0.0f, 0.0f);
  add_static_box(*wall, 20.0f, 20.0f);
  lyr->add_object("Wall"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(wall)});

  genie::nav_bake_params params;
  params.cell_size = 10.0f;
  nav->bake(*sc, params);

  ASSERT_TRUE(nav->debug_is_baked(*sc));
  EXPECT_GT(nav->debug_cell_count(*sc), 0u);
  EXPECT_FALSE(nav->debug_cell_walkable(*sc, {0.0f, 0.0f})) << "inside the 20x20 obstacle";
  EXPECT_TRUE(nav->debug_cell_walkable(*sc, {30.0f, 30.0f})) << "within the auto-derived bounds, outside the obstacle";
}

TEST_F(NavManagerTest, BakeBlocksOnlyTheSpriteColliderOfASpriteShapedBody) {
  auto sync_sess = std::make_shared<bdg::wish::sync_context>(
      std::in_place, std::make_unique<bdg::wish::context>(bison::key_t{3000U}));
  const auto resource_dir = bdg::wish::context_wlock{*sync_sess}->resource_dir;
  auto assets = genie::asset_manager::instantiate(resource_dir, sync_sess);
  genie::test::write_baked_atlas(resource_dir / "textures/crate.atlas", R"({"page_size": 64,
      "channels": {"albedo": 1}, "images": [{"name": "crate", "page": 0, "x": 0, "y": 0, "w": 32, "h": 32,
      "collider": {"shape": "box", "values": [8, 16, 16, 16]}}]})");
  nav->set_asset_manager(assets);

  auto [sc, lyr] = make_scene();
  auto crate = make_object_with_pose("Crate", 0.0f, 0.0f);
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  mesh->set_image("textures/crate.atlas#crate");
  (*mesh)["width"_key] = 64.0f;
  (*mesh)["height"_key] = 64.0f;
  (*mesh)["pivot"_key] = std::vector<float>{0.5f, 0.5f};
  crate->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
  add_static_box(*crate, 64.0f, 64.0f);
  auto* rb = dynamic_cast<genie::rigidbody_component*>(crate->find_component("RigidbodyComponent"_key));
  ASSERT_NE(rb, nullptr);
  (*rb)["shape"_key] = "Sprite"_key;
  lyr->add_object("Crate"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(crate)});

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (genie::rigidbody_collider(*crate, *rb, assets.get()).pending && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  ASSERT_FALSE(genie::rigidbody_collider(*crate, *rb, assets.get()).pending);

  genie::nav_bake_params params;
  params.cell_size = 4.0f;
  params.agent_radius = 0.0f;
  params.bounds_margin = 32.0f;
  nav->bake(*sc, params);

  ASSERT_TRUE(nav->debug_is_baked(*sc));
  EXPECT_FALSE(nav->debug_cell_walkable(*sc, {0.0f, 16.0f})) << "inside the image's collider";
  EXPECT_TRUE(nav->debug_cell_walkable(*sc, {0.0f, -16.0f})) << "in the 64x64 box, above the collider";
}

TEST_F(NavManagerTest, DynamicBodiesAreNeverBakedAsStaticBlockingGeometry) {
  auto [sc, lyr] = make_scene();
  auto dyn = make_object_with_pose("Dyn", 0.0f, 0.0f);
  auto rb = dynamic::instantiate<genie::rigidbody_component>("genie"_key, "RigidbodyComponent"_key);
  (*rb)["body_type"_key] = "Dynamic"_key;
  (*rb)["width"_key] = 20.0f;
  (*rb)["height"_key] = 20.0f;
  dyn->set_component("RigidbodyComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(rb)});
  lyr->add_object("Dyn"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(dyn)});
  // Give bake() *some* geometry to derive bounds from -- a Static wall well
  // off to the side, away from the Dynamic body's own footprint.
  auto wall = make_object_with_pose("Wall", 200.0f, 0.0f);
  add_static_box(*wall, 10.0f, 10.0f);
  lyr->add_object("Wall"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(wall)});

  genie::nav_bake_params params;
  params.cell_size = 10.0f;
  params.bounds_margin = 250.0f; // generous enough to still cover (0,0).
  nav->bake(*sc, params);

  ASSERT_TRUE(nav->debug_is_baked(*sc));
  EXPECT_TRUE(nav->debug_cell_walkable(*sc, {0.0f, 0.0f})) << "a Dynamic body must never bake as blocking";
}

// ── find_path() around static geometry ───────────────────────────────────

TEST_F(NavManagerTest, FindPathRoutesAroundAStaticObstacle) {
  auto [sc, lyr] = make_scene();
  auto wall = make_object_with_pose("Wall", 0.0f, 0.0f);
  add_static_box(*wall, 20.0f, 20.0f); // blocks x/y in [-10,10].
  lyr->add_object("Wall"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(wall)});

  genie::nav_bake_params params;
  params.cell_size = 5.0f;
  nav->bake(*sc, params);
  ASSERT_TRUE(nav->debug_is_baked(*sc));

  auto path = nav->find_path(*sc, {-30.0f, 0.0f}, {30.0f, 0.0f});
  ASSERT_TRUE(path.has_value());
  ASSERT_GE(path->size(), 2u);
  EXPECT_FLOAT_EQ((*path)[0].x, -30.0f);
  EXPECT_FLOAT_EQ((*path)[0].y, 0.0f);
  // No waypoint should land inside the obstacle's own footprint.
  for (const auto& p : *path)
    EXPECT_FALSE(p.x > -10.0f && p.x < 10.0f && p.y > -10.0f && p.y < 10.0f);
}

// ── nav_terrain_component cost zones ─────────────────────────────────────

TEST_F(NavManagerTest, NavTerrainComponentMakesFindPathPreferACheaperDetour) {
  auto [sc, lyr] = make_scene();
  // A wide, flat, fully open area (no blocking geometry at all) with a
  // costly strip directly between start and end -- give bake() something to
  // derive bounds from via a terrain zone itself, no obstacle needed.
  auto expensive = make_object_with_pose("Expensive", 0.0f, 0.0f);
  add_nav_terrain(*expensive, 10.0f, 100.0f, 25.0f); // a tall, narrow, costly strip at x in [-5,5].
  lyr->add_object("Expensive"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(expensive)});

  genie::nav_bake_params params;
  params.cell_size = 5.0f;
  params.bounds_margin = 60.0f;
  nav->bake(*sc, params);
  ASSERT_TRUE(nav->debug_is_baked(*sc));

  auto direct = nav->find_path(*sc, {-30.0f, 0.0f}, {30.0f, 0.0f});
  ASSERT_TRUE(direct.has_value());
  // A straight line through the strip is only 60 units long; going around
  // it (e.g. via y=+40) is well over 100 units geometrically -- if the
  // route were purely geometric (cost-blind), it would take the 60-unit
  // straight line. The strip's terrain_cost (25x) makes crossing it cost
  // roughly 25x its 10-unit width (~250) on top of the rest, far more than
  // detouring, so a genuinely cost-aware path stays well under that.
  EXPECT_LT(path_length(*direct), 150.0f);
}

// ── nav_blocking_component dynamic obstacles ─────────────────────────────

TEST_F(NavManagerTest, DynamicObstacleOnlyBlocksAfterTickNotImmediately) {
  auto [sc, lyr] = make_scene();
  auto ground = make_object_with_pose("Ground", 0.0f, 0.0f);
  add_static_box(*ground, 200.0f, 5.0f); // just enough geometry to derive bounds from.
  lyr->add_object("Ground"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(ground)});

  genie::nav_bake_params params;
  params.cell_size = 10.0f;
  params.bounds_margin = 100.0f;
  nav->bake(*sc, params);
  ASSERT_TRUE(nav->debug_is_baked(*sc));
  ASSERT_TRUE(nav->debug_cell_walkable(*sc, {0.0f, 50.0f}));

  auto door = make_object_with_pose("Door", 0.0f, 50.0f);
  add_nav_blocking(*door, 20.0f, 20.0f);
  lyr->add_object("Door"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(door)});

  // Not yet ticked -- the grid must be exactly what bake() produced.
  EXPECT_TRUE(nav->debug_cell_walkable(*sc, {0.0f, 50.0f}));
  EXPECT_FALSE(nav->debug_cell_dynamically_blocked(*sc, {0.0f, 50.0f}));

  nav->tick(*sc);
  EXPECT_FALSE(nav->debug_cell_walkable(*sc, {0.0f, 50.0f}));
  EXPECT_TRUE(nav->debug_cell_dynamically_blocked(*sc, {0.0f, 50.0f}));
}

TEST_F(NavManagerTest, TogglingBlockingFalseUnblocksOnTheNextTick) {
  auto [sc, lyr] = make_scene();
  auto ground = make_object_with_pose("Ground", 0.0f, 0.0f);
  add_static_box(*ground, 200.0f, 5.0f);
  lyr->add_object("Ground"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(ground)});

  genie::nav_bake_params params;
  params.cell_size = 10.0f;
  params.bounds_margin = 100.0f;
  nav->bake(*sc, params);

  auto door = make_object_with_pose("Door", 0.0f, 50.0f);
  auto nb = add_nav_blocking(*door, 20.0f, 20.0f, /*blocking=*/true);
  lyr->add_object("Door"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(door)});

  nav->tick(*sc);
  ASSERT_FALSE(nav->debug_cell_walkable(*sc, {0.0f, 50.0f}));

  (*nb)["blocking"_key] = false; // door opens.
  nav->tick(*sc);
  EXPECT_TRUE(nav->debug_cell_walkable(*sc, {0.0f, 50.0f}));
  EXPECT_FALSE(nav->debug_cell_dynamically_blocked(*sc, {0.0f, 50.0f}));
}

TEST_F(NavManagerTest, OverlappingObstaclesDoNotUnblockACellStillCoveredByTheOther) {
  auto [sc, lyr] = make_scene();
  auto ground = make_object_with_pose("Ground", 0.0f, 0.0f);
  add_static_box(*ground, 200.0f, 5.0f);
  lyr->add_object("Ground"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(ground)});

  genie::nav_bake_params params;
  params.cell_size = 10.0f;
  params.bounds_margin = 100.0f;
  nav->bake(*sc, params);

  auto a = make_object_with_pose("A", 0.0f, 50.0f);
  auto nb_a = add_nav_blocking(*a, 20.0f, 20.0f);
  lyr->add_object("A"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(a)});
  auto b = make_object_with_pose("B", 0.0f, 50.0f);
  add_nav_blocking(*b, 20.0f, 20.0f);
  lyr->add_object("B"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(b)});

  nav->tick(*sc);
  ASSERT_FALSE(nav->debug_cell_walkable(*sc, {0.0f, 50.0f}));

  (*nb_a)["blocking"_key] = false; // only A stops blocking -- B still covers the same cell.
  nav->tick(*sc);
  EXPECT_FALSE(nav->debug_cell_walkable(*sc, {0.0f, 50.0f})) << "B is still blocking this cell";
}

// ── "nav_grid_changed" event ──────────────────────────────────────────────

TEST_F(NavManagerTest, NavGridChangedFiresOnlyWhenTheDynamicOverlayActuallyChanges) {
  auto [sc, lyr] = make_scene();
  auto ground = make_object_with_pose("Ground", 0.0f, 0.0f);
  add_static_box(*ground, 200.0f, 5.0f);
  lyr->add_object("Ground"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(ground)});

  genie::nav_bake_params params;
  params.cell_size = 10.0f;
  params.bounds_margin = 100.0f;
  nav->bake(*sc, params);

  int fire_count = 0;
  events->subscribe("nav_grid_changed"_key, [&](const genie::event&) { ++fire_count; });

  nav->tick(*sc); // no obstacles yet -- overlay stays empty, nothing changes.
  EXPECT_EQ(fire_count, 0);

  auto door = make_object_with_pose("Door", 0.0f, 50.0f);
  add_nav_blocking(*door, 20.0f, 20.0f);
  lyr->add_object("Door"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(door)});

  nav->tick(*sc);
  EXPECT_EQ(fire_count, 1);

  nav->tick(*sc); // still blocking, nothing changed since last tick.
  EXPECT_EQ(fire_count, 1);
}

// ── Incremental obstacles (spec/59_main_loop_performance step 7) ──────────

TEST_F(NavManagerTest, StillObstacleIsRasterizedOnceAndMovingItUpdatesOnlyItsCells) {
  auto [sc, lyr] = make_scene();
  auto ground = make_object_with_pose("Ground", 0.0f, 0.0f);
  add_static_box(*ground, 200.0f, 5.0f);
  lyr->add_object("Ground"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(ground)});
  genie::nav_bake_params params;
  params.cell_size = 10.0f;
  params.bounds_margin = 100.0f;
  nav->bake(*sc, params);

  auto door = make_object_with_pose("Door", 0.0f, 50.0f);
  add_nav_blocking(*door, 20.0f, 20.0f);
  lyr->add_object("Door"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(door)});
  for (int i = 0; i < 5; ++i)
    nav->tick(*sc);
  EXPECT_EQ(nav->debug_obstacles_rasterized(*sc), 1u);
  ASSERT_FALSE(nav->debug_cell_walkable(*sc, {0.0f, 50.0f}));

  auto* pose = dynamic_cast<genie::pose_component*>(door->find_component("PoseComponent"_key));
  pose->set_position(-60.0f, 50.0f);
  nav->tick(*sc);
  EXPECT_EQ(nav->debug_obstacles_rasterized(*sc), 2u);
  EXPECT_TRUE(nav->debug_cell_walkable(*sc, {0.0f, 50.0f}));
  EXPECT_FALSE(nav->debug_cell_dynamically_blocked(*sc, {0.0f, 50.0f}));
  EXPECT_FALSE(nav->debug_cell_walkable(*sc, {-60.0f, 50.0f}));
}

// -- Polygons (spec/74_shapes/DESIGN.md section 4) ---------------------------

namespace {
/// @brief An L: the bar x 0..200, y 0..40, with a leg to y = 200 on its left.
const std::vector<float> kNavL{0, 0, 200, 0, 200, 40, 40, 40, 40, 200, 0, 200};
} // namespace

TEST_F(NavManagerTest, APolygonZoneCoversTheCellsInsideIt) {
  auto [sc, lyr] = make_scene();
  auto mud = make_object_with_pose("Mud", 0.0f, 0.0f);
  add_nav_terrain(*mud, 1, 1, 10.0f);
  auto& zone = *mud->find_component("NavTerrainComponent"_key);
  zone["shape"_key] = "Polygon"_key;
  zone["points"_key] = kNavL;
  lyr->add_object("Mud"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mud)});
  genie::nav_bake_params params;
  params.cell_size = 20.0f;
  params.agent_radius = 0.0f;
  params.bounds_margin = 60.0f;
  nav->bake(*sc, params);
  const auto path = nav->find_path(*sc, {100.0f, -30.0f}, {100.0f, 100.0f});
  ASSERT_TRUE(path.has_value());
  // Around the bar's right end: through it would be short, but costly.
  EXPECT_GT(path_length(*path), 200.0f);
}

TEST_F(NavManagerTest, APolygonObstacleIsAppliedAgainWhenItChanges) {
  auto [sc, lyr] = make_scene();
  auto base = make_object_with_pose("Base", 300.0f, 300.0f);
  add_static_box(*base, 20.0f, 20.0f);
  lyr->add_object("Base"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(base)});
  auto wall = make_object_with_pose("Wall", 0.0f, 0.0f);
  auto nb = add_nav_blocking(*wall, 1.0f, 1.0f);
  (*nb)["shape"_key] = "Polygon"_key;
  (*nb)["points"_key] = kNavL;
  lyr->add_object("Wall"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(wall)});
  genie::nav_bake_params params;
  params.cell_size = 20.0f;
  params.agent_radius = 0.0f;
  params.bounds_margin = 400.0f;
  nav->bake(*sc, params);
  nav->tick(*sc);
  EXPECT_FALSE(nav->debug_cell_walkable(*sc, {150.0f, 10.0f}));
  EXPECT_FALSE(nav->debug_cell_walkable(*sc, {10.0f, 150.0f}));
  EXPECT_TRUE(nav->debug_cell_walkable(*sc, {150.0f, 150.0f})) << "the notch";
  const auto once = nav->debug_obstacles_rasterized(*sc);
  nav->tick(*sc);
  EXPECT_EQ(nav->debug_obstacles_rasterized(*sc), once);
  (*nb)["points"_key] = std::vector<float>{0, 0, 200, 0, 200, 200};
  nav->tick(*sc);
  EXPECT_TRUE(nav->debug_cell_walkable(*sc, {10.0f, 150.0f}));
  EXPECT_FALSE(nav->debug_cell_walkable(*sc, {190.0f, 150.0f}));
  (*nb)["offset"_key] = std::vector<float>{100.0f, 0.0f};
  (*nb)["shape"_key] = "Box"_key;
  nav->tick(*sc);
  EXPECT_TRUE(nav->debug_cell_walkable(*sc, {190.0f, 150.0f}));
}

TEST_F(NavManagerTest, APolygonObstacleStandsInAVerticalScene) {
  auto [sc, lyr] = make_scene();
  (*sc)["physics_plane"_key] = "Vertical"_key;
  (*sc)["cell_size"_key] = 1.0f;
  auto ground = make_object_with_pose("Ground", 5.0f, 0.5f);
  add_static_box(*ground, 10.0f, 1.0f);
  ground->component_as<genie::pose_component>()->set_z(-0.5f);
  lyr->add_object("Ground"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(ground)});
  auto wall = make_object_with_pose("Wall", 4.0f, 0.5f);
  auto nb = add_nav_blocking(*wall, 1.0f, 1.0f);
  (*nb)["shape"_key] = "Polygon"_key;
  (*nb)["points"_key] = std::vector<float>{0, 0, 2, 0, 2, -4, 0, -4}; // 4 high
  lyr->add_object("Wall"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(wall)});
  genie::nav_bake_params params = genie::nav_bake_params_from_scene(*sc);
  params.cell_size = 1.0f;
  params.agent_radius = 0.0f;
  params.bounds_margin = 6.0f;
  nav->bake(*sc, params);
  EXPECT_TRUE(nav->debug_cell_walkable(*sc, {4.5f, -3.5f}, 0.5f));
  nav->tick(*sc);
  EXPECT_FALSE(nav->debug_cell_walkable(*sc, {4.5f, -3.5f}, 0.5f)) << "up in it";
  EXPECT_TRUE(nav->debug_cell_walkable(*sc, {4.5f, -4.5f}, 0.5f)) << "above it";
  EXPECT_TRUE(nav->debug_cell_walkable(*sc, {6.5f, -0.5f}, 0.5f)) << "beside it";
}

TEST_F(NavManagerTest, RepeatedPathQueriesHitTheCacheUntilTheGridChanges) {
  auto [sc, lyr] = make_scene();
  auto ground = make_object_with_pose("Ground", 0.0f, 0.0f);
  add_static_box(*ground, 200.0f, 5.0f);
  lyr->add_object("Ground"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(ground)});
  genie::nav_bake_params params;
  params.cell_size = 10.0f;
  params.bounds_margin = 100.0f;
  nav->bake(*sc, params);

  const genie::vec2 from{-150.0f, 60.0f}, to{150.0f, 63.0f};
  auto first = nav->find_path(*sc, from, to);
  ASSERT_TRUE(first.has_value());
  EXPECT_EQ(nav->debug_path_cache_hits(*sc), 0u);
  auto second = nav->find_path(*sc, from, to);
  EXPECT_EQ(nav->debug_path_cache_hits(*sc), 1u);
  ASSERT_TRUE(second.has_value());
  ASSERT_EQ(second->size(), first->size());
  // The waypoints end at the exact requested points.
  EXPECT_EQ(second->front(), from);
  EXPECT_EQ(second->back(), to);

  // A different point in the same cell is a different query.
  nav->find_path(*sc, {from.x + 1.0f, from.y}, to);
  EXPECT_EQ(nav->debug_path_cache_hits(*sc), 1u);

  // An obstacle changes the grid: the remembered path is not reused.
  auto door = make_object_with_pose("Door", 0.0f, 60.0f);
  add_nav_blocking(*door, 20.0f, 60.0f);
  lyr->add_object("Door"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(door)});
  nav->tick(*sc);
  auto around = nav->find_path(*sc, from, to);
  EXPECT_EQ(nav->debug_path_cache_hits(*sc), 1u);
  ASSERT_TRUE(around.has_value());
  EXPECT_GT(around->size(), 2u) << "the new path bends around the obstacle";
}

TEST_F(NavManagerTest, NavGridChangedCarriesTheChangedBounds) {
  auto [sc, lyr] = make_scene();
  auto ground = make_object_with_pose("Ground", 0.0f, 0.0f);
  add_static_box(*ground, 200.0f, 5.0f);
  lyr->add_object("Ground"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(ground)});
  genie::nav_bake_params params;
  params.cell_size = 10.0f;
  params.bounds_margin = 100.0f;
  nav->bake(*sc, params);

  genie::rect changed{};
  int fire_count = 0;
  events->subscribe("nav_grid_changed"_key, [&](const genie::event& e) {
    ++fire_count;
    ASSERT_TRUE(e.params);
    changed = {{e.params->get_as<float>("min_x"_key, 0.0f), e.params->get_as<float>("min_y"_key, 0.0f)},
        {e.params->get_as<float>("max_x"_key, 0.0f), e.params->get_as<float>("max_y"_key, 0.0f)}};
  });
  auto door = make_object_with_pose("Door", 0.0f, 50.0f);
  add_nav_blocking(*door, 20.0f, 20.0f);
  lyr->add_object("Door"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(door)});
  nav->tick(*sc);
  ASSERT_EQ(fire_count, 1);
  // The door covers x and y within 10 of (0, 50): cells -10..10 and 40..60.
  EXPECT_LE(changed.min.x, -10.0f);
  EXPECT_GE(changed.max.x, 10.0f);
  EXPECT_LE(changed.min.y, 40.0f);
  EXPECT_GE(changed.max.y, 60.0f);
  EXPECT_GE(changed.min.x, -20.0f);
  EXPECT_LE(changed.max.x, 20.0f);
}

// ── agent_radius dilation ─────────────────────────────────────────────────

TEST_F(NavManagerTest, AgentRadiusGrowsBlockedCellsOutward) {
  auto [sc, lyr] = make_scene();
  auto wall = make_object_with_pose("Wall", 0.0f, 0.0f);
  add_static_box(*wall, 10.0f, 10.0f); // blocks x/y in [-5,5] -- one 10-unit cell.
  lyr->add_object("Wall"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(wall)});

  genie::nav_bake_params params;
  params.cell_size = 10.0f;
  params.agent_radius = 10.0f; // pads the blocked cell out by one more cell in every direction.
  nav->bake(*sc, params);

  ASSERT_TRUE(nav->debug_is_baked(*sc));
  EXPECT_FALSE(nav->debug_cell_walkable(*sc, {0.0f, 0.0f}));
  EXPECT_FALSE(nav->debug_cell_walkable(*sc, {15.0f, 0.0f})) << "one cell over, should be dilated blocked too";
}

// ── nav_bake_params_from_scene() ─────────────────────────────────────────

TEST_F(NavManagerTest, BakeParamsFromSceneReadsPersistedFields) {
  auto [sc, lyr] = make_scene();
  (*sc)["nav_grid_cell_size"_key] = 8.0f;
  (*sc)["physics_plane"_key] = "Vertical"_key; // navigation follows the plane
  (*sc)["nav_jump_height"_key] = 3.0f;
  (*sc)["nav_jump_distance"_key] = 4.0f;
  (*sc)["nav_agent_radius"_key] = 1.5f;
  (*sc)["nav_bounds_margin"_key] = 20.0f;

  genie::nav_bake_params params = genie::nav_bake_params_from_scene(*sc);
  EXPECT_FLOAT_EQ(params.cell_size, 8.0f);
  EXPECT_EQ(params.mode, genie::nav_mode::sideview);
  EXPECT_FLOAT_EQ(params.jump_height, 3.0f);
  EXPECT_FLOAT_EQ(params.jump_distance, 4.0f);
  EXPECT_FLOAT_EQ(params.agent_radius, 1.5f);
  EXPECT_FLOAT_EQ(params.bounds_margin, 20.0f);
}

TEST_F(NavManagerTest, BakeParamsFromSceneDefaultsToTopdownInTheFloorPlane) {
  auto [sc, lyr] = make_scene();
  genie::nav_bake_params params = genie::nav_bake_params_from_scene(*sc);
  EXPECT_EQ(params.mode, genie::nav_mode::topdown);
}

// ── end-to-end vertical-plane bake driven entirely by scene fields ────────

TEST_F(NavManagerTest, BakeUsingSceneFieldsProducesAJumpableSideviewGrid) {
  auto [sc, lyr] = make_scene();
  (*sc)["physics_plane"_key] = "Vertical"_key;
  (*sc)["nav_grid_cell_size"_key] = 10.0f;
  (*sc)["nav_jump_height"_key] = 5.0f;
  (*sc)["nav_jump_distance"_key] = 30.0f;
  (*sc)["nav_bounds_margin"_key] = 20.0f;

  // Two separate ground platforms with a gap between them -- a Topdown bake
  // (or Sideview with too-small jump params) could never path across; a
  // Sideview bake with enough jump reach can.
  auto platform_a = make_object_with_pose("PlatformA", -30.0f, 0.0f);
  add_static_box(*platform_a, 40.0f, 10.0f); // spans x in [-50,-10].
  lyr->add_object("PlatformA"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(platform_a)});
  auto platform_b = make_object_with_pose("PlatformB", 30.0f, 0.0f);
  add_static_box(*platform_b, 40.0f, 10.0f); // spans x in [10,50].
  lyr->add_object("PlatformB"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(platform_b)});

  nav->bake(*sc, genie::nav_bake_params_from_scene(*sc));
  ASSERT_TRUE(nav->debug_is_baked(*sc));

  // Standable ground is the cell row directly above each platform's top
  // surface (platforms are centered at height 0 with half-height 5, so their
  // top surface is plane y = -5, the plane being (x, -height); standable
  // cells sit in the row just above that).
  auto path = nav->find_path(*sc, {-30.0f, -10.0f}, {30.0f, -10.0f});
  ASSERT_TRUE(path.has_value());
  EXPECT_GE(path->size(), 2u);
}

// Drives bake()/find_path() purely through dynamic::call() -- the same
// generic path RMI and MCP use -- rather than
// nav_manager's own typed C++ API (spec/18_architecture_migration/PLAN.md step
// 7).
TEST_F(NavManagerTest, BakeAndFindPathReachableViaGenericBisonDispatch) {
  auto [sc, lyr] = make_scene();
  (*sc)["nav_grid_cell_size"_key] = 10.0f;
  auto ground = make_object_with_pose("Ground", 0.0f, 50.0f);
  add_static_box(*ground, 200.0f, 20.0f);
  lyr->add_object("Ground"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(ground)});

  dynamic& nav_dyn = static_cast<dynamic&>(*nav);

  dynamic bake_params;
  bake_params["scene"_key] = std::static_pointer_cast<dynamic>(sc);
  nav_dyn.call("bake"_key, bake_params);
  ASSERT_TRUE(nav->debug_is_baked(*sc));

  dynamic find_params;
  find_params["scene"_key] = std::static_pointer_cast<dynamic>(sc);
  find_params["start_x"_key] = -40.0f;
  find_params["start_y"_key] = 30.0f;
  find_params["end_x"_key] = 40.0f;
  find_params["end_y"_key] = 30.0f;
  dynamic result = nav_dyn.call("find_path"_key, find_params);
  EXPECT_TRUE(result.get_as<bool>("found"_key, false));
}

// ── Tilemaps (spec/30_tilemaps step 12) ──────────────────────────────────────

namespace {

/// Tiles: 1 Full, 2 None, 3 RampRight, 4 None with nav_cost 25.
std::shared_ptr<genie::tileset_asset> nav_tileset() {
  genie::tileset_definition def;
  def.atlas = "a.atlas";
  def.grid.tile_size = {20, 20};
  auto add = [&](int32_t id, const char* collision, float cost = 1.0f) {
    genie::tile_def t;
    t.id = id;
    t.image = "t";
    t.properties["collision"] = std::string{collision};
    if (cost != 1.0f)
      t.properties["nav_cost"] = cost;
    def.tiles.push_back(t);
  };
  add(1, "Full");
  add(2, "None");
  add(3, "RampRight");
  add(4, "None", 25.0f);
  // Building 5: 2 x 4 cells and two levels.
  genie::tile_group house;
  house.id = 1;
  house.name = "house";
  house.kind = genie::tile_group_kind::Building;
  house.box = {2, 4, 2};
  house.variants = {{5}};
  def.groups.push_back(house);
  genie::tile_def look;
  look.id = 5;
  look.group = 1;
  def.tiles.push_back(look);
  def.next_group_id = 2;
  def.next_tile_id = 6;
  auto ts = dynamic::instantiate<genie::tileset_asset>("genie"_key, "TilesetAsset"_key);
  ts->set_definition(def);
  (*ts)["state"_key] = "loaded"_key;
  return ts;
}

std::shared_ptr<genie::tilemap_component> add_tilemap(genie::layer& lyr, std::shared_ptr<genie::tileset_asset> ts) {
  auto obj = genie::object::create("Map");
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  lyr.add_object("Map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  map->use_assets(ts, nullptr);
  return map;
}

/// Fills cells x in [x0, x1], y in [y0, y1] with @p id.
void fill(genie::tilemap_component& map, int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t id) {
  std::vector<genie::tile_coord> cells;
  for (int32_t y = y0; y <= y1; ++y)
    for (int32_t x = x0; x <= x1; ++x)
      cells.push_back({x, y});
  map.set_tiles(cells, std::vector<int32_t>(cells.size(), id));
}

} // namespace

TEST_F(NavManagerTest, BakeBlocksFullTiles) {
  auto [sc, lyr] = make_scene();
  auto map = add_tilemap(*lyr, nav_tileset());
  fill(*map, 0, 0, 3, 0, 2);
  map->set_tiles({{0, 0}}, {1});
  genie::nav_bake_params params;
  params.cell_size = 5.0f;
  nav->bake(*sc, params);
  ASSERT_TRUE(nav->debug_is_baked(*sc));
  EXPECT_FALSE(nav->debug_cell_walkable(*sc, {10.0f, 10.0f}));
  EXPECT_TRUE(nav->debug_cell_walkable(*sc, {50.0f, 10.0f}));
}

TEST_F(NavManagerTest, BakeBlocksRampTiles) {
  auto [sc, lyr] = make_scene();
  auto map = add_tilemap(*lyr, nav_tileset());
  fill(*map, 0, 0, 2, 0, 2);
  map->set_tiles({{0, 0}}, {3});  // solid below the diagonal from (0, 20) to (20, 0)
  genie::nav_bake_params params;
  params.cell_size = 2.0f;
  nav->bake(*sc, params);
  EXPECT_FALSE(nav->debug_cell_walkable(*sc, {17.0f, 17.0f}));
  EXPECT_TRUE(nav->debug_cell_walkable(*sc, {3.0f, 3.0f}));  // above the slope
}

TEST_F(NavManagerTest, BakeAppliesTileNavCost) {
  auto [sc, lyr] = make_scene();
  auto map = add_tilemap(*lyr, nav_tileset());
  // A costly strip at x in [0, 20], y in [-60, 60], in an open field.
  fill(*map, -4, -4, 4, 3, 2);
  fill(*map, 0, -3, 0, 2, 4);
  genie::nav_bake_params params;
  params.cell_size = 5.0f;
  params.bounds_margin = 60.0f;
  nav->bake(*sc, params);
  auto path = nav->find_path(*sc, {-40.0f, 0.0f}, {60.0f, 0.0f});
  ASSERT_TRUE(path.has_value());
  bool detoured = false;
  for (const auto& p : *path)
    detoured = detoured || std::abs(p.y) > 55.0f;
  EXPECT_TRUE(detoured) << "crossing the 25x strip costs more than going around it";
}

TEST_F(NavManagerTest, PathAvoidsTileWall) {
  auto [sc, lyr] = make_scene();
  auto map = add_tilemap(*lyr, nav_tileset());
  fill(*map, -3, -3, 3, 3, 2);
  fill(*map, 0, -2, 0, 2, 1);  // a wall at x in [0, 20], y in [-40, 60]
  genie::nav_bake_params params;
  params.cell_size = 5.0f;
  params.bounds_margin = 40.0f;
  nav->bake(*sc, params);
  auto path = nav->find_path(*sc, {-40.0f, 10.0f}, {60.0f, 10.0f});
  ASSERT_TRUE(path.has_value());
  for (const auto& p : *path)
    EXPECT_FALSE(p.x > 0.0f && p.x < 20.0f && p.y > -40.0f && p.y < 60.0f) << p.x << "," << p.y;
}

TEST_F(NavManagerTest, PathGoesRoundABuilding) {
  auto [sc, lyr] = make_scene();
  auto map = add_tilemap(*lyr, nav_tileset());
  fill(*map, -3, -3, 3, 3, 2);
  // Turned: 4 x 2 cells, at x in [-40, 40], y in [0, 40].
  map->set_tiles({{-2, 0}}, {5}, std::nullopt, {genie::tile_face::building_west, 0});
  genie::nav_bake_params params;
  params.cell_size = 5.0f;
  params.bounds_margin = 40.0f;
  nav->bake(*sc, params);
  EXPECT_FALSE(nav->debug_cell_walkable(*sc, {0.0f, 20.0f}));
  const auto path = nav->find_path(*sc, {0.0f, -20.0f}, {0.0f, 60.0f});
  ASSERT_TRUE(path.has_value());
  bool round = false;
  for (const auto& p : *path) {
    EXPECT_FALSE(p.x > -40.0f && p.x < 40.0f && p.y > 0.0f && p.y < 40.0f) << p.x << "," << p.y;
    round = round || std::abs(p.x) > 40.0f;
  }
  EXPECT_TRUE(round);
}

// -- Tile walls (spec/53_view_directions/DESIGN.md section 3.7) --------------

namespace {

/// A volume map of 20-unit cells with an X wall on the line y = 20 from
/// x = @p x0 to @p x1 cells, leaving @p door empty.
std::shared_ptr<genie::tilemap_component> add_wall_map(genie::layer& lyr, int32_t x0, int32_t x1,
    std::optional<int32_t> door = std::nullopt) {
  auto map = add_tilemap(lyr, nav_tileset());
  std::vector<genie::tile_coord> cells;
  for (int32_t x = x0; x <= x1; ++x)
    if (x != door)
      cells.push_back({x, 0});
  map->set_tiles(cells, std::vector<int32_t>(cells.size(), 1), std::nullopt, {genie::tile_face::south, 0});
  return map;
}

genie::nav_bake_params wall_params() {
  genie::nav_bake_params params;
  params.cell_size = 5.0f;
  params.agent_radius = 4.0f;
  params.bounds_margin = 60.0f;
  return params;
}

} // namespace

TEST_F(NavManagerTest, ThinWallBlocksStepsNotWholeCells) {
  auto [sc, lyr] = make_scene();
  auto map = add_wall_map(*lyr, -3, 3);
  nav->bake(*sc, wall_params());
  EXPECT_TRUE(nav->debug_cell_walkable(*sc, {10.0f, 7.0f}));
  EXPECT_TRUE(nav->debug_cell_walkable(*sc, {10.0f, 33.0f}));
  EXPECT_FALSE(nav->debug_cell_walkable(*sc, {10.0f, 19.0f}));
  auto path = nav->find_path(*sc, {10.0f, 2.0f}, {10.0f, 40.0f});
  ASSERT_TRUE(path.has_value());
  bool round_the_end = false;
  for (const auto& p : *path)
    round_the_end = round_the_end || p.x < -60.0f || p.x > 80.0f;
  EXPECT_TRUE(round_the_end);
}

TEST_F(NavManagerTest, PathPassesThroughADoorway) {
  auto [sc, lyr] = make_scene();
  auto map = add_wall_map(*lyr, -8, 8, 0); // a 20-unit door at x in [0, 20]
  nav->bake(*sc, wall_params());
  auto path = nav->find_path(*sc, {50.0f, 2.0f}, {50.0f, 40.0f});
  ASSERT_TRUE(path.has_value());
  float max_x = 0.0f, min_x = 100.0f;
  for (size_t i = 1; i < path->size(); ++i) {
    const genie::vec2 a = (*path)[i - 1], b = (*path)[i];
    if ((a.y - 20.0f) * (b.y - 20.0f) > 0.0f)
      continue;
    const float x = a.x + (b.x - a.x) * (20.0f - a.y) / (b.y - a.y);
    min_x = std::min(min_x, x);
    max_x = std::max(max_x, x);
  }
  EXPECT_GT(min_x, 0.0f);
  EXPECT_LT(max_x, 20.0f);
}

// -- Vertical-plane navigation (spec/55_side_view/DESIGN.md section 3.5) -----

TEST_F(NavManagerTest, VerticalSceneBakesAJumpableGridForEachDepthRow) {
  auto [sc, lyr] = make_scene();
  (*sc)["physics_plane"_key] = "Vertical"_key;
  (*sc)["cell_size"_key] = 1.0f;
  // Ground in depth row 0 only: two platforms of static boxes with a gap.
  for (int x : {0, 1, 2, 5, 6, 7}) {
    auto ground = make_object_with_pose("G" + std::to_string(x), x + 0.5f, 0.5f);
    add_static_box(*ground, 1.0f, 1.0f);
    auto* pose = dynamic_cast<genie::pose_component*>(ground->find_component("PoseComponent"_key));
    pose->set_z(-0.5f); // its top is at height 0
    lyr->add_object(bison::key_t{"G" + std::to_string(x)},
        dynamic_ptr{std::static_pointer_cast<dynamic>(ground)});
  }

  genie::nav_bake_params params = genie::nav_bake_params_from_scene(*sc);
  EXPECT_EQ(params.mode, genie::nav_mode::sideview);
  params.cell_size = 1.0f;
  params.jump_height = 2.0f;
  params.jump_distance = 3.0f;
  params.agent_radius = 0.0f;
  params.bounds_margin = 3.0f;
  nav->bake(*sc, params);

  // Standing just above the ground is (x, -height).
  const auto path = nav->find_path(*sc, {0.5f, -0.5f}, {7.5f, -0.5f}, false, 0.5f);
  ASSERT_TRUE(path.has_value());
  EXPECT_FALSE(nav->debug_cell_walkable(*sc, {1.5f, 0.5f}, 0.5f)); // ground
  EXPECT_FALSE(nav->find_path(*sc, {0.5f, -0.5f}, {7.5f, -0.5f}, false, 4.5f).has_value()) << "another row";
}

// -- Levels and ramps (spec/54_tilemap_levels/DESIGN.md section 3.5) ---------

TEST_F(NavManagerTest, PathsClimbPaintedRampsToRaisedFloors) {
  auto [sc, lyr] = make_scene();
  auto map = add_tilemap(*lyr, nav_tileset());
  fill(*map, 0, 0, 9, 4, 2); // the ground, 20-unit cells
  std::vector<genie::tile_coord> platform;
  for (int32_t y = 0; y <= 4; ++y)
    for (int32_t x = 6; x <= 9; ++x)
      platform.push_back({x, y});
  map->set_tiles(platform, std::vector<int32_t>(platform.size(), 2), std::nullopt, {genie::tile_face::floor, 1});
  genie::nav_bake_params params;
  params.cell_size = 10.0f;
  nav->bake(*sc, params);
  // A straight walk on one level needs no waypoints in between.
  const auto flat = nav->find_path_3d(*sc, {{10.0f, 50.0f}, 0}, {{110.0f, 50.0f}, 0});
  ASSERT_TRUE(flat.has_value());
  EXPECT_EQ(flat->size(), 2u);
  // Without a ramp the platform is out of reach.
  EXPECT_FALSE(nav->find_path_3d(*sc, {{10.0f, 50.0f}, 0}, {{170.0f, 50.0f}, 1}).has_value());

  map->set_tiles({{3, 2}, {4, 2}, {5, 2}}, {2, 2, 2}, std::nullopt, {genie::tile_face::ramp_east, 0});
  nav->bake(*sc, params);
  const auto path = nav->find_path_3d(*sc, {{10.0f, 50.0f}, 0}, {{170.0f, 50.0f}, 1});
  ASSERT_TRUE(path.has_value());
  EXPECT_EQ(path->front().level, 0);
  EXPECT_EQ(path->back().level, 1);
  for (std::size_t i = 1; i < path->size(); ++i) {
    if ((*path)[i].level == (*path)[i - 1].level)
      continue;
    // The climb leaves the ramp's top end (x in [100, 120]) eastward.
    EXPECT_GT((*path)[i - 1].point.x, 100.0f);
    EXPECT_LT((*path)[i - 1].point.x, 120.0f);
    EXPECT_GT((*path)[i].point.x, 120.0f);
  }
}

TEST_F(NavManagerTest, PathsClimbStairsOntoBlocksAndGoAroundTheRest) {
  auto [sc, lyr] = make_scene();
  (*sc)["cell_size"_key] = 20.0f;
  auto map = add_tilemap(*lyr, nav_tileset());
  fill(*map, 0, 0, 9, 4, 2); // the ground, 20-unit cells
  const auto put = [&](const std::vector<genie::tile_coord>& cells, const char* shape, uint8_t turns = 0) {
    map->set_blocks(cells, 0, {*genie::parse_block_shape(shape), turns, false, {}, 1});
  };
  std::vector<genie::tile_coord> hill;
  for (int32_t y = 0; y <= 4; ++y)
    for (int32_t x = 6; x <= 9; ++x)
      hill.push_back({x, y});
  put(hill, "cube");
  put({{2, 0}, {2, 1}, {2, 2}, {2, 3}}, "cylinder");
  genie::nav_bake_params params;
  params.cell_size = 10.0f;
  params.agent_radius = 0.0f;
  nav->bake(*sc, params);
  EXPECT_FALSE(nav->find_path_3d(*sc, {{10.0f, 50.0f}, 0}, {{170.0f, 50.0f}, 1}).has_value());
  const auto around = nav->find_path_3d(*sc, {{10.0f, 30.0f}, 0}, {{90.0f, 30.0f}, 0});
  ASSERT_TRUE(around.has_value());
  EXPECT_GT(around->size(), 2u) << "around the columns";
  put({{5, 2}}, "stairs", genie::ramp_turns_of(genie::tile_face::ramp_east));
  nav->bake(*sc, params);
  const auto up = nav->find_path_3d(*sc, {{90.0f, 50.0f}, 0}, {{170.0f, 50.0f}, 1});
  ASSERT_TRUE(up.has_value());
  EXPECT_EQ(up->back().level, 1);
}

TEST_F(NavManagerTest, PathsClimbARampOfTwoHalfWedges) {
  auto [sc, lyr] = make_scene();
  (*sc)["cell_size"_key] = 20.0f;
  auto map = add_tilemap(*lyr, nav_tileset());
  fill(*map, 0, 0, 9, 4, 2); // the ground, 20-unit cells
  const uint8_t east = genie::ramp_turns_of(genie::tile_face::ramp_east);
  const auto put = [&](const std::vector<genie::tile_coord>& cells, const char* shape, uint8_t turns = 0) {
    map->set_blocks(cells, 0, {*genie::parse_block_shape(shape), turns, false, {}, 1});
  };
  std::vector<genie::tile_coord> hill;
  for (int32_t y = 0; y <= 4; ++y)
    for (int32_t x = 6; x <= 9; ++x)
      hill.push_back({x, y});
  put(hill, "cube");
  genie::nav_bake_params params;
  params.cell_size = 10.0f;
  params.agent_radius = 0.0f;
  const auto climbs = [&] {
    nav->bake(*sc, params);
    return nav->find_path_3d(*sc, {{10.0f, 50.0f}, 0}, {{170.0f, 50.0f}, 1}).has_value();
  };

  put({{5, 2}}, "wedge_high", east);
  EXPECT_FALSE(climbs()) << "nothing leads up to the high half";
  put({{4, 2}}, "wedge_low", genie::ramp_turns_of(genie::tile_face::ramp_west));
  EXPECT_FALSE(climbs()) << "the low half rises the other way";
  put({{4, 2}}, "wedge_low", east);
  EXPECT_TRUE(climbs());
  const auto down = nav->find_path_3d(*sc, {{170.0f, 50.0f}, 1}, {{10.0f, 50.0f}, 0});
  ASSERT_TRUE(down.has_value());
  EXPECT_EQ(down->back().level, 0);
  put({{5, 2}}, "wedge_low", east);
  EXPECT_FALSE(climbs()) << "half a level below the edge";
}

TEST_F(NavManagerTest, TheAgentRadiusKeepsARampOpenButNarrowsIt) {
  auto [sc, lyr] = make_scene();
  (*sc)["cell_size"_key] = 20.0f;
  auto map = add_tilemap(*lyr, nav_tileset());
  fill(*map, 0, 0, 9, 4, 2); // the ground, 20-unit cells
  const auto put = [&](const std::vector<genie::tile_coord>& cells, const char* shape, uint8_t turns = 0) {
    map->set_blocks(cells, 0, {*genie::parse_block_shape(shape), turns, false, {}, 1});
  };
  std::vector<genie::tile_coord> hill;
  for (int32_t y = 0; y <= 4; ++y)
    for (int32_t x = 6; x <= 9; ++x)
      hill.push_back({x, y});
  put(hill, "cube");
  put({{5, 2}}, "wedge", genie::ramp_turns_of(genie::tile_face::ramp_east));
  genie::nav_bake_params params;
  params.cell_size = 5.0f;
  params.agent_radius = 5.0f;
  const auto climbs = [&] {
    nav->bake(*sc, params);
    return nav->find_path_3d(*sc, {{10.0f, 50.0f}, 0}, {{170.0f, 50.0f}, 1}).has_value();
  };
  EXPECT_TRUE(climbs()) << "the wall it leads onto does not close the ramp";
  EXPECT_FALSE(nav->debug_cell_walkable(*sc, {117.0f, 33.0f})) << "beside the ramp the wall keeps its margin";

  // Walls along both sides take their margin from the ramp.
  put({{5, 1}, {5, 3}}, "cube");
  EXPECT_TRUE(climbs());
  EXPECT_FALSE(nav->debug_cell_walkable(*sc, {102.0f, 42.0f}));
  EXPECT_TRUE(nav->debug_cell_walkable(*sc, {102.0f, 48.0f}));
  params.agent_radius = 10.0f;
  EXPECT_FALSE(climbs()) << "too wide an agent for the passage";
}

TEST_F(NavManagerTest, ObstaclesWallsAndDropsActOnTheirOwnLevel) {
  auto [sc, lyr] = make_scene();
  (*sc)["cell_size"_key] = 20.0f;
  auto map = add_tilemap(*lyr, nav_tileset());
  fill(*map, 0, 0, 9, 4, 2); // the ground, 20-unit cells
  std::vector<genie::tile_coord> platform;
  for (int32_t y = 0; y <= 4; ++y)
    for (int32_t x = 5; x <= 9; ++x)
      platform.push_back({x, y});
  map->set_tiles(platform, std::vector<int32_t>(platform.size(), 2), std::nullopt, {genie::tile_face::floor, 1});
  // A wall across the platform on level 1, x = 7, with a gap at row 4.
  map->set_tiles({{7, 0}, {7, 1}, {7, 2}, {7, 3}}, {1, 1, 1, 1}, std::nullopt, {genie::tile_face::west, 1});
  // A crate on level 0 at cell (2, 2).
  auto crate = genie::object::create("Crate");
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  pose->set_position(50.0f, 50.0f);
  crate->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
  auto rb = dynamic::instantiate<genie::rigidbody_component>("genie"_key, "RigidbodyComponent"_key);
  (*rb)["width"_key] = 15.0f;
  (*rb)["height"_key] = 15.0f;
  crate->set_component("RigidbodyComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(rb)});
  lyr->add_object("Crate"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(crate)});
  genie::nav_bake_params params;
  params.cell_size = 10.0f;
  params.agent_radius = 0.0f;
  nav->bake(*sc, params);

  EXPECT_FALSE(nav->debug_cell_walkable(*sc, {50.0f, 50.0f})) << "the crate blocks level 0";
  // The level-1 path from x = 6 to x = 8 goes round the wall through row 4.
  const auto around = nav->find_path_3d(*sc, {{125.0f, 15.0f}, 1}, {{165.0f, 15.0f}, 1});
  ASSERT_TRUE(around.has_value());
  EXPECT_TRUE(std::any_of(around->begin(), around->end(), [](const genie::nav_point& p) { return p.point.y > 80.0f; }));
  // On level 0 the wall is not there: straight under it.
  const auto under = nav->find_path_3d(*sc, {{125.0f, 15.0f}, 0}, {{165.0f, 15.0f}, 0});
  ASSERT_TRUE(under.has_value());
  EXPECT_EQ(under->size(), 2u);
  // Off the platform's edge only with drops; flying back up works.
  EXPECT_FALSE(nav->find_path_3d(*sc, {{125.0f, 50.0f}, 1}, {{15.0f, 50.0f}, 0}).has_value());
  EXPECT_TRUE(nav->find_path_3d(*sc, {{125.0f, 50.0f}, 1}, {{15.0f, 50.0f}, 0}, false, true).has_value());
  const auto flight = nav->find_path_3d(*sc, {{15.0f, 50.0f}, 0}, {{125.0f, 50.0f}, 1}, true);
  ASSERT_TRUE(flight.has_value());
  EXPECT_EQ(flight->back().level, 1);
}

// ── Asynchronous paths (spec/59_main_loop_performance DESIGN 5.7) ────────

namespace {

using genie::nav_point;
using genie::path_result;

} // namespace

class NavAsyncTest : public NavManagerTest {
 protected:
  /// A baked open field 300 wide; obstacles go in later.
  std::pair<std::shared_ptr<genie::scene>, std::shared_ptr<genie::layer>> baked_field() {
    auto [sc, lyr] = make_scene();
    auto ground = make_object_with_pose("Ground", 0.0f, 0.0f);
    add_static_box(*ground, 200.0f, 5.0f);
    lyr->add_object("Ground"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(ground)});
    genie::nav_bake_params params;
    params.cell_size = 10.0f;
    params.bounds_margin = 100.0f;
    nav->bake(*sc, params);
    return {sc, lyr};
  }
  void add_door(genie::layer& lyr) {
    auto door = make_object_with_pose("Door", 0.0f, 60.0f);
    add_nav_blocking(*door, 20.0f, 60.0f);
    lyr.add_object("Door"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(door)});
  }
  const nav_point from{{-150.0f, 60.0f}, 0}, to{{150.0f, 63.0f}, 0};
};

TEST_F(NavAsyncTest, BakingDoesNotCountForAScriptsTimeLimits) {
  for (const bison::key_t name : {"bake"_key, "bake_async"_key}) {
    const auto* m = nav->findMethod(name);
    ASSERT_NE(m, nullptr);
    EXPECT_NE(m->findAttribute<genie::ScriptUntimed>(), nullptr);
  }
}

TEST_F(NavAsyncTest, AnAsyncAnswerEqualsTheSynchronousPath) {
  auto [sc, lyr] = baked_field();
  const auto expected = nav->find_path_3d(*sc, {{-150.0f, 61.0f}, 0}, to);
  ASSERT_TRUE(expected.has_value());

  const genie::path_ticket ticket = nav->request_path(*sc, {{-150.0f, 61.0f}, 0}, to);
  ASSERT_NE(ticket, 0u);
  EXPECT_EQ(nav->debug_path_cache_hits(*sc), 1u) << "an identical query is answered from the cache";
  path_result r = nav->wait_path(ticket);
  ASSERT_EQ(r.status, path_result::state::ready);
  ASSERT_TRUE(r.path.has_value());
  ASSERT_EQ(r.path->size(), expected->size());
  for (std::size_t i = 0; i < r.path->size(); ++i)
    EXPECT_EQ((*r.path)[i].point, (*expected)[i].point);

  // A query not cached yet goes to the worker and comes back the same way.
  const genie::path_ticket fresh = nav->request_path(*sc, from, to);
  r = nav->wait_path(fresh);
  ASSERT_EQ(r.status, path_result::state::ready);
  ASSERT_TRUE(r.path.has_value());
  EXPECT_EQ(r.path->front().point, from.point);
  EXPECT_EQ(r.path->back().point, to.point);
  EXPECT_EQ(nav->take_path(fresh).status, path_result::state::unknown) << "handed over once";
  EXPECT_EQ(nav->take_path(0).status, path_result::state::unknown);
  EXPECT_EQ(nav->take_path(987654).status, path_result::state::unknown);
}

TEST_F(NavAsyncTest, TheSearchSeesTheGridAsItWasWhenRequested) {
  auto [sc, lyr] = baked_field();
  // The answer before any change, from a second manager on the same field.
  auto reference = genie::nav_manager::instantiate(events);
  genie::nav_bake_params params;
  params.cell_size = 10.0f;
  params.bounds_margin = 100.0f;
  reference->bake(*sc, params);
  const auto before = reference->find_path_3d(*sc, from, to);
  ASSERT_TRUE(before.has_value());

  const genie::path_ticket ticket = nav->request_path(*sc, from, to);
  // The live grid changes while the worker may still be searching.
  add_door(*lyr);
  nav->tick(*sc);
  const path_result r = nav->wait_path(ticket);
  ASSERT_EQ(r.status, path_result::state::ready);
  ASSERT_TRUE(r.path.has_value());
  ASSERT_EQ(r.path->size(), before->size()) << "the field it was asked about";
  for (std::size_t i = 0; i < before->size(); ++i)
    EXPECT_EQ((*r.path)[i].point, (*before)[i].point);

  const auto now = nav->find_path_3d(*sc, from, to);
  ASSERT_TRUE(now.has_value());
  bool differs = now->size() != before->size();
  for (std::size_t i = 0; !differs && i < now->size(); ++i)
    differs = !((*now)[i].point == (*before)[i].point);
  EXPECT_TRUE(differs) << "the live grid has the door";
}

TEST_F(NavAsyncTest, TickAnnouncesEachAnswer) {
  auto [sc, lyr] = baked_field();
  std::vector<std::pair<std::int32_t, bool>> announced;
  events->subscribe("nav_path_ready"_key, [&](const genie::event& e) {
    ASSERT_TRUE(e.params);
    announced.emplace_back(e.params->get_as<std::int32_t>("ticket"_key, 0), e.params->get_as<bool>("found"_key, false));
  });
  const genie::path_ticket ok = nav->request_path(*sc, from, to);
  const genie::path_ticket outside = nav->request_path(*sc, from, {{5000.0f, 5000.0f}, 0});
  nav->wait_path(ok); // takes `ok`: tick still announces it
  while (nav->debug_pending_paths() > 0)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  nav->tick(*sc);
  ASSERT_EQ(announced.size(), 2u);
  EXPECT_EQ(announced[0], std::make_pair(static_cast<std::int32_t>(ok), false)) << "already taken";
  EXPECT_EQ(announced[1].first, static_cast<std::int32_t>(outside));
  nav->tick(*sc);
  EXPECT_EQ(announced.size(), 2u) << "announced once";
}

TEST_F(NavAsyncTest, CancelledAndReleasedRequestsAreForgotten) {
  auto [sc, lyr] = baked_field();
  std::vector<genie::path_ticket> tickets;
  for (int i = 0; i < 40; ++i)
    tickets.push_back(nav->request_path(*sc, {{-150.0f, 50.0f + static_cast<float>(i) * 0.01f}, 0}, to));
  nav->cancel_path(tickets.back());
  EXPECT_EQ(nav->take_path(tickets.back()).status, path_result::state::unknown);
  EXPECT_EQ(nav->wait_path(tickets.back()).status, path_result::state::unknown);
  const path_result first = nav->wait_path(tickets.front());
  EXPECT_EQ(first.status, path_result::state::ready);

  nav->release_scene_state();
  for (std::size_t i = 1; i + 1 < tickets.size(); ++i)
    EXPECT_EQ(nav->take_path(tickets[i]).status, path_result::state::unknown);
  EXPECT_EQ(nav->request_path(*sc, from, to), 0u) << "no grid any more";
}

TEST_F(NavAsyncTest, RequestsWhileObstaclesMoveEveryTickAllComplete) {
  auto [sc, lyr] = baked_field();
  auto door = make_object_with_pose("Door", 0.0f, 60.0f);
  add_nav_blocking(*door, 20.0f, 40.0f);
  lyr->add_object("Door"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(door)});
  auto* pose = dynamic_cast<genie::pose_component*>(door->find_component("PoseComponent"_key));
  std::vector<genie::path_ticket> tickets;
  for (int frame = 0; frame < 60; ++frame) {
    pose->set_position(static_cast<float>(frame % 20) * 10.0f - 100.0f, 60.0f);
    nav->tick(*sc); // writes the live grid while the worker searches snapshots
    tickets.push_back(nav->request_path(*sc, from, {{150.0f, 20.0f + static_cast<float>(frame)}, 0}));
  }
  int found = 0;
  for (genie::path_ticket t : tickets) {
    const path_result r = nav->wait_path(t);
    ASSERT_EQ(r.status, path_result::state::ready);
    found += r.path.has_value() ? 1 : 0;
  }
  EXPECT_EQ(found, 60);
  EXPECT_EQ(nav->debug_pending_paths(), 0u);
}

// Long requests on a fine grid search the HPA* graph on the worker
// (DESIGN 5.6): they agree with the synchronous path and see later changes.
TEST_F(NavAsyncTest, LongAsyncPathsAgreeWithThePlainSearch) {
  auto [sc, lyr] = make_scene();
  auto ground = make_object_with_pose("Ground", 0.0f, 0.0f);
  add_static_box(*ground, 200.0f, 5.0f);
  lyr->add_object("Ground"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(ground)});
  genie::nav_bake_params params;
  params.cell_size = 2.0f; // 150 cells from `from` to `to`: 4 clusters apart
  params.bounds_margin = 100.0f;
  nav->bake(*sc, params);
  const auto length = [](const std::vector<nav_point>& path) {
    float total = 0.0f;
    for (std::size_t i = 1; i < path.size(); ++i)
      total += (path[i].point - path[i - 1].point).length();
    return total;
  };
  const auto check = [&](const nav_point& a, const nav_point& b) {
    const auto expected = nav->find_path_3d(*sc, a, b);
    const genie::path_ticket ticket = nav->request_path(*sc, a, b);
    const path_result r = nav->wait_path(ticket);
    EXPECT_EQ(r.status, path_result::state::ready);
    EXPECT_EQ(r.path.has_value(), expected.has_value());
    if (!r.path || !expected)
      return 0.0f;
    EXPECT_EQ(r.path->front().point, a.point);
    EXPECT_EQ(r.path->back().point, b.point);
    EXPECT_LE(length(*r.path), 1.1f * length(*expected));
    return length(*r.path);
  };
  // Not answered from the cache: each query differs from the last.
  const float open = check(from, to);
  EXPECT_GT(open, 0.0f);
  add_door(*lyr);
  nav->tick(*sc);
  const float detour = check({{-150.0f, 60.5f}, 0}, to);
  EXPECT_GT(detour, open + 1.0f) << "around the door";
  EXPECT_EQ(check({{-150.0f, 61.0f}, 0}, {{5000.0f, 5000.0f}, 0}), 0.0f) << "outside the grid";
}

// ── Asynchronous bake (spec/59_main_loop_performance DESIGN 8) ───────────

namespace {

/// A field with ground, a static wall at x = 0 and a costly patch: bake()
/// and bake_async() must agree on all of it.
struct BakeField {
  genie::scene_ptr sc;
  std::shared_ptr<genie::layer> lyr;
};

genie::nav_bake_params field_params() {
  genie::nav_bake_params params;
  params.cell_size = 10.0f;
  params.bounds_margin = 100.0f;
  params.agent_radius = 5.0f;
  return params;
}

} // namespace

class NavAsyncBakeTest : public NavManagerTest {
 protected:
  BakeField field(bool with_wall) {
    auto [sc, lyr] = make_scene();
    (*sc)["name"_key] = std::string{"Field"};
    auto ground = make_object_with_pose("Ground", 0.0f, 0.0f);
    add_static_box(*ground, 200.0f, 5.0f);
    lyr->add_object("Ground"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(ground)});
    auto mud = make_object_with_pose("Mud", -60.0f, 60.0f);
    add_nav_terrain(*mud, 40.0f, 40.0f, 4.0f);
    lyr->add_object("Mud"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mud)});
    if (with_wall)
      add_wall(*lyr);
    return {sc, lyr};
  }
  void add_wall(genie::layer& lyr) {
    auto wall = make_object_with_pose("Wall", 0.0f, 60.0f);
    add_static_box(*wall, 20.0f, 80.0f);
    lyr.add_object("Wall"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(wall)});
  }
  const genie::vec2 from{-150.0f, 60.0f}, to{150.0f, 63.0f};
};

TEST_F(NavAsyncBakeTest, AnAsyncBakeBuildsTheSameGridAsBake) {
  BakeField f = field(/*with_wall=*/true);
  auto sync = genie::nav_manager::instantiate(events);
  sync->bake(*f.sc, field_params());

  const std::uint64_t ticket = nav->bake_async(*f.sc, field_params());
  ASSERT_NE(ticket, 0u);
  nav->wait_bake(ticket);
  ASSERT_TRUE(nav->debug_is_baked(*f.sc));
  EXPECT_FALSE(nav->bake_pending(*f.sc));
  EXPECT_EQ(nav->debug_cell_count(*f.sc), sync->debug_cell_count(*f.sc));
  for (float y = -40.0f; y <= 160.0f; y += 10.0f)
    for (float x = -190.0f; x <= 190.0f; x += 10.0f)
      ASSERT_EQ(nav->debug_cell_walkable(*f.sc, {x, y}), sync->debug_cell_walkable(*f.sc, {x, y}))
          << "at " << x << ", " << y;
  const auto a = nav->find_path(*f.sc, from, to);
  const auto b = sync->find_path(*f.sc, from, to);
  ASSERT_TRUE(a.has_value());
  ASSERT_TRUE(b.has_value());
  ASSERT_EQ(a->size(), b->size());
  for (std::size_t i = 0; i < a->size(); ++i)
    EXPECT_EQ((*a)[i], (*b)[i]) << "terrain costs and the wall agree";
}

TEST_F(NavAsyncBakeTest, TheSceneKeepsItsGridUntilTheNewOneIsInstalled) {
  BakeField f = field(/*with_wall=*/false);
  const std::uint64_t first = nav->bake_async(*f.sc, field_params());
  // Nothing installs a bake but tick(), take_path(), bake_pending() and
  // wait_bake(): a first bake answers as unbaked until then.
  EXPECT_FALSE(nav->debug_is_baked(*f.sc));
  EXPECT_FALSE(nav->find_path(*f.sc, from, to).has_value());
  EXPECT_EQ(nav->request_path(*f.sc, {from, 0}, {to, 0}), 0u);
  nav->wait_bake(first);
  const auto open = nav->find_path(*f.sc, from, to);
  ASSERT_TRUE(open.has_value());

  add_wall(*f.lyr);
  const std::uint64_t second = nav->bake_async(*f.sc, field_params());
  const auto still_open = nav->find_path(*f.sc, from, to);
  ASSERT_TRUE(still_open.has_value());
  EXPECT_EQ(still_open->size(), open->size()) << "the previous grid serves until the swap";
  nav->wait_bake(second);
  const auto walled = nav->find_path(*f.sc, from, to);
  ASSERT_TRUE(walled.has_value());
  EXPECT_GT(path_length(*walled), path_length(*open)) << "around the new wall";
}

TEST_F(NavAsyncBakeTest, ALaterBakeSupersedesAnEarlierOne) {
  BakeField f = field(/*with_wall=*/false);
  const std::uint64_t stale = nav->bake_async(*f.sc, field_params());
  add_wall(*f.lyr);
  const std::uint64_t fresh = nav->bake_async(*f.sc, field_params());
  nav->wait_bake(stale);
  nav->wait_bake(fresh);
  EXPECT_FALSE(nav->debug_cell_walkable(*f.sc, {0.0f, 60.0f})) << "the later bake, with the wall";

  // A synchronous bake supersedes a pending async one too.
  auto other = field(/*with_wall=*/false);
  const std::uint64_t pending = nav->bake_async(*other.sc, field_params());
  add_wall(*other.lyr);
  nav->bake(*other.sc, field_params());
  nav->wait_bake(pending);
  EXPECT_FALSE(nav->debug_cell_walkable(*other.sc, {0.0f, 60.0f}));
  EXPECT_FALSE(nav->bake_pending(*other.sc));
}

TEST_F(NavAsyncBakeTest, TickAnnouncesTheBakeAndBlocksDynamicObstaclesAgain) {
  BakeField f = field(/*with_wall=*/false);
  auto door = make_object_with_pose("Door", 0.0f, 60.0f);
  add_nav_blocking(*door, 20.0f, 80.0f);
  f.lyr->add_object("Door"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(door)});
  std::vector<std::string> baked;
  events->subscribe("nav_baked"_key, [&](const genie::event& e) {
    ASSERT_TRUE(e.params);
    baked.push_back(e.params->get_as<std::string>("scene"_key, ""));
  });
  nav->bake(*f.sc, field_params());
  nav->tick(*f.sc);
  ASSERT_TRUE(nav->debug_cell_dynamically_blocked(*f.sc, {0.0f, 60.0f}));

  nav->wait_bake(nav->bake_async(*f.sc, field_params()));
  EXPECT_FALSE(nav->debug_cell_dynamically_blocked(*f.sc, {0.0f, 60.0f})) << "a fresh grid";
  nav->tick(*f.sc);
  EXPECT_EQ(baked, std::vector<std::string>{"Field"});
  EXPECT_TRUE(nav->debug_cell_dynamically_blocked(*f.sc, {0.0f, 60.0f})) << "the obstacle again";
  nav->tick(*f.sc);
  EXPECT_EQ(baked.size(), 1u) << "announced once";
}

TEST_F(NavAsyncBakeTest, ReleasingSceneStateDropsAPendingBake) {
  BakeField f = field(/*with_wall=*/true);
  const std::uint64_t ticket = nav->bake_async(*f.sc, field_params());
  nav->release_scene_state();
  nav->wait_bake(ticket);
  EXPECT_FALSE(nav->debug_is_baked(*f.sc));
  EXPECT_FALSE(nav->bake_pending(*f.sc));
}
