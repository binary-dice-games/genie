// MIT License © 2026 Binary Dice Games
/// @file test_sort_order.cpp
/// @brief sort_cells()/group_key()/rank_depth() (spec/27_sprite_sorting
///        step 5).
#include <gtest/gtest.h>

#include "src/scene/layer.hpp"
#include "src/scene/mesh_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/sort_order.hpp"
#include "src/server/genie_registry.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <random>
#include <string>
#include <vector>

using namespace bdg::bison;

namespace genie = bdg::genie;

namespace {

class SortOrderTest : public ::testing::Test {
 protected:
  void SetUp() override {
    genie::register_engine_classes();
    lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    (*lyr)["sort_mode"_key] = "YSort"_key;
  }

  /// @brief A 1x1-meshed object at (@p x, @p y), optionally added to the
  ///        layer under @p name.
  std::shared_ptr<genie::object> make(const std::string& name, float x, float y, bool add = true) {
    auto obj = genie::object::create(name);
    auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
    pose->set_position(x, y);
    obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
    auto mesh = dynamic::instantiate<genie::mesh_component>("genie"_key, "MeshComponent"_key);
    (*mesh)["width"_key] = 1.0f;
    (*mesh)["height"_key] = 1.0f;
    obj->set_component("MeshComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
    if (add) {
      lyr->add_object(bdg::bison::key_t{name}, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
      lyr->mark_dirty(*obj); // inserted even if the quad-tree is already built
    }
    return obj;
  }

  static genie::pose_component& pose_of(genie::object& obj) {
    return *dynamic_cast<genie::pose_component*>(obj.find_component("PoseComponent"_key));
  }

  /// @brief Every cell of the layer, sorted; returns the object names.
  std::vector<std::string> sorted_names(std::vector<genie::sort_rank>* ranks = nullptr) {
    auto cells = lyr->query(genie::rect{{-1e5f, -1e5f}, {1e5f, 1e5f}});
    genie::sort_cells(*lyr, cells, ranks);
    std::vector<std::string> out;
    for (auto& c : cells)
      out.push_back(c.obj->get_as<std::string>("name"_key, ""));
    return out;
  }

  std::shared_ptr<genie::layer> lyr;
};

using names = std::vector<std::string>;

} // namespace

TEST_F(SortOrderTest, YSortOrdersByFeetY) {
  make("low", 0.0f, 50.0f);
  make("high", 0.0f, -50.0f);
  make("mid", 0.0f, 0.0f);
  EXPECT_EQ(sorted_names(), (names{"high", "mid", "low"}));
}

TEST_F(SortOrderTest, SortOrderBeatsY) {
  auto torch = make("torch", 0.0f, -50.0f);
  make("hero", 0.0f, 50.0f);
  (*torch->find_component("PoseComponent"_key))["sort_order"_key] = int32_t{1};
  EXPECT_EQ(sorted_names(), (names{"hero", "torch"}));
}

TEST_F(SortOrderTest, EqualYTieBreaksByXThenId) {
  make("right", 10.0f, 0.0f);
  make("left", -10.0f, 0.0f);
  EXPECT_EQ(sorted_names(), (names{"left", "right"}));
  auto a = make("a", 0.0f, 20.0f);
  auto b = make("b", 0.0f, 20.0f);
  auto order = sorted_names();
  ASSERT_EQ(order.size(), 4u);
  const bool a_first = a->id().id < b->id().id;
  EXPECT_EQ(order[2], a_first ? "a" : "b");
  EXPECT_EQ(order[3], a_first ? "b" : "a");
}

TEST_F(SortOrderTest, ResultIndependentOfInputOrder) {
  for (int i = 0; i < 12; ++i)
    make("o" + std::to_string(i), float(i % 3), float((i * 7) % 5));
  auto cells = lyr->query(genie::rect{{-1e5f, -1e5f}, {1e5f, 1e5f}});
  auto reference = cells;
  genie::sort_cells(*lyr, reference);
  std::mt19937 rng(42);
  for (int round = 0; round < 5; ++round) {
    auto shuffled = cells;
    std::shuffle(shuffled.begin(), shuffled.end(), rng);
    genie::sort_cells(*lyr, shuffled);
    for (size_t i = 0; i < reference.size(); ++i)
      EXPECT_EQ(shuffled[i].obj, reference[i].obj) << "round " << round << " index " << i;
  }
}

TEST_F(SortOrderTest, ChildrenStayWithTheirGroup) {
  auto hero = make("hero", 0.0f, 0.0f);
  auto weapon = make("weapon", 0.0f, 40.0f, /*add=*/false); // local y: far below a tree
  hero->add_child("weapon"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(weapon)});
  lyr->link_objects();
  make("tree", 0.0f, 20.0f);
  // The weapon would sort after the tree on its own y; grouped, it follows
  // the hero, which is above the tree.
  EXPECT_EQ(sorted_names(), (names{"hero", "weapon", "tree"}));
}

TEST_F(SortOrderTest, ChildrenOrderBySortOrderThenHierarchy) {
  auto hero = make("hero", 0.0f, 0.0f);
  auto shadow = make("shadow", 0.0f, 0.0f, false);
  auto sword = make("sword", 0.0f, 0.0f, false);
  (*shadow)["sibling_order"_key] = int32_t{1};
  (*sword)["sibling_order"_key] = int32_t{0};
  (*shadow->find_component("PoseComponent"_key))["sort_order"_key] = int32_t{-1};
  hero->add_child("shadow"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(shadow)});
  hero->add_child("sword"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(sword)});
  lyr->link_objects();
  std::vector<genie::sort_rank> ranks;
  EXPECT_EQ(sorted_names(&ranks), (names{"hero", "shadow", "sword"}));
  ASSERT_EQ(ranks.size(), 3u);
  EXPECT_EQ(ranks[0].group_count, 1);
  EXPECT_EQ(ranks[2].item, 2);
  EXPECT_EQ(ranks[2].item_count, 3);
}

TEST_F(SortOrderTest, SortOffsetFollowsScaleAndRotation) {
  auto obj = make("obj", 10.0f, 0.0f);
  auto& pose = pose_of(*obj);
  pose["sort_offset"_key] = std::vector<float>{0.0f, 2.0f};
  pose.set_scale(3.0f, 3.0f);
  genie::vec2 p = genie::sort_point(*obj);
  EXPECT_NEAR(p.x, 10.0f, 1e-4f);
  EXPECT_NEAR(p.y, 6.0f, 1e-4f);
  pose.set_rotation(static_cast<float>(M_PI) * 0.5f);
  p = genie::sort_point(*obj);
  EXPECT_NEAR(std::abs(p.x - 10.0f), 6.0f, 1e-3f); // rotated onto the x axis
  EXPECT_NEAR(p.y, 0.0f, 1e-3f);
}

TEST_F(SortOrderTest, AxisModeIsometric) {
  (*lyr)["sort_mode"_key] = "Axis"_key;
  (*lyr)["sort_axis"_key] = std::vector<float>{1.0f, 1.0f};
  make("east", 30.0f, 0.0f);   // projection 30
  make("south", 0.0f, 20.0f);  // projection 20
  make("origin", 0.0f, 0.0f);  // 0
  EXPECT_EQ(sorted_names(), (names{"origin", "south", "east"}));
}

TEST_F(SortOrderTest, ZeroAxisFallsBackToY) {
  (*lyr)["sort_axis"_key] = std::vector<float>{0.0f, 0.0f};
  genie::vec2 axis = lyr->sort_axis();
  EXPECT_FLOAT_EQ(axis.x, 0.0f);
  EXPECT_FLOAT_EQ(axis.y, 1.0f);
}

TEST_F(SortOrderTest, IndexModeFollowsObjectsOrder) {
  (*lyr)["sort_mode"_key] = "Index"_key;
  auto a = make("a", 0.0f, 100.0f);
  auto b = make("b", 0.0f, 0.0f);
  (*a)["sibling_order"_key] = int32_t{0};
  (*b)["sibling_order"_key] = int32_t{1};
  EXPECT_EQ(sorted_names(), (names{"a", "b"}));
  (*a)["sibling_order"_key] = int32_t{2};
  EXPECT_EQ(sorted_names(), (names{"b", "a"}));
}

// ── Depth mode (spec/28_unified_deferred_rendering step 3) ──────────────────

TEST_F(SortOrderTest, DepthLayerSortsByDepthDescending) {
  (*lyr)["sort_mode"_key] = "Depth"_key;
  auto near = make("near", 0.0f, 50.0f);
  auto far = make("far", 0.0f, -50.0f);
  auto mid = make("mid", 0.0f, 0.0f);
  pose_of(*near)["depth"_key] = 0.1f;
  pose_of(*far)["depth"_key] = 0.9f;
  pose_of(*mid)["depth"_key] = 0.5f;
  std::vector<genie::sort_rank> ranks{genie::sort_rank{}};
  EXPECT_EQ(sorted_names(&ranks), (names{"far", "mid", "near"}));
  EXPECT_TRUE(ranks.empty());
  EXPECT_EQ(genie::layer_sort_mode(*lyr), genie::sort_mode::Depth);
  // A missing or unknown mode is Depth too.
  auto fresh = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  EXPECT_EQ(genie::layer_sort_mode(*fresh), genie::sort_mode::Depth);
}

TEST_F(SortOrderTest, DepthLayerTiesBreakById) {
  (*lyr)["sort_mode"_key] = "Depth"_key;
  auto a = make("a", 0.0f, 0.0f);
  auto b = make("b", 5.0f, -5.0f);
  auto order = sorted_names();
  ASSERT_EQ(order.size(), 2u);
  const bool a_first = a->id().id < b->id().id;
  EXPECT_EQ(order[0], a_first ? "a" : "b");
  // Independent of the input order.
  auto cells = lyr->query(genie::rect{{-1e5f, -1e5f}, {1e5f, 1e5f}});
  std::reverse(cells.begin(), cells.end());
  genie::sort_cells(*lyr, cells);
  EXPECT_EQ(cells[0].obj->get_as<std::string>("name"_key, ""), order[0]);
}

TEST_F(SortOrderTest, DepthLayerEmitterCellFollowsItsObject) {
  (*lyr)["sort_mode"_key] = "Depth"_key;
  auto back = make("back", 0.0f, 0.0f);
  auto front = make("front", 0.0f, 0.0f);
  pose_of(*back)["depth"_key] = 0.8f;
  pose_of(*front)["depth"_key] = 0.2f;
  auto cells = lyr->query(genie::rect{{-1e5f, -1e5f}, {1e5f, 1e5f}});
  cells.insert(cells.begin(), genie::mesh_cell_ref{back.get(), genie::kEmitterCell});
  genie::sort_cells(*lyr, cells);
  ASSERT_EQ(cells.size(), 3u);
  EXPECT_EQ(cells[0].obj, back.get());
  EXPECT_EQ(cells[0].cell_index, 0);
  EXPECT_EQ(cells[1].obj, back.get());
  EXPECT_EQ(cells[1].cell_index, genie::kEmitterCell);
  EXPECT_EQ(cells[2].obj, front.get());
}

TEST_F(SortOrderTest, RankDepthStrictlyDecreasesInDrawOrder) {
  for (int i = 0; i < 5; ++i)
    make("o" + std::to_string(i), 0.0f, float(i * 10));
  auto hero = make("hero", 0.0f, 25.0f);
  auto sword = make("sword", 0.0f, 0.0f, false);
  hero->add_child("sword"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(sword)});
  lyr->link_objects();
  lyr->mark_dirty(*hero);
  std::vector<genie::sort_rank> ranks;
  ASSERT_EQ(sorted_names(&ranks).size(), 7u);
  float previous = 1.0f;
  for (const auto& r : ranks) {
    const float d = genie::rank_depth(r);
    EXPECT_GT(d, 0.0f);
    EXPECT_LT(d, previous) << "later (front) items must be nearer";
    previous = d;
  }
}

TEST_F(SortOrderTest, LayerDepthSlicesAreOrderedAndDisjoint) {
  const int n = 4;
  float previous_near = 2.0f;
  for (int i = 0; i < n; ++i) {
    genie::depth_slice slice = genie::layer_depth_slice(i, n);
    EXPECT_GT(slice.size, 0.0f);
    // Layer i's farthest depth is strictly nearer than layer i-1's nearest.
    EXPECT_LT(slice.near_depth + slice.size, previous_near);
    previous_near = slice.near_depth;
  }
  EXPECT_LT(genie::layer_depth_slice(0, n).map(1.0f), genie::kMaxSliceDepth);
  EXPECT_GT(genie::layer_depth_slice(0, n).map(1.0f), genie::kMaxSliceDepth * 0.99f);
  EXPECT_NEAR(genie::layer_depth_slice(n - 1, n).map(0.0f), 0.0f, 1e-6f);
  // A back layer's nearest depth is behind a front layer's farthest.
  EXPECT_GT(genie::layer_depth_slice(0, 2).map(0.0f), genie::layer_depth_slice(1, 2).map(1.0f));
}

TEST_F(SortOrderTest, DepthSliceMapClampsIntoSlice) {
  genie::depth_slice slice = genie::layer_depth_slice(1, 3);
  EXPECT_FLOAT_EQ(slice.map(-5.0f), slice.near_depth);
  EXPECT_FLOAT_EQ(slice.map(7.0f), slice.near_depth + slice.size);
  EXPECT_FLOAT_EQ(slice.map(std::nanf("")), slice.near_depth);
  EXPECT_FLOAT_EQ(slice.map(0.5f), slice.near_depth + 0.5f * slice.size);
}

TEST_F(SortOrderTest, EmitterCellSortsAfterItsObjectsCells) {
  auto fire = make("fire", 0.0f, 0.0f);
  make("tree", 0.0f, 10.0f);
  auto cells = lyr->query(genie::rect{{-1e5f, -1e5f}, {1e5f, 1e5f}});
  cells.insert(cells.begin(), genie::mesh_cell_ref{fire.get(), genie::kEmitterCell});
  std::vector<genie::sort_rank> ranks;
  genie::sort_cells(*lyr, cells, &ranks);
  ASSERT_EQ(cells.size(), 3u);
  // The particles are an item of their own, just in front of the sprite.
  EXPECT_EQ(ranks[1].item, ranks[0].item + 1);
  EXPECT_LT(genie::rank_depth(ranks[1]), genie::rank_depth(ranks[0]));
  EXPECT_EQ(cells[0].obj, fire.get());
  EXPECT_NE(cells[0].cell_index, genie::kEmitterCell);
  EXPECT_EQ(cells[1].obj, fire.get());
  EXPECT_EQ(cells[1].cell_index, genie::kEmitterCell);
}
