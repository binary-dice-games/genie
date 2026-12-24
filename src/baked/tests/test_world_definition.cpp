// MIT License © 2026 Binary Dice Games
/// @file test_world_definition.cpp
/// @brief Worlds: the source and baked formats and the coordinate
///        conversions (docs/worlds.md).
#include "src/baked/baked_file.hpp"
#include "src/baked/world_definition.hpp"

#include <gtest/gtest.h>

using namespace bdg::genie;

namespace {

/// Two rooms side by side. The cave's own coordinates are centred on its
/// middle, so its top-left corner is (-160, -90).
world_definition two_rooms() {
  world_definition w;
  w.grid = 16.0f;
  w.scenes.push_back({"scenes/hub.scene", "", {0.0f, 0.0f}, {320.0f, 180.0f}, {0.0f, 0.0f}});
  w.scenes.push_back({"scenes/cave.scene", "The Cave", {320.0f, 20.0f}, {320.0f, 180.0f}, {-160.0f, -90.0f}});
  return w;
}

} // namespace

// ── Formats ──────────────────────────────────────────────────────────────────

TEST(WorldDefinition, SourceAndBakedRoundTripsKeepEveryField) {
  world_definition w = two_rooms();
  w.plane = world_plane::side;
  w.scenes.push_back({"", "Later", {-500.0f, 0.5f}, {10.0f, 20.0f}, {}}); // not assigned to a scene yet
  EXPECT_EQ(world_from_json(world_to_json(w)), w);
  const auto bytes = encode_world(w);
  EXPECT_EQ(decode_world(bytes.data(), bytes.size()), w);
}

TEST(WorldDefinition, AnEmptyObjectIsAnEmptyFloorWorld) {
  const world_definition w = world_from_json("{}");
  EXPECT_EQ(w, world_definition{});
}

TEST(WorldDefinition, InvalidSourcesAreRejected) {
  EXPECT_THROW(world_from_json("[]"), std::runtime_error);
  EXPECT_THROW(world_from_json("{"), std::runtime_error);
  EXPECT_THROW(world_from_json(R"({"plane": "Ceiling"})"), std::runtime_error);
  EXPECT_THROW(world_from_json(R"({"grid": -1})"), std::runtime_error);
  EXPECT_THROW(world_from_json(R"({"scenes": [{"scene": "a.scene"}]})"), std::runtime_error) << "no size";
  EXPECT_THROW(world_from_json(R"({"scenes": [{"size": [10]}]})"), std::runtime_error);
  EXPECT_THROW(world_from_json(R"({"scenes": [{"scene": "a.scene", "size": [9, 9]},
                                              {"scene": "a.scene", "size": [9, 9]}]})"),
      std::runtime_error) << "a scene has one place in the world";
  const std::string text = "{}";
  EXPECT_THROW(decode_world(reinterpret_cast<const uint8_t*>(text.data()), text.size()), baked::baked_error);
}

// ── Coordinates ──────────────────────────────────────────────────────────────

TEST(WorldDefinition, ConvertsBetweenSceneAndWorldCoordinates) {
  const world_definition w = two_rooms();
  const auto world = w.scene_to_world("scenes/cave.scene", {-160.0f, 0.0f, 5.0f});
  ASSERT_TRUE(world);
  EXPECT_EQ(*world, (vec3{320.0f, 110.0f, 5.0f})) << "the height is kept";
  EXPECT_EQ(*w.world_to_scene("scenes/cave.scene", *world), (vec3{-160.0f, 0.0f, 5.0f}));
  // The same place from the hub: just past its right edge.
  EXPECT_EQ(*w.world_to_scene("scenes/hub.scene", *world), (vec3{320.0f, 110.0f, 5.0f}));
  EXPECT_FALSE(w.scene_to_world("scenes/missing.scene", {}));
  EXPECT_FALSE(w.world_to_scene("", {}));
}

TEST(WorldDefinition, ASideWorldMapsHeightAndKeepsDepth) {
  world_definition w = two_rooms();
  w.plane = world_plane::side;
  // z is up and the map is y down.
  EXPECT_EQ(w.map_point({3.0f, 7.0f, 40.0f}), (vec2{3.0f, -40.0f}));
  const auto world = w.scene_to_world("scenes/cave.scene", {0.0f, 7.0f, 90.0f});
  ASSERT_TRUE(world);
  EXPECT_EQ(*world, (vec3{480.0f, 7.0f, -20.0f}));
  EXPECT_EQ(*w.world_to_scene("scenes/cave.scene", *world), (vec3{0.0f, 7.0f, 90.0f}));
}

TEST(WorldDefinition, ScenesSharingAnEdgeNeverBothContainIt) {
  const world_definition w = two_rooms();
  EXPECT_EQ(w.at({319.9f, 50.0f}), 0u);
  EXPECT_EQ(w.at({320.0f, 50.0f}), 1u);
  EXPECT_EQ(w.at({320.0f, 10.0f}), std::nullopt) << "above the cave";
}

TEST(WorldDefinition, LabelsFallBackToTheFileName) {
  const world_definition w = two_rooms();
  EXPECT_EQ(w.scenes[0].label(), "hub");
  EXPECT_EQ(w.scenes[1].label(), "The Cave");
  EXPECT_EQ(world_scene{}.label(), "(no scene)");
}
