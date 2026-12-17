// MIT License © 2026 Binary Dice Games
/**
 * @file test_sprite_meta.cpp
 * @brief Tests of the `.meta` edits behind the Inspector's sprite section
 *        (spec/27_sprite_sorting/DESIGN.md sections 3.6-3.8).
 */
#include "src/editor/sprite_meta.hpp"

#include <gtest/gtest.h>

#include <nlohmann/json.hpp>

namespace genie = bdg::genie;
namespace sm = bdg::genie::sprite_meta;
using ojson = nlohmann::ordered_json;

// ── Pivots ──────────────────────────────────────────────────────────────────

TEST(SpriteMeta, SetPivotAddsThenUpdatesTheExactEntryOnly) {
  auto meta = ojson::parse(R"({"pivots": [{"image": "hero", "name": "fist", "pivot_px": [1, 2]}]})");
  sm::set_pivot(meta, "hero_run_01", "fist", {3.0f, 4.5f});
  ASSERT_EQ(meta["pivots"].size(), 2u);
  EXPECT_EQ(meta["pivots"][0]["pivot_px"], ojson::parse("[1, 2]")) << "the inherited entry is untouched";
  EXPECT_EQ(meta["pivots"][1]["image"], "hero_run_01");
  EXPECT_EQ(meta["pivots"][1]["pivot_px"], ojson::parse("[3, 4.5]"));
  sm::set_pivot(meta, "hero_run_01", "fist", {-2.004f, 40.0f});
  ASSERT_EQ(meta["pivots"].size(), 2u);
  EXPECT_EQ(meta["pivots"][1]["pivot_px"], ojson::parse("[-2, 40]"));
  EXPECT_TRUE(sm::has_pivot(meta, "hero_run_01", "fist"));
  EXPECT_FALSE(sm::has_pivot(meta, "hero_run_01", ""));
}

TEST(SpriteMeta, GroundPivotHasNoName) {
  ojson meta = ojson::object();
  sm::set_pivot(meta, "hero", "", {8.0f, 16.0f});
  ASSERT_EQ(meta["pivots"].size(), 1u);
  EXPECT_FALSE(meta["pivots"][0].contains("name"));
  EXPECT_TRUE(sm::has_pivot(meta, "hero", ""));
}

TEST(SpriteMeta, RenameAndRemoveEditOnlyOwnPoints) {
  auto meta = ojson::parse(R"({"pivots": [{"image": "hero", "name": "fist", "pivot_px": [1, 2]},
                                          {"image": "hero", "name": "head", "pivot_px": [0, 0]}]})");
  EXPECT_FALSE(sm::rename_pivot(meta, "hero", "fist", "head")) << "name in use";
  EXPECT_FALSE(sm::rename_pivot(meta, "hero", "fist", ""));
  EXPECT_FALSE(sm::rename_pivot(meta, "other", "fist", "punch"));
  ASSERT_TRUE(sm::rename_pivot(meta, "hero", "fist", "punch"));
  EXPECT_EQ(meta["pivots"][0]["name"], "punch");
  EXPECT_FALSE(sm::remove_pivot(meta, "other", "head"));
  ASSERT_TRUE(sm::remove_pivot(meta, "hero", "head"));
  ASSERT_TRUE(sm::remove_pivot(meta, "hero", "punch"));
  EXPECT_FALSE(meta.contains("pivots")) << "an empty list is dropped";
}

TEST(SpriteMeta, UnusedPivotNameSkipsOwnAndBakedNames) {
  auto meta = ojson::parse(R"({"pivots": [{"image": "hero", "name": "pivot", "pivot_px": [1, 2]}]})");
  genie::atlas_image_entry entry;
  entry.points.push_back({"pivot2", {0.0f, 0.0f}});
  EXPECT_EQ(sm::unused_pivot_name(meta, "hero", &entry), "pivot3");
  EXPECT_EQ(sm::unused_pivot_name(meta, "other", nullptr), "pivot");
}

// ── Colliders ───────────────────────────────────────────────────────────────

TEST(SpriteMeta, SetColliderWritesBoxCircleOrNone) {
  ojson meta = ojson::object();
  genie::atlas_collider box;
  box.box = {{2.0f, 3.0f}, {12.0f, 16.0f}};
  sm::set_collider(meta, "hero", box);
  ASSERT_EQ(meta["colliders"].size(), 1u);
  EXPECT_EQ(meta["colliders"][0]["box_px"], ojson::parse("[2, 3, 10, 13]"));
  EXPECT_TRUE(sm::has_collider(meta, "hero"));

  genie::atlas_collider circle;
  circle.shape = genie::atlas_collider::kind::Circle;
  circle.centre = {8.0f, 8.0f};
  circle.radius = 6.5f;
  sm::set_collider(meta, "hero", circle);
  ASSERT_EQ(meta["colliders"].size(), 1u);
  EXPECT_FALSE(meta["colliders"][0].contains("box_px"));
  EXPECT_EQ(meta["colliders"][0]["circle_px"], ojson::parse("[8, 8, 6.5]"));

  sm::set_collider(meta, "hero", std::nullopt);
  EXPECT_FALSE(meta.contains("colliders")) << "nothing to inherit: no entry at all";
}

TEST(SpriteMeta, NoColliderOverridesAnInheritableEntry) {
  auto meta = ojson::parse(R"({"colliders": [{"image": "hero", "box_px": [0, 0, 16, 16]}]})");
  sm::set_collider(meta, "hero_jump_01", std::nullopt);
  ASSERT_EQ(meta["colliders"].size(), 2u);
  EXPECT_EQ(meta["colliders"][1], ojson::parse(R"({"image": "hero_jump_01", "none": true})"));
}

// ── Entries not rebaked yet ─────────────────────────────────────────────────

TEST(SpriteMeta, ApplyToEntryMatchesPivotsAndCollidersByPrecedence) {
  auto meta = ojson::parse(R"({"default_pivot": [0.5, 1],
    "pivots": [{"image": "hero", "name": "fist", "pivot_px": [1, 2]},
               {"image": "hero_run", "name": "fist", "pivot_px": [4, 8]},
               {"image": "hero", "name": "head", "pivot": [0.5, 0]},
               {"image": "other", "pivot_px": [0, 0]}],
    "colliders": [{"image": "hero", "box_px": [1, 2, 3, 4]},
                  {"image": "hero_run_02", "none": true}]})");
  genie::atlas_image_entry entry;
  entry.anim = "hero_run";
  entry.pixel_size = {16.0f, 16.0f};
  entry.points.push_back({"removed", {0.0f, 0.0f}});
  sm::apply_to_entry(meta, "hero_run_01", entry);
  EXPECT_EQ(entry.pivot.y, 1.0f) << "the .meta's default";
  ASSERT_EQ(entry.points.size(), 2u);
  EXPECT_EQ(entry.points[0].name, "fist");
  EXPECT_EQ(entry.points[0].pos.x, 0.25f) << "the animation beats the base name";
  EXPECT_EQ(entry.points[1].name, "head");
  ASSERT_TRUE(entry.collider);
  EXPECT_EQ(entry.collider->box.max.x, 4.0f);

  sm::apply_to_entry(meta, "hero_run_02", entry);
  EXPECT_FALSE(entry.collider) << "\"none\" removes the inherited one";
}

// ── Occluders (spec/50_light_occlusion DESIGN 3.2.1) ───────────────────────

TEST(SpriteMeta, SetOccluderWritesAnExactEntryAndAppliesToTheEntry) {
  ojson meta = ojson::object();
  genie::atlas_occluder box;
  box.box = {{0, 8}, {16, 16}};
  sm::set_occluder(meta, "crate", box);
  ASSERT_EQ(meta["occluders"].size(), 1u);
  EXPECT_EQ(meta["occluders"][0]["box_px"], ojson::parse("[0, 8, 16, 8]"));
  EXPECT_TRUE(sm::has_occluder(meta, "crate"));

  genie::atlas_image_entry entry;
  entry.pixel_size = {16, 16};
  sm::apply_to_entry(meta, "crate", entry);
  ASSERT_TRUE(entry.occluder.has_value());
  EXPECT_EQ(entry.occluder->shape, genie::atlas_collider::kind::Box);
  EXPECT_FLOAT_EQ(entry.occluder->box.max.y, 16.0f);
  sm::apply_to_entry(meta, "other", entry);
  EXPECT_FALSE(entry.occluder.has_value());
}

TEST(SpriteMeta, OccluderOverridesABroaderEntryAndNoneBlocksInheritance) {
  auto meta = ojson::parse(R"({"occluders": [{"image": "hero", "box_px": [0, 0, 8, 8]}]})");
  genie::atlas_occluder circle;
  circle.shape = genie::atlas_collider::kind::Circle;
  circle.centre = {4, 4};
  circle.radius = 3;
  sm::set_occluder(meta, "hero_run_01", circle);
  EXPECT_EQ(meta["occluders"][1]["circle_px"], ojson::parse("[4, 4, 3]"));
  genie::atlas_image_entry entry;
  sm::apply_to_entry(meta, "hero_run_01", entry);
  ASSERT_TRUE(entry.occluder.has_value());
  EXPECT_EQ(entry.occluder->shape, genie::atlas_collider::kind::Circle);

  sm::set_occluder(meta, "hero_run_02", std::nullopt); // another image's entry could be inherited
  EXPECT_EQ(meta["occluders"].back()["none"], true);
  sm::apply_to_entry(meta, "hero_run_02", entry);
  EXPECT_FALSE(entry.occluder.has_value());

  sm::set_occluder(meta, "hero_run_01", std::nullopt);
  sm::set_occluder(meta, "hero_run_02", std::nullopt);
  EXPECT_TRUE(meta["occluders"].size() >= 1u);
  auto lone = ojson::object();
  sm::set_occluder(lone, "a", genie::atlas_occluder{});
  sm::set_occluder(lone, "a", std::nullopt);
  EXPECT_FALSE(lone.contains("occluders"));
}
