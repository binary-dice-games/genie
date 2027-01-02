// MIT License © 2026 Binary Dice Games
// vision_manager: queries, tracked objects, vision maps, the fast path and
// save data (spec/52_visibility/DESIGN.md sections 3 and 5).
#include <gtest/gtest.h>

#include "src/events/event_manager.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/light_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/occluder_component.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/vision_component.hpp"
#include "src/scene/vision_map_component.hpp"
#include "src/server/genie_registry.hpp"
#include "src/vision/vision_manager.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <memory>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace sight = bdg::genie::sight;
using genie::vec2;

namespace {

class VisionManagerTest : public ::testing::Test {
 protected:
  void SetUp() override {
    genie::register_engine_classes();
    events = genie::event_manager::instantiate();
    vision = genie::vision_manager::instantiate(events);
    lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  }

  std::shared_ptr<genie::object> add_object(const char* name, vec2 pos) {
    auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
    auto pose = dynamic::instantiate<genie::pose_component>(
        "genie"_key, "PoseComponent"_key);
    (*pose)["position"_key] = std::vector<float>{pos.x, pos.y};
    obj->set_component(
        "PoseComponent"_key,
        dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    lyr->add_object(
        bdg::bison::key_t{name}, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    return obj;
  }

  template <typename T>
  std::shared_ptr<T> add(genie::object& obj, bdg::bison::key_t klass) {
    auto c = dynamic::instantiate<T>("genie"_key, klass);
    obj.set_component(
        klass, dynamic_ptr{std::static_pointer_cast<dynamic>(c)});
    return c;
  }

  std::shared_ptr<genie::vision_component> add_viewer(vec2 pos = {0, 0}) {
    auto v = add<genie::vision_component>(
        *add_object("Viewer", pos), "VisionComponent"_key);
    (*v)["range"_key] = 200.0f;
    return v;
  }

  /// A thin wall across x = @p x.
  std::shared_ptr<genie::occluder_component> add_wall(float x) {
    auto occ = add<genie::occluder_component>(
        *add_object("Wall", {x, 0}), "OccluderComponent"_key);
    (*occ)["source"_key] = "Footprint"_key;
    (*occ)["footprint_width"_key] = 4.0f;
    (*occ)["footprint_depth"_key] = 60.0f;
    return occ;
  }

  genie::event_manager_ptr events;
  genie::vision_manager_ptr vision;
  std::shared_ptr<genie::layer> lyr;
  genie::scene_ptr sc;
};

} // namespace

TEST_F(VisionManagerTest, NothingIsVisibleWithoutAViewer) {
  EXPECT_FALSE(vision->can_see(*sc, {0, 0}));
}

TEST_F(VisionManagerTest, WithoutOccludersNoRowIsBuilt) {
  add_viewer();
  EXPECT_TRUE(vision->can_see(*sc, {100, 0}));
  EXPECT_FALSE(vision->can_see(*sc, {300, 0}));
  auto map = add<genie::vision_map_component>(
      *add_object("Map", {0, 0}), "VisionMapComponent"_key);
  vision->tick(*sc, 0.1f);
  EXPECT_EQ(vision->rows_built(), 0u);
  EXPECT_TRUE(map->is_visible({2, 0}));
}

TEST_F(VisionManagerTest, RevealAndClearWriteTheMemory) {
  auto map_object = add_object("Map", {0, 0});
  auto map = add<genie::vision_map_component>(
      *map_object, "VisionMapComponent"_key);
  // Only a registered object has an id; this bare scene gives none.
  (*map_object)["id"_key] = bdg::bison::key_t{"map"};
  vision->tick(*sc, 0.1f); // attaches the memory
  vision->reveal(*sc, map_object->id(), {4, 2, 7});
  EXPECT_TRUE(map->is_explored({4, 2}));
  EXPECT_FALSE(map->is_explored({7, 0}));
  vision->clear(*sc, map_object->id());
  EXPECT_FALSE(map->is_explored({4, 2}));
  vision->reveal(*sc, map_object->id(), {4, 2});
  vision->clear(*sc);
  EXPECT_FALSE(map->is_explored({4, 2}));
}

TEST_F(VisionManagerTest, WallsBlockSightAndChannelsAreSeparate) {
  add_viewer();
  auto wall = add_wall(50);
  EXPECT_TRUE(vision->can_see(*sc, {30, 0}));
  EXPECT_EQ(vision->why(*sc, {100, 0}), sight::verdict::blocked);
  EXPECT_FALSE(vision->can_see(*sc, {30, 0}, 2));
  EXPECT_GT(vision->rows_built(), 0u);
  EXPECT_FALSE(vision->line_of_sight(*sc, {0, 0}, {100, 0}));
  EXPECT_TRUE(vision->line_of_sight(*sc, {0, 0}, {0, 100}));
  (*wall)["enabled"_key] = false;
  EXPECT_TRUE(vision->can_see(*sc, {100, 0}));
}

TEST_F(VisionManagerTest, TargetsSendEventsAndFade) {
  add_viewer();
  auto enemy = add_object("Enemy", {100, 0});
  auto target =
      add<genie::sight_target_component>(*enemy, "SightTargetComponent"_key);
  (*target)["hide_when_unseen"_key] = true;
  (*target)["grace_time"_key] = 0.0f;
  (*target)["fade_time"_key] = 1.0f;
  int shown = 0, hidden = 0;
  events->subscribe(
      "sight_visible"_key, [&](const genie::event&) { ++shown; });
  events->subscribe(
      "sight_hidden"_key, [&](const genie::event&) { ++hidden; });

  vision->tick(*sc, 0.1f);
  EXPECT_TRUE(target->state().visible);
  EXPECT_FLOAT_EQ(target->state().alpha, 1.0f);
  EXPECT_EQ(shown, 1);

  add_wall(50);
  vision->tick(*sc, 0.25f);
  EXPECT_FALSE(target->state().visible);
  EXPECT_TRUE(target->state().ever_seen);
  EXPECT_FLOAT_EQ(target->state().alpha, 0.75f);
  EXPECT_EQ(hidden, 1);

  vision->reset_targets(*sc);
  EXPECT_FALSE(target->state().evaluated);
}

TEST_F(VisionManagerTest, GraceTimeKeepsATargetVisible) {
  add_viewer();
  auto target = add<genie::sight_target_component>(
      *add_object("Enemy", {100, 0}), "SightTargetComponent"_key);
  (*target)["grace_time"_key] = 0.5f;
  vision->tick(*sc, 0.1f);
  add_wall(50);
  vision->tick(*sc, 0.3f);
  EXPECT_TRUE(target->state().visible);
  vision->tick(*sc, 0.3f);
  EXPECT_FALSE(target->state().visible);
}

TEST_F(VisionManagerTest, VisibleThresholdWantsMoreThanOneSample) {
  add_viewer();
  add_wall(50);
  auto enemy = add_object("Enemy", {100, 0});
  auto footprint = add<genie::occluder_component>(*enemy, "OccluderComponent"_key);
  (*footprint)["source"_key] = "Footprint"_key;
  (*footprint)["footprint_width"_key] = 4.0f;
  (*footprint)["footprint_depth"_key] = 200.0f; // its ends stick out beside the wall
  (*footprint)["light_mask"_key] = int32_t{0};
  auto target = add<genie::sight_target_component>(*enemy, "SightTargetComponent"_key);
  (*target)["grace_time"_key] = 0.0f;
  vision->tick(*sc, 0.1f);
  const float part = target->state().visibility;
  ASSERT_GT(part, 0.0f);
  ASSERT_LT(part, 1.0f);
  EXPECT_TRUE(target->state().visible); // 0: any part

  (*target)["visible_threshold"_key] = part;
  vision->tick(*sc, 0.1f);
  EXPECT_TRUE(target->state().visible);
  (*target)["visible_threshold"_key] = part + 0.1f;
  vision->tick(*sc, 0.1f);
  EXPECT_FALSE(target->state().visible);
  EXPECT_FLOAT_EQ(target->state().visibility, part);
}

TEST_F(VisionManagerTest, MapRemembersWhatWasSeenAndIsSaved) {
  auto viewer = add_viewer();
  add_wall(50);
  auto map = add<genie::vision_map_component>(
      *add_object("Map", {0, 0}), "VisionMapComponent"_key);
  vision->tick(*sc, 0.1f);
  const genie::tile_coord near{1, 0};
  const genie::tile_coord behind{6, 0};
  EXPECT_TRUE(map->is_visible(near));
  EXPECT_TRUE(map->is_explored(near));
  EXPECT_FALSE(map->is_explored(behind));

  (*viewer)["enabled"_key] = false;
  vision->tick(*sc, 0.1f);
  EXPECT_FALSE(map->is_visible(near));
  EXPECT_TRUE(map->is_explored(near));

  auto saved = vision->capture();
  vision->reset();
  EXPECT_FALSE(map->is_explored(near));
  vision->restore(saved);
  EXPECT_TRUE(map->is_explored(near));
  EXPECT_FALSE(map->is_explored(behind));
}

TEST_F(VisionManagerTest, IlluminationIsSeparateFromVisibility) {
  auto viewer = add_viewer();
  auto light = add<genie::light_component>(
      *add_object("Lamp", {-100, 0}), "LightComponent"_key);
  (*light)["range"_key] = 60.0f;
  (*light)["floor_pivot"_key] = std::vector<float>{0.0f, 0.0f};
  auto map = add<genie::vision_map_component>(
      *add_object("Map", {0, 0}), "VisionMapComponent"_key);
  vision->tick(*sc, 0.1f);
  EXPECT_TRUE(map->is_visible({1, 0}));
  EXPECT_EQ(map->cell({1, 0}).illuminated, 0);
  EXPECT_GT(map->cell({-7, 0}).illuminated, 0);
  EXPECT_GT(vision->light_level(*sc, {-100, 0}), 0.5f);

  (*viewer)["requires_light"_key] = true;
  EXPECT_EQ(vision->why(*sc, {20, 0}), sight::verdict::dark);
  EXPECT_TRUE(vision->can_see(*sc, {-100, 0}));
}

// An eye on a platform looks over the blocks of the ground below, and is stopped
// by what stands on the platform's own level (spec/54_tilemap_levels 3.6).
TEST_F(VisionManagerTest, AnEyeOnAPlatformSeesOverLowerBlocks) {
  (*sc)["cell_size"_key] = 16.0f; // blocks need a map on the scene's grid
  auto ground = add_object("Ground", {0, 0});
  auto map = add<genie::tilemap_component>(*ground, "TilemapComponent"_key);
  const genie::block_ref cube{*genie::parse_block_shape("cube"), 0, true, {}, 1};
  map->set_blocks({{0, 0}}, 0, cube);  // the platform
  map->set_blocks({{4, -1}, {4, 0}, {4, 1}}, 0, cube); // east: a wall on the ground
  map->set_blocks({{-4, -1}, {-4, 0}, {-4, 1}}, 0, cube); // west: one level taller
  map->set_blocks({{-4, -1}, {-4, 0}, {-4, 1}}, 1, cube);
  auto eye = add_object("Viewer", {8, 8});
  auto viewer = add<genie::vision_component>(*eye, "VisionComponent"_key);
  (*viewer)["range"_key] = 200.0f;
  const auto stand_at = [&](float z) {
    (*eye->find_component("PoseComponent"_key))["position"_key] = std::vector<float>{8, 8, z};
  };
  stand_at(16.0f);
  EXPECT_TRUE(vision->can_see(*sc, {120, 8}));
  EXPECT_FALSE(vision->can_see(*sc, {-120, 8}));
  EXPECT_TRUE(vision->line_of_sight(*sc, {8, 8}, {120, 8}, 1, 1));
  EXPECT_FALSE(vision->line_of_sight(*sc, {8, 8}, {-120, 8}, 1, 1));
  EXPECT_FALSE(vision->line_of_sight(*sc, {40, 8}, {120, 8}));
}

TEST_F(VisionManagerTest, TilemapAnswersSightAsTileProperties) {
  add_viewer();
  add_wall(50);
  auto obj = add_object("Ground", {0, 0});
  auto map = add<genie::tilemap_component>(*obj, "TilemapComponent"_key);
  (*map)["cell_size"_key] = std::vector<float>{16.0f, 16.0f};
  add<genie::vision_map_component>(*obj, "VisionMapComponent"_key);
  vision->tick(*sc, 0.1f);
  auto ask = [&](int32_t x, const char* name) {
    dynamic p;
    p["x"_key] = x;
    p["y"_key] = int32_t{0};
    p["name"_key] = std::string{name};
    return map->call("tile_property"_key, p).get_as<bool>("value"_key, false);
  };
  EXPECT_TRUE(ask(1, "visible"));
  EXPECT_TRUE(ask(1, "explored"));
  EXPECT_FALSE(ask(1, "illuminated"));
  EXPECT_FALSE(ask(6, "visible"));
  EXPECT_FALSE(ask(6, "explored"));
}

// A map looks only at the sources that reach a cell; the answer has to be that
// of the queries, which ask all of them.
TEST_F(VisionManagerTest, AMapAgreesWithTheQueriesInEveryCell) {
  auto seer = add<genie::vision_component>(*add_object("Seer", {-60, 10}), "VisionComponent"_key);
  (*seer)["range"_key] = 90.0f;
  auto careful = add<genie::vision_component>(*add_object("Careful", {50, -20}), "VisionComponent"_key);
  (*careful)["range"_key] = 120.0f;
  (*careful)["requires_light"_key] = true;
  (*careful)["light_threshold"_key] = 0.3f;
  add_wall(20);
  const struct {
    const char* name;
    vec2 pos;
    const char* type;
    float intensity;
  } lights[] = {{"Torch", {60, 0}, "Point", 0.9f}, {"Far", {-140, 90}, "Point", 1.5f}, {"Spot", {0, 60}, "Spot", 1.0f},
      {"Sky", {0, 0}, "Ambient", 0.05f}, {"Sun", {0, 0}, "Directional", 0.1f}};
  for (const auto& l : lights) {
    auto light = add<genie::light_component>(*add_object(l.name, l.pos), "LightComponent"_key);
    (*light)["light_type"_key] = bdg::bison::key_t{l.type};
    (*light)["range"_key] = 80.0f;
    (*light)["inner_range"_key] = 20.0f;
    (*light)["intensity"_key] = l.intensity;
    (*light)["occlusion"_key] = true;
  }
  auto map_object = add_object("Map", {3, 5});
  auto map = add<genie::vision_map_component>(*map_object, "VisionMapComponent"_key);
  const auto check = [&] {
    vision->tick(*sc, 0.1f);
    const genie::vision_grid grid = genie::vision_map_grid(*map, *map_object);
    int seen = 0, lit = 0;
    for (int y = -14; y <= 14; ++y)
      for (int x = -14; x <= 14; ++x) {
        const genie::tile_coord c{x, y};
        const vec2 centre = grid.grid.cell_centre(c);
        std::vector<vec2> points{centre};
        for (const vec2& p : grid.grid.cell_polygon(c))
          points.push_back(centre + (p - centre) * 0.6f);
        int visible = 0;
        float level = 0.0f;
        for (const vec2& p : points) {
          const vec2 at = grid.to_world.apply(p);
          visible += vision->can_see(*sc, at) ? 1 : 0;
          level += std::clamp(vision->light_level(*sc, at), 0.0f, 1.0f);
        }
        const genie::vision_cell cell = map->cell(c);
        // Farther from every source than a map looks.
        if (cell.empty())
          level = 0.0f;
        ASSERT_EQ(cell.visible, std::round(static_cast<float>(visible) / 5.0f * 255.0f)) << x << "," << y;
        ASSERT_EQ(cell.illuminated, std::round(level / 5.0f * 255.0f)) << x << "," << y;
        seen += visible > 0 ? 1 : 0;
        lit += cell.illuminated > 60 ? 1 : 0;
      }
    EXPECT_GT(seen, 10);
    EXPECT_GT(lit, 10);
  };
  check();
  // What is no longer seen or lit is given up again.
  (*seer)["enabled"_key] = false;
  (*careful)["range"_key] = 60.0f;
  check();
}

// Not an assertion on time: prints what a busy tick costs (PLAN step 4).
TEST_F(VisionManagerTest, TickCostOfAFullScreenMap) {
  for (int i = 0; i < 4; ++i)
    (*add_viewer({i * 40.0f, 0}))["range"_key] = 320.0f;
  for (int i = 0; i < 20; ++i)
    add_wall(60.0f + i * 15.0f);
  add<genie::vision_map_component>(
      *add_object("Map", {0, 0}), "VisionMapComponent"_key);
  vision->tick(*sc, 0.1f);
  const auto start = std::chrono::steady_clock::now();
  constexpr int kTicks = 10;
  for (int i = 0; i < kTicks; ++i)
    vision->tick(*sc, 0.1f);
  const double ms = std::chrono::duration<double, std::milli>(
                        std::chrono::steady_clock::now() - start)
                        .count() /
      kTicks;
  RecordProperty("ms_per_tick", std::to_string(ms));
  std::cout << "[ tick cost ] " << ms << " ms per map update\n";
}
