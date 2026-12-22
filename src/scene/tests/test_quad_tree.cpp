// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/scene/layer.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/server/genie_registry.hpp"
#include "src/spatial/quad_tree.hpp"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <random>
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
  pose->set_position(x, y);
  obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});

  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  (*mesh)["width"_key] = width;
  (*mesh)["height"_key] = height;
  (*mesh)["grid_cols"_key] = grid_cols;
  (*mesh)["grid_rows"_key] = grid_rows;
  obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});

  return obj;
}

/// @brief An object with a `pose_component` but no `sprite_component` -- pure
///        scene-graph plumbing that contributes no cells of its own, so
///        tests exercising dirty *propagation* to a child's cells aren't
///        also counting the parent's own (nonexistent) cells.
std::shared_ptr<genie::object> make_unmeshed_object(float x, float y) {
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  pose->set_position(x, y);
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

TEST_F(QuadTreeTest, ALoadedObjectsPoseReindexesItsSubtree) {
  // Components deserialized with a scene carry no owner link until the
  // layer links its objects (link_parents()).
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto parent = make_unmeshed_object(0.0f, 0.0f);
  auto child = make_positioned_object(0.0f, 0.0f);
  genie::object* child_ptr = child.get();
  parent->add_child("child"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(child)});
  auto* parent_pose = dynamic_cast<genie::pose_component*>(parent->find_component("PoseComponent"_key));
  ASSERT_NE(parent_pose, nullptr);
  parent_pose->setUserdata(nullptr); // as deserialized
  game_layer->add_object("parent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(parent)});

  genie::rect near_query{{-5.0f, -5.0f}, {5.0f, 5.0f}};
  genie::rect far_query{{995.0f, 995.0f}, {1005.0f, 1005.0f}};
  EXPECT_EQ(game_layer->query(near_query).size(), 1u);
  parent_pose->set_position(1000.0f, 1000.0f);
  EXPECT_EQ(game_layer->query(near_query).size(), 0u) << "the child's stale cell is gone";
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

// ── Mesh pivot (spec/27_sprite_sorting step 3) ───────────────────────────────

TEST_F(QuadTreeTest, QueryFindsMeshByPivotedBounds) {
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = make_positioned_object(0.0f, 0.0f, 2.0f, 10.0f);
  auto* mesh = dynamic_cast<genie::sprite_component*>(obj->find_component("SpriteComponent"_key));
  (*mesh)["pivot"_key] = std::vector<float>{0.5f, 1.0f}; // feet at the origin
  game_layer->add_object("tree"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  EXPECT_EQ(game_layer->query(genie::rect{{-0.1f, -8.1f}, {0.1f, -7.9f}}).size(), 1u);
  EXPECT_EQ(game_layer->query(genie::rect{{-0.1f, 2.9f}, {0.1f, 3.1f}}).size(), 0u);
}

TEST_F(QuadTreeTest, SetImagePivotMovesQueriedBounds) {
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = make_positioned_object(0.0f, 0.0f, 2.0f, 10.0f);
  auto* mesh = dynamic_cast<genie::sprite_component*>(obj->find_component("SpriteComponent"_key));
  (*mesh)["pivot_source"_key] = "Image"_key;
  game_layer->add_object("tree"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  const genie::rect below{{-0.1f, 2.9f}, {0.1f, 3.1f}};
  ASSERT_EQ(game_layer->query(below).size(), 1u); // centred: spans y [-5, 5]

  mesh->set_image_pivot({0.5f, 1.0f}); // now spans y [-10, 0]
  EXPECT_EQ(game_layer->query(below).size(), 0u);
  EXPECT_EQ(game_layer->query(genie::rect{{-0.1f, -9.1f}, {0.1f, -8.9f}}).size(), 1u);
}

// ── Loose quad tree (spec/59_main_loop_performance step 4) ──────────────────

namespace {

/// @brief Indices of @p boxes (skipping @p removed) overlapping @p query,
///        sorted: the brute-force reference for `quad_tree::query()`.
std::vector<int> brute_force_overlaps(const std::vector<genie::rect>& boxes, const std::vector<bool>& removed,
    const genie::rect& query) {
  std::vector<int> out;
  for (int i = 0; i < static_cast<int>(boxes.size()); ++i)
    if (!removed[i] && boxes[i].intersects(query))
      out.push_back(i);
  return out;
}

} // namespace

TEST(LooseQuadTreeTest, QueryMatchesBruteForceAcrossSizesAndSplitLines) {
  std::mt19937 rng(7);
  std::uniform_real_distribution<float> pos(-5000.0f, 5000.0f);
  std::uniform_real_distribution<float> large(0.0f, 3000.0f);
  std::uniform_real_distribution<float> small(0.0f, 40.0f);
  genie::quad_tree<int> tree(genie::rect{{-1e6f, -1e6f}, {1e6f, 1e6f}});
  std::vector<genie::rect> boxes;
  std::vector<genie::quad_tree<int>::id_t> ids;
  std::vector<bool> removed;
  for (int i = 0; i < 3000; ++i) {
    const bool big = i % 10 == 0;
    float x = pos(rng);
    const float y = pos(rng);
    const float w = big ? large(rng) : small(rng);
    const float h = big ? large(rng) : small(rng);
    if (i % 7 == 0)
      x = -w * 0.5f; // straddles the root's split line x = 0
    boxes.push_back({{x, y}, {x + w, y + h}});
    ids.push_back(tree.insert(boxes.back(), i));
    removed.push_back(false);
  }
  for (int i = 0; i < 3000; i += 3) {
    tree.remove(ids[i]);
    removed[i] = true;
  }
  for (int q = 0; q < 200; ++q) {
    const float x = pos(rng);
    const float y = pos(rng);
    const genie::rect query{{x, y}, {x + large(rng), y + large(rng)}};
    std::vector<int> found;
    tree.query(query, found);
    std::sort(found.begin(), found.end());
    ASSERT_EQ(found, brute_force_overlaps(boxes, removed, query)) << "query " << q;
  }
}

TEST(LooseQuadTreeTest, EntriesAcrossTheRootSplitLinesSinkBelowTheRoot) {
  genie::quad_tree<int> tree(genie::rect{{-1e6f, -1e6f}, {1e6f, 1e6f}});
  tree.insert(genie::rect{{-16.0f, -16.0f}, {16.0f, 16.0f}}, 0); // on both split lines
  tree.insert(genie::rect{{-1.0f, 500.0f}, {1.0f, 532.0f}}, 1);  // on x = 0
  EXPECT_EQ(tree.debug_root_entries(), 0u);
  std::vector<int> found;
  tree.query(genie::rect{{-1.0f, -1.0f}, {1.0f, 1.0f}}, found);
  EXPECT_EQ(found, std::vector<int>{0});
}

TEST(LooseQuadTreeTest, EntriesOutsideTheRootAreStillFound) {
  genie::quad_tree<int> tree(genie::rect{{-100.0f, -100.0f}, {100.0f, 100.0f}});
  tree.insert(genie::rect{{1000.0f, 1000.0f}, {1010.0f, 1010.0f}}, 7);
  std::vector<int> found;
  tree.query(genie::rect{{1005.0f, 1005.0f}, {1006.0f, 1006.0f}}, found);
  EXPECT_EQ(found, std::vector<int>{7});
}

TEST_F(QuadTreeTest, QueryIntoReusesAndClearsTheOutputVector) {
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  game_layer->add_object("a"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(make_positioned_object(0.0f, 0.0f))});
  std::vector<genie::mesh_cell_ref> cells(5);
  game_layer->query(genie::rect{{-1.0f, -1.0f}, {1.0f, 1.0f}}, cells);
  EXPECT_EQ(cells.size(), 1u);
  game_layer->query(genie::rect{{50.0f, 50.0f}, {51.0f, 51.0f}}, cells);
  EXPECT_TRUE(cells.empty());
}
