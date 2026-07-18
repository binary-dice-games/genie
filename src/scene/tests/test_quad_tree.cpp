// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/scene/layer.hpp"
#include "src/scene/mesh_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/server/genie_registry.hpp"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace bison = bdg::bison;

namespace {

class QuadTreeTest : public ::testing::Test {
 protected:
  void SetUp() override { genie::register_engine_classes(); }
};

std::shared_ptr<genie::object> make_positioned_object(float x, float y, float width = 1.0f, float height = 1.0f,
                                                        int32_t grid_cols = 1, int32_t grid_rows = 1) {
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);

  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  (*pose)["position_x"_key] = x;
  (*pose)["position_y"_key] = y;
  obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});

  auto mesh = dynamic::instantiate<genie::mesh_component>("genie"_key, "MeshComponent"_key);
  (*mesh)["width"_key] = width;
  (*mesh)["height"_key] = height;
  (*mesh)["grid_cols"_key] = grid_cols;
  (*mesh)["grid_rows"_key] = grid_rows;
  obj->set_component("MeshComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});

  return obj;
}

/// @brief An object with a `pose_component` but no `mesh_component` -- pure
///        scene-graph plumbing that contributes no cells of its own, so
///        tests exercising dirty *propagation* to a child's cells aren't
///        also counting the parent's own (nonexistent) cells.
std::shared_ptr<genie::object> make_unmeshed_object(float x, float y) {
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  (*pose)["position_x"_key] = x;
  (*pose)["position_y"_key] = y;
  obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
  return obj;
}

} // namespace

// ── Basic query correctness ──────────────────────────────────────────────────

TEST_F(QuadTreeTest, QueryReturnsOnlyOverlappingObjects) {
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto near = make_positioned_object(0.0f, 0.0f);
  auto far = make_positioned_object(1000.0f, 1000.0f);
  genie::object* near_ptr = near.get();
  genie::object* far_ptr = far.get();

  game_layer->add_object("near"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(near)});
  game_layer->add_object("far"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(far)});

  auto hits = game_layer->query(genie::rect{{-5.0f, -5.0f}, {5.0f, 5.0f}});

  ASSERT_EQ(hits.size(), 1u);
  EXPECT_EQ(hits[0].obj, near_ptr);
  EXPECT_NE(hits[0].obj, far_ptr);
}

// ── Lazy build on first query ────────────────────────────────────────────────

TEST_F(QuadTreeTest, QueryLazilyBuildsWithoutAnExplicitRebuildCall) {
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = make_positioned_object(0.0f, 0.0f);
  game_layer->add_object("obj"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  // No rebuild_quad_tree() call here -- query() alone must build the index.
  auto hits = game_layer->query(genie::rect{{-5.0f, -5.0f}, {5.0f, 5.0f}});
  EXPECT_EQ(hits.size(), 1u);
}

// ── Dirty tracking via pose_component::set_position() ───────────────────────

TEST_F(QuadTreeTest, MovingAnObjectUpdatesSubsequentQueries) {
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = make_positioned_object(0.0f, 0.0f);
  genie::object* obj_ptr = obj.get();
  game_layer->add_object("obj"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  genie::rect near_query{{-5.0f, -5.0f}, {5.0f, 5.0f}};
  genie::rect far_query{{995.0f, 995.0f}, {1005.0f, 1005.0f}};

  EXPECT_EQ(game_layer->query(near_query).size(), 1u);
  EXPECT_EQ(game_layer->query(far_query).size(), 0u);

  auto* pose = dynamic_cast<genie::pose_component*>(obj_ptr->find_component("PoseComponent"_key));
  ASSERT_NE(pose, nullptr);
  pose->set_position(1000.0f, 1000.0f);

  EXPECT_EQ(game_layer->query(near_query).size(), 0u);
  auto far_hits = game_layer->query(far_query);
  ASSERT_EQ(far_hits.size(), 1u);
  EXPECT_EQ(far_hits[0].obj, obj_ptr);
}

TEST_F(QuadTreeTest, MovingAParentDirtiesItsChildrensCellsToo) {
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto parent = make_unmeshed_object(0.0f, 0.0f);
  genie::object* parent_ptr = parent.get();
  auto child = make_positioned_object(0.0f, 0.0f);
  genie::object* child_ptr = child.get();

  parent->add_child("child"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(child)});
  game_layer->add_object("parent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(parent)});

  genie::rect near_query{{-5.0f, -5.0f}, {5.0f, 5.0f}};
  genie::rect far_query{{995.0f, 995.0f}, {1005.0f, 1005.0f}};
  EXPECT_EQ(game_layer->query(near_query).size(), 1u);

  auto* parent_pose = dynamic_cast<genie::pose_component*>(parent_ptr->find_component("PoseComponent"_key));
  ASSERT_NE(parent_pose, nullptr);
  parent_pose->set_position(1000.0f, 1000.0f);

  EXPECT_EQ(game_layer->query(near_query).size(), 0u);
  auto far_hits = game_layer->query(far_query);
  ASSERT_EQ(far_hits.size(), 1u);
  EXPECT_EQ(far_hits[0].obj, child_ptr);
}

// ── Grid meshes produce multiple per-object cells ────────────────────────────

TEST_F(QuadTreeTest, GridMeshProducesOneCellPerGridEntry) {
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  // A 2x2 grid, 4 units wide/tall total, centered on the object's origin --
  // cells span [-2,-2]-[0,0], [0,-2]-[2,0], [-2,0]-[0,2], [0,0]-[2,2].
  auto obj = make_positioned_object(0.0f, 0.0f, /*width=*/4.0f, /*height=*/4.0f, /*grid_cols=*/2, /*grid_rows=*/2);
  genie::object* obj_ptr = obj.get();
  game_layer->add_object("obj"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  // The whole mesh's bounds: all 4 cells should be present.
  auto all_hits = game_layer->query(genie::rect{{-2.0f, -2.0f}, {2.0f, 2.0f}});
  ASSERT_EQ(all_hits.size(), 4u);
  std::vector<std::uint16_t> cell_indices;
  for (const auto& hit : all_hits) {
    EXPECT_EQ(hit.obj, obj_ptr);
    cell_indices.push_back(hit.cell_index);
  }
  std::sort(cell_indices.begin(), cell_indices.end());
  EXPECT_EQ(cell_indices, (std::vector<std::uint16_t>{0, 1, 2, 3}));

  // Querying only the lower-right quadrant [0,0]-[2,2] hits exactly cell 3
  // (row 1, col 1 in the row-major layout local_cell_rect() documents).
  auto quadrant_hits = game_layer->query(genie::rect{{0.5f, 0.5f}, {1.5f, 1.5f}});
  ASSERT_EQ(quadrant_hits.size(), 1u);
  EXPECT_EQ(quadrant_hits[0].cell_index, 3u);
}

// ── remove_subtree() ─────────────────────────────────────────────────────────

TEST_F(QuadTreeTest, RemoveSubtreeEvictsTheObjectsCellsFromSubsequentQueries) {
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = make_positioned_object(0.0f, 0.0f);
  genie::object* obj_ptr = obj.get();
  game_layer->add_object("obj"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  genie::rect near_query{{-5.0f, -5.0f}, {5.0f, 5.0f}};
  ASSERT_EQ(game_layer->query(near_query).size(), 1u);

  game_layer->remove_subtree(*obj_ptr);
  EXPECT_EQ(game_layer->query(near_query).size(), 0u);
}

TEST_F(QuadTreeTest, RemoveSubtreeEvictsDescendantCellsToo) {
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto parent = make_unmeshed_object(0.0f, 0.0f);
  genie::object* parent_ptr = parent.get();
  auto child = make_positioned_object(0.0f, 0.0f);

  parent->add_child("child"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(child)});
  game_layer->add_object("parent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(parent)});

  genie::rect near_query{{-5.0f, -5.0f}, {5.0f, 5.0f}};
  ASSERT_EQ(game_layer->query(near_query).size(), 1u);

  game_layer->remove_subtree(*parent_ptr);
  EXPECT_EQ(game_layer->query(near_query).size(), 0u);
}

TEST_F(QuadTreeTest, RemoveSubtreeIsANoOpForAnObjectNeverQueried) {
  // No query()/rebuild_quad_tree() call happened yet, so object_entries_ is
  // empty -- remove_subtree() must not crash when there's nothing to evict.
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = make_positioned_object(0.0f, 0.0f);
  genie::object* obj_ptr = obj.get();
  game_layer->add_object("obj"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  EXPECT_NO_THROW(game_layer->remove_subtree(*obj_ptr));
}
