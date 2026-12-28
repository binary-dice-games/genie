// MIT License © 2026 Binary Dice Games
// OccluderComponent, the light occlusion fields and edge gathering
// (spec/50_light_occlusion/DESIGN.md sections 3.2, 3.6 and 3.7).
#include <gtest/gtest.h>

#include "src/scene/layer.hpp"
#include "src/scene/light_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/occluder_component.hpp"
#include "src/scene/occluder_index.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/server/genie_registry.hpp"

#include <algorithm>
#include <cmath>
#include <memory>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace oc = bdg::genie::occlusion;

namespace {

class OccluderTest : public ::testing::Test {
 protected:
  void SetUp() override { genie::register_engine_classes(); }

  static std::shared_ptr<genie::object> make_object(genie::vec2 pos = {0, 0}) {
    auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    (*pose)["position"_key] = std::vector<float>{pos.x, pos.y};
    obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    return obj;
  }

  static genie::occluder_component* add_occluder(genie::object& obj) {
    auto occ = dynamic::instantiate<genie::occluder_component>("genie"_key, "OccluderComponent"_key);
    auto* raw = occ.get();
    obj.set_component("OccluderComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(occ)});
    return raw;
  }

  /// A 10 x 10 footprint occluder centred on the object's position.
  static genie::occluder_component* add_box(genie::object& obj, float size = 10.0f) {
    auto* occ = add_occluder(obj);
    (*occ)["source"_key] = "Footprint"_key;
    (*occ)["footprint_width"_key] = size;
    (*occ)["footprint_depth"_key] = size;
    return occ;
  }

  static genie::sprite_component* add_sprite(genie::object& obj, bool flat) {
    auto sprite = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
    auto* raw = sprite.get();
    (*sprite)["width"_key] = 32.0f;
    (*sprite)["height"_key] = 48.0f;
    if (flat)
      (*sprite)["ground_orientation"_key] = "Flat"_key;
    obj.set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(sprite)});
    return raw;
  }

};

float min_x(const std::vector<oc::edge>& e) {
  float m = 1e30f;
  for (const auto& x : e)
    m = std::min({m, x.a.x, x.b.x});
  return m;
}
float max_x(const std::vector<oc::edge>& e) {
  float m = -1e30f;
  for (const auto& x : e)
    m = std::max({m, x.a.x, x.b.x});
  return m;
}
float min_y(const std::vector<oc::edge>& e) {
  float m = 1e30f;
  for (const auto& x : e)
    m = std::min({m, x.a.y, x.b.y});
  return m;
}
float max_y(const std::vector<oc::edge>& e) {
  float m = -1e30f;
  for (const auto& x : e)
    m = std::max({m, x.a.y, x.b.y});
  return m;
}

} // namespace

// ── Light fields ────────────────────────────────────────────────────────────

TEST_F(OccluderTest, LightOcclusionDefaultsKeepExistingScenesUnchanged) {
  auto light = dynamic::instantiate<genie::light_component>("genie"_key, "LightComponent"_key);
  ASSERT_NE(light, nullptr);
  EXPECT_FALSE(light->occludes());
  EXPECT_EQ(light->occlusion_mask(), 1u);
  EXPECT_FLOAT_EQ(light->occlusion_strength(), 1.0f);
  EXPECT_FLOAT_EQ(light->occlusion_softness(), 0.0f);
  EXPECT_FLOAT_EQ(light->occlusion_max_distance(), 1024.0f);
}

TEST_F(OccluderTest, LightOcclusionAccessorsSurviveWritesAndClone) {
  auto light = dynamic::instantiate<genie::light_component>("genie"_key, "LightComponent"_key);
  EXPECT_FALSE(light->occludes()); // warm the caches
  (*light)["occlusion"_key] = true;
  (*light)["occlusion_mask"_key] = int32_t{6};
  (*light)["occlusion_strength"_key] = 5.0f;
  (*light)["occlusion_softness"_key] = 4.0f;
  (*light)["occlusion_max_distance"_key] = 300.0f;
  EXPECT_TRUE(light->occludes());
  EXPECT_EQ(light->occlusion_mask(), 6u);
  EXPECT_FLOAT_EQ(light->occlusion_strength(), 1.0f); // clamped
  EXPECT_FLOAT_EQ(light->occlusion_softness(), 4.0f);
  auto clone = std::dynamic_pointer_cast<genie::light_component>(light->clone_ptr());
  ASSERT_NE(clone, nullptr);
  EXPECT_TRUE(clone->occludes());
  EXPECT_EQ(clone->occlusion_mask(), 6u);
  EXPECT_FLOAT_EQ(clone->occlusion_max_distance(), 300.0f);
}

// ── Component ───────────────────────────────────────────────────────────────

TEST_F(OccluderTest, DefaultsAndCloneRoundTrip) {
  auto occ = dynamic::instantiate<genie::occluder_component>("genie"_key, "OccluderComponent"_key);
  ASSERT_NE(occ, nullptr);
  EXPECT_TRUE(occ->enabled());
  EXPECT_EQ(occ->light_mask(), 1u);
  EXPECT_EQ(occ->source(), genie::occluder_source::Auto);
  EXPECT_FLOAT_EQ(occ->footprint_depth(), 8.0f);

  (*occ)["source"_key] = "Footprint"_key;
  (*occ)["light_mask"_key] = int32_t{6};
  auto clone = std::dynamic_pointer_cast<genie::occluder_component>(occ->clone_ptr());
  ASSERT_NE(clone, nullptr);
  EXPECT_EQ(clone->source(), genie::occluder_source::Footprint);
  EXPECT_EQ(clone->light_mask(), 6u);
}

TEST_F(OccluderTest, AutoUsesTheImageOccluderWhenTheShownImageHasOne) {
  auto bare = make_object();
  auto* occ = add_occluder(*bare);
  EXPECT_EQ(occ->resolved_source(*bare), genie::occluder_source::Footprint);

  auto sprite_obj = make_object();
  occ = add_occluder(*sprite_obj);
  add_sprite(*sprite_obj, false);
  EXPECT_EQ(occ->resolved_source(*sprite_obj), genie::occluder_source::Footprint);

  genie::atlas_occluder box;
  box.box = {{0, 8}, {16, 16}};
  occ->set_image_occluder(box, {16, 16});
  EXPECT_EQ(occ->resolved_source(*sprite_obj), genie::occluder_source::Image);
  occ->set_image_occluder(std::nullopt, {16, 16});
  EXPECT_EQ(occ->resolved_source(*sprite_obj), genie::occluder_source::Footprint);
}

TEST_F(OccluderTest, EdgesAreWorldSpaceClosedAndClockwise) {
  auto obj = make_object({100, 50});
  auto* occ = add_box(*obj);
  std::vector<oc::edge> edges;
  ASSERT_TRUE(occ->append_edges(*obj, 7, edges));
  ASSERT_EQ(edges.size(), 4u);
  EXPECT_FLOAT_EQ(min_x(edges), 95.0f);
  EXPECT_FLOAT_EQ(max_x(edges), 105.0f);
  EXPECT_FLOAT_EQ(min_y(edges), 45.0f);
  EXPECT_EQ(edges[0].polygon, 7);
  EXPECT_TRUE(edges[0].closed);
  // Normalised clockwise on screen: positive shoelace.
  std::vector<genie::vec2> loop;
  for (const auto& e : edges)
    loop.push_back(e.a);
  EXPECT_GT(oc::shoelace(loop), 0.0f);
}

TEST_F(OccluderTest, ScaleAndRotationApplyToTheShape) {
  auto obj = make_object();
  auto* pose = dynamic_cast<genie::pose_component*>(obj->find_component("PoseComponent"_key));
  (*pose)["scale"_key] = std::vector<float>{2.0f, 3.0f};
  auto* occ = add_box(*obj);
  std::vector<oc::edge> edges;
  ASSERT_TRUE(occ->append_edges(*obj, 1, edges));
  EXPECT_FLOAT_EQ(max_x(edges), 10.0f);
  EXPECT_FLOAT_EQ(max_y(edges), 15.0f);

  (*pose)["scale"_key] = std::vector<float>{1.0f, 1.0f};
  (*pose)["rotation"_key] = 3.14159265f / 4.0f;
  edges.clear();
  ASSERT_TRUE(occ->append_edges(*obj, 1, edges));
  EXPECT_NEAR(max_x(edges), 5.0f * std::sqrt(2.0f), 1e-3f); // a rotated square's corner
}

TEST_F(OccluderTest, FootprintIsCentredOnTheFloorPointAndUsesTheSpriteWidth) {
  auto obj = make_object({100, 100});
  auto* pose = dynamic_cast<genie::pose_component*>(obj->find_component("PoseComponent"_key));
  (*pose)["sort_offset"_key] = std::vector<float>{0.0f, 20.0f};
  add_sprite(*obj, false);
  auto* occ = add_occluder(*obj);
  std::vector<oc::edge> edges;
  ASSERT_TRUE(occ->append_edges(*obj, 1, edges));
  EXPECT_FLOAT_EQ(min_x(edges), 84.0f); // sprite width 32
  EXPECT_FLOAT_EQ(max_x(edges), 116.0f);
  EXPECT_FLOAT_EQ(min_y(edges), 116.0f); // floor point y 120, depth 8
  EXPECT_FLOAT_EQ(max_y(edges), 124.0f);

  (*occ)["footprint_width"_key] = 10.0f;
  (*occ)["footprint_depth"_key] = 2.0f;
  edges.clear();
  ASSERT_TRUE(occ->append_edges(*obj, 1, edges));
  EXPECT_FLOAT_EQ(max_x(edges) - min_x(edges), 10.0f);
  EXPECT_FLOAT_EQ(max_y(edges) - min_y(edges), 2.0f);
}

TEST_F(OccluderTest, DisabledOrEmptyShapesAddNothingAndTheMaskIsKept) {
  auto obj = make_object();
  auto* occ = add_occluder(*obj);
  std::vector<oc::edge> edges;
  EXPECT_FALSE(occ->append_edges(*obj, 1, edges)); // no sprite and no footprint width
  (*occ)["source"_key] = "Footprint"_key;
  (*occ)["footprint_width"_key] = 10.0f;
  (*occ)["light_mask"_key] = int32_t{4};
  ASSERT_TRUE(occ->append_edges(*obj, 1, edges));
  EXPECT_EQ(edges[0].mask, 4u);
  (*occ)["enabled"_key] = false;
  edges.clear();
  EXPECT_FALSE(occ->append_edges(*obj, 1, edges));
  EXPECT_TRUE(edges.empty());
}

// ── Gathering ───────────────────────────────────────────────────────────────

TEST_F(OccluderTest, GatherFindsShapesInReachAndSkipsFarOnes) {
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto near_obj = make_object({0, 0});
  add_box(*near_obj);
  auto far_obj = make_object({1000, 1000});
  add_box(*far_obj);
  lyr->add_object("near"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(near_obj)});
  lyr->add_object("far"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(far_obj)});

  std::vector<oc::edge> edges;
  const int next = genie::gather_occluder_edges(*lyr, {{-50, -50}, {50, 50}}, edges, 5);
  EXPECT_EQ(edges.size(), 4u);
  EXPECT_EQ(next, 6);
  EXPECT_EQ(edges[0].polygon, 5);

  edges.clear();
  genie::gather_occluder_edges(*lyr, {{-5000, -5000}, {5000, 5000}}, edges);
  EXPECT_EQ(edges.size(), 8u);
  EXPECT_NE(edges.front().polygon, edges.back().polygon);
}

// spec/66 LGT-3: components read once give what gathering per asker gives.
TEST_F(OccluderTest, FrameOccludersGiveTheSameEdgesToEveryAsker) {
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  for (const auto& [name, at] : {std::pair{"a"_key, genie::vec2{0, 0}}, {"b"_key, genie::vec2{100, 0}},
           {"c"_key, genie::vec2{1000, 1000}}}) {
    auto obj = make_object(at);
    add_box(*obj);
    lyr->add_object(name, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  }
  genie::frame_occluders frame;
  for (const genie::rect& bounds : {genie::rect{{-50, -50}, {50, 50}}, genie::rect{{-500, -500}, {500, 500}},
           genie::rect{{2000, 2000}, {2001, 2001}}}) {
    std::vector<oc::edge> direct, shared;
    EXPECT_EQ(frame.gather(*lyr, bounds, shared, 7), genie::gather_occluder_edges(*lyr, bounds, direct, 7));
    ASSERT_EQ(shared.size(), direct.size());
    EXPECT_EQ(genie::hash_edges(shared), genie::hash_edges(direct));
    for (size_t i = 0; i < shared.size(); ++i)
      EXPECT_EQ(shared[i].polygon, direct[i].polygon) << i;
  }
}

TEST_F(OccluderTest, HashChangesWhenAnOccluderMoves) {
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = make_object({0, 0});
  add_box(*obj);
  lyr->add_object("o"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  const genie::rect all{{-500, -500}, {500, 500}};
  std::vector<oc::edge> a, b, c;
  genie::gather_occluder_edges(*lyr, all, a);
  genie::gather_occluder_edges(*lyr, all, b);
  EXPECT_EQ(genie::hash_edges(a), genie::hash_edges(b));
  auto* pose = dynamic_cast<genie::pose_component*>(obj->find_component("PoseComponent"_key));
  (*pose)["position"_key] = std::vector<float>{3.0f, 0.0f};
  genie::gather_occluder_edges(*lyr, all, c);
  EXPECT_NE(genie::hash_edges(a), genie::hash_edges(c));
}

// ── Image source ────────────────────────────────────────────────────────────

TEST_F(OccluderTest, ImageSourceMapsTheImageBoxOntoTheDrawnQuad) {
  auto obj = make_object({100, 100});
  add_sprite(*obj, /*flat=*/false); // width 32, height 48, centre pivot
  auto* occ = add_occluder(*obj);
  (*occ)["source"_key] = "Image"_key;
  std::vector<oc::edge> edges;
  EXPECT_FALSE(occ->append_edges(*obj, 1, edges)); // no image occluder known yet

  genie::atlas_occluder box;
  box.box = {{0, 8}, {16, 16}}; // the lower half of a 16 x 16 image
  occ->set_image_occluder(box, {16, 16});
  ASSERT_TRUE(occ->append_edges(*obj, 1, edges));
  EXPECT_EQ(edges.size(), 4u);
  EXPECT_FLOAT_EQ(min_x(edges), 84.0f); // 100 - 32/2
  EXPECT_FLOAT_EQ(max_x(edges), 116.0f);
  EXPECT_FLOAT_EQ(min_y(edges), 100.0f); // half way down the 48 high quad
  EXPECT_FLOAT_EQ(max_y(edges), 124.0f);
}

TEST_F(OccluderTest, ImageCircleBecomesAPolygonAndAFrameChangeSwapsTheShape) {
  auto obj = make_object();
  add_sprite(*obj, false);
  auto* occ = add_occluder(*obj);
  genie::atlas_occluder circle;
  circle.shape = genie::atlas_collider::kind::Circle;
  circle.centre = {8, 8};
  circle.radius = 4;
  occ->set_image_occluder(circle, {16, 16});
  std::vector<oc::edge> edges;
  ASSERT_TRUE(occ->append_edges(*obj, 1, edges));
  EXPECT_GE(edges.size(), 12u);
  EXPECT_NEAR(max_x(edges) - min_x(edges), 16.0f, 0.2f); // diameter 8 px at 32 / 16 = 2x scale
  EXPECT_NEAR(max_y(edges) - min_y(edges), 24.0f, 0.5f); // 48 / 16 = 3x scale vertically

  // A new frame brings a different shape, or none.
  genie::atlas_occluder box;
  box.box = {{0, 0}, {16, 16}};
  occ->set_image_occluder(box, {16, 16});
  edges.clear();
  ASSERT_TRUE(occ->append_edges(*obj, 1, edges));
  EXPECT_EQ(edges.size(), 4u);
  occ->set_image_occluder(std::nullopt, {16, 16});
  edges.clear();
  EXPECT_TRUE(occ->append_edges(*obj, 1, edges)); // Auto falls back to the sprite footprint
}

// ── The kept index (spec/66 LGT-3) ──────────────────────────────────────────

namespace {

/// The layer's edges from its index, and from an index made now.
void expect_current(genie::layer& lyr, const char* after) {
  const genie::rect all{{-5000, -5000}, {5000, 5000}};
  std::vector<oc::edge> kept, fresh;
  genie::gather_occluder_edges(lyr, all, kept);
  lyr.occluder_cache().reset();
  genie::gather_occluder_edges(lyr, all, fresh);
  EXPECT_EQ(genie::hash_edges(kept), genie::hash_edges(fresh)) << after;
}

} // namespace

// Fields are written without notice, so the index compares what it was made
// from: every input of an outline.
TEST_F(OccluderTest, TheKeptEdgesFollowEveryInput) {
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto parent = make_object({0, 0});
  auto obj = make_object({20, 0});
  auto* occ = add_box(*obj);
  (*occ)["footprint_width"_key] = 0.0f; // the sprite's width
  auto* sprite = add_sprite(*obj, /*flat=*/false);
  parent->add_child("o"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  lyr->add_object("p"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(parent)});
  expect_current(*lyr, "nothing");

  const auto pose_of = [](genie::object& o) {
    return dynamic_cast<genie::pose_component*>(o.find_component("PoseComponent"_key));
  };
  (*pose_of(*obj))["position"_key] = std::vector<float>{30.0f, 4.0f};
  expect_current(*lyr, "a move");
  (*pose_of(*parent))["position"_key] = std::vector<float>{-7.0f, 0.0f};
  expect_current(*lyr, "a move of the parent");
  (*pose_of(*obj))["sort_offset"_key] = std::vector<float>{0.0f, 6.0f};
  expect_current(*lyr, "the sort offset");
  (*sprite)["width"_key] = 64.0f;
  expect_current(*lyr, "the sprite's width");
  (*occ)["footprint_depth"_key] = 3.0f;
  expect_current(*lyr, "the depth");
  (*occ)["light_mask"_key] = int32_t{2};
  expect_current(*lyr, "the light mask");
  occ->set_image_occluder(genie::atlas_occluder{genie::atlas_collider::kind::Box, {{0, 0}, {8, 8}}}, {16, 16});
  expect_current(*lyr, "an image occluder");
  (*occ)["enabled"_key] = false;
  expect_current(*lyr, "disabling");
  (*occ)["enabled"_key] = true;
  obj->remove_component("OccluderComponent"_key);
  expect_current(*lyr, "removal");
  add_box(*parent);
  expect_current(*lyr, "another component");
}

TEST_F(OccluderTest, OnlyAChangedOccluderIsRebuilt) {
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto first = make_object({0, 0});
  auto second = make_object({100, 0});
  add_box(*first);
  add_box(*second);
  lyr->add_object("a"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(first)});
  lyr->add_object("b"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(second)});
  const genie::rect all{{-500, -500}, {500, 500}};
  std::vector<oc::edge> edges;
  genie::gather_occluder_edges(*lyr, all, edges);
  genie::gather_occluder_edges(*lyr, all, edges);
  EXPECT_EQ(genie::occluders_of_layer(*lyr).shapes_built(), 2u);

  auto* pose = dynamic_cast<genie::pose_component*>(second->find_component("PoseComponent"_key));
  (*pose)["position"_key] = std::vector<float>{120.0f, 0.0f};
  genie::gather_occluder_edges(*lyr, all, edges);
  EXPECT_EQ(genie::occluders_of_layer(*lyr).shapes_built(), 3u);
}

// spec/66 LGT-4: a light whose layer kept its revision needs no edges.
TEST_F(OccluderTest, TheRevisionChangesOnlyWithTheEdges) {
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto other = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = make_object({0, 0});
  auto* occ = add_box(*obj);
  auto plain = make_object({50, 0}); // occludes nothing
  lyr->add_object("a"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  lyr->add_object("b"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(plain)});
  // Each frame asks with its own frame_occluders.
  const auto revision = [](genie::layer& l) { return genie::frame_occluders{}.revision(l); };
  const auto move = [](genie::object& o, float x) {
    auto* pose = dynamic_cast<genie::pose_component*>(o.find_component("PoseComponent"_key));
    (*pose)["position"_key] = std::vector<float>{x, 0.0f};
  };

  uint64_t last = revision(*lyr);
  EXPECT_NE(last, 0u);
  EXPECT_NE(last, revision(*other)); // two layers never share one
  EXPECT_EQ(revision(*lyr), last);
  move(*plain, 60.0f);
  EXPECT_EQ(revision(*lyr), last);

  const auto expect_new = [&](const char* change) {
    const uint64_t now = revision(*lyr);
    EXPECT_NE(now, last) << change;
    last = now;
  };
  move(*obj, 5.0f);
  expect_new("a move");
  (*occ)["light_mask"_key] = int32_t{2};
  expect_new("the light mask");
  (*occ)["enabled"_key] = false;
  expect_new("disabling");
  (*occ)["enabled"_key] = true;
  expect_new("enabling");
  obj->remove_component("OccluderComponent"_key);
  expect_new("removal");
  EXPECT_EQ(revision(*lyr), last);
}
