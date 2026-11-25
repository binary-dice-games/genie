// MIT License © 2026 Binary Dice Games
// Tests for genie::nav_manager (top-level DESIGN.md's navigation section).
// Mirrors test_physics_manager.cpp's PhysicsManagerTest fixture shape.
#include <gtest/gtest.h>

#include "src/events/event_manager.hpp"
#include "src/navigation/nav_manager.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/nav_blocking_component.hpp"
#include "src/scene/nav_terrain_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/rigidbody_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"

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
  (*sc)["nav_mode"_key] = "Sideview"_key;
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

TEST_F(NavManagerTest, BakeParamsFromSceneDefaultsToTopdownWhenFieldIsUnset) {
  auto [sc, lyr] = make_scene();
  genie::nav_bake_params params = genie::nav_bake_params_from_scene(*sc);
  EXPECT_EQ(params.mode, genie::nav_mode::topdown);
}

// ── end-to-end Sideview bake driven entirely by scene fields ─────────────

TEST_F(NavManagerTest, BakeUsingSceneFieldsProducesAJumpableSideviewGrid) {
  auto [sc, lyr] = make_scene();
  (*sc)["nav_mode"_key] = "Sideview"_key;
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
  // surface (platforms are centered at y=0 with half-height 5, so their top
  // surface is y=-5; standable cells sit in the row just above that).
  auto path = nav->find_path(*sc, {-30.0f, -10.0f}, {30.0f, -10.0f});
  ASSERT_TRUE(path.has_value());
  EXPECT_GE(path->size(), 2u);
}

// Drives bake()/find_path() purely through dynamic::call() -- the same
// generic path a future C ABI (step 12) will use -- rather than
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
