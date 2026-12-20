// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/scene/layer.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"

#include <memory>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace bison = bdg::bison;

namespace {

class ComponentIndexTest : public ::testing::Test {
 protected:
  void SetUp() override { genie::register_engine_classes(); }
};

std::shared_ptr<genie::object> make_object_with_pose() {
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
  return obj;
}

} // namespace

// ── Basic query correctness ──────────────────────────────────────────────────

TEST_F(ComponentIndexTest, ForEachComponentFindsAnAttachedComponent) {
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = make_object_with_pose();
  genie::object* obj_ptr = obj.get();
  // No explicit rebuild call anywhere -- for_each_component() alone must
  // build the index, mirroring QuadTreeTest.QueryLazilyBuildsWithoutAnExplicitRebuildCall.
  game_layer->add_object("obj"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  int count = 0;
  genie::object* visited = nullptr;
  game_layer->for_each_component<genie::pose_component>(
      "PoseComponent"_key, [&](genie::object& o, genie::pose_component&) {
        ++count;
        visited = &o;
      });

  EXPECT_EQ(count, 1);
  EXPECT_EQ(visited, obj_ptr);
}

TEST_F(ComponentIndexTest, ForEachComponentSkipsOtherClasses) {
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = make_object_with_pose();
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
  game_layer->add_object("obj"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  int pose_count = 0;
  game_layer->for_each_component<genie::pose_component>(
      "PoseComponent"_key, [&](genie::object&, genie::pose_component&) { ++pose_count; });
  EXPECT_EQ(pose_count, 1);

  int mesh_count = 0;
  game_layer->for_each_component<genie::sprite_component>(
      "SpriteComponent"_key, [&](genie::object&, genie::sprite_component&) { ++mesh_count; });
  EXPECT_EQ(mesh_count, 1);
}

// ── Attach-side coarse invalidation ──────────────────────────────────────────

TEST_F(ComponentIndexTest, ComponentAttachedBeforeLayerAttachIsStillFound) {
  // Real-world construction order: build up an object's components before
  // it's ever attached to a layer (owning_layer is null at set_component()
  // time, so only link_objects()'s coarse invalidate -- not
  // set_component()'s own -- can make this case work).
  auto obj = make_object_with_pose();
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  game_layer->add_object("obj"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  int count = 0;
  game_layer->for_each_component<genie::pose_component>(
      "PoseComponent"_key, [&](genie::object&, genie::pose_component&) { ++count; });
  EXPECT_EQ(count, 1);
}

TEST_F(ComponentIndexTest, SetComponentOnAnAttachedObjectIsPickedUpByTheNextQuery) {
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  genie::object* obj_ptr = obj.get();
  game_layer->add_object("obj"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  // Force a build with nothing attached yet.
  int before = 0;
  game_layer->for_each_component<genie::sprite_component>(
      "SpriteComponent"_key, [&](genie::object&, genie::sprite_component&) { ++before; });
  EXPECT_EQ(before, 0);

  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  obj_ptr->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});

  int after = 0;
  game_layer->for_each_component<genie::sprite_component>(
      "SpriteComponent"_key, [&](genie::object&, genie::sprite_component&) { ++after; });
  EXPECT_EQ(after, 1);
}

// ── Detach-side precise eviction ─────────────────────────────────────────────

TEST_F(ComponentIndexTest, RemoveComponentEvictsItFromSubsequentQueries) {
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  genie::object* obj_ptr = obj.get();
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
  game_layer->add_object("obj"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  int before = 0;
  game_layer->for_each_component<genie::sprite_component>(
      "SpriteComponent"_key, [&](genie::object&, genie::sprite_component&) { ++before; });
  EXPECT_EQ(before, 1);

  obj_ptr->remove_component("SpriteComponent"_key);

  int after = 0;
  game_layer->for_each_component<genie::sprite_component>(
      "SpriteComponent"_key, [&](genie::object&, genie::sprite_component&) { ++after; });
  EXPECT_EQ(after, 0);
}

TEST_F(ComponentIndexTest, RemoveSubtreeEvictsComponentsToo) {
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);

  auto parent = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  genie::object* parent_ptr = parent.get();
  auto parent_mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  parent->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(parent_mesh)});

  auto child = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto child_mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  child->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(child_mesh)});

  parent->add_child("child"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(child)});
  game_layer->add_object("parent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(parent)});

  int before = 0;
  game_layer->for_each_component<genie::sprite_component>(
      "SpriteComponent"_key, [&](genie::object&, genie::sprite_component&) { ++before; });
  EXPECT_EQ(before, 2);

  game_layer->remove_subtree(*parent_ptr);

  int after = 0;
  game_layer->for_each_component<genie::sprite_component>(
      "SpriteComponent"_key, [&](genie::object&, genie::sprite_component&) { ++after; });
  EXPECT_EQ(after, 0);
}

TEST_F(ComponentIndexTest, ReparentToADifferentLayerMovesComponentVisibility) {
  auto layer_a = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto layer_b = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);

  auto obj = make_object_with_pose();
  genie::object* obj_ptr = obj.get();
  dynamic_ptr obj_dp{std::static_pointer_cast<dynamic>(obj)};
  layer_a->add_object("obj"_key, obj_dp);

  int a_count = 0;
  layer_a->for_each_component<genie::pose_component>(
      "PoseComponent"_key, [&](genie::object&, genie::pose_component&) { ++a_count; });
  EXPECT_EQ(a_count, 1);

  // Same evict-before-erase, then attach-into-new-layer sequence
  // reparent_object_command uses (src/editor/editor_command.cpp).
  layer_a->remove_subtree(*obj_ptr);
  genie::remove_collection_entry(*layer_a, "objects"_key, "obj"_key);
  layer_b->add_object("obj"_key, obj_dp);

  int a_count_after = 0;
  layer_a->for_each_component<genie::pose_component>(
      "PoseComponent"_key, [&](genie::object&, genie::pose_component&) { ++a_count_after; });
  EXPECT_EQ(a_count_after, 0);

  int b_count = 0;
  layer_b->for_each_component<genie::pose_component>(
      "PoseComponent"_key, [&](genie::object&, genie::pose_component&) { ++b_count; });
  EXPECT_EQ(b_count, 1);
}

// ── scene::for_each_component() visibility semantics ─────────────────────────

TEST_F(ComponentIndexTest, SceneForEachComponentSkipsInvisibleLayers) {
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);

  auto visible_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  visible_layer->add_object("obj"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(make_object_with_pose())});
  sc->add_layer("visible"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(visible_layer)});

  auto hidden_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  (*hidden_layer)["visible"_key] = false;
  hidden_layer->add_object("obj"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(make_object_with_pose())});
  sc->add_layer("hidden"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(hidden_layer)});

  int count = 0;
  sc->for_each_component<genie::pose_component>(
      "PoseComponent"_key, [&](genie::layer&, genie::object&, genie::pose_component&) { ++count; });
  EXPECT_EQ(count, 1);
}

// ── Change counters (spec/59_main_loop_performance/DESIGN.md 3.1) ───────────

TEST_F(ComponentIndexTest, ComponentGenerationChangesOnStructureNotOnQueries) {
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = make_object_with_pose();
  game_layer->add_object("obj"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});

  auto visit = [&] {
    game_layer->for_each_component<genie::pose_component>("PoseComponent"_key,
        [](genie::object&, genie::pose_component&) {});
  };
  visit();
  const std::uint64_t built = game_layer->component_generation();
  visit();
  EXPECT_EQ(game_layer->component_generation(), built) << "a query must not change the generation";

  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
  const std::uint64_t added = game_layer->component_generation();
  EXPECT_NE(added, built);

  obj->remove_component("SpriteComponent"_key);
  const std::uint64_t removed = game_layer->component_generation();
  EXPECT_NE(removed, added);

  visit();
  game_layer->remove_subtree(*obj);
  EXPECT_NE(game_layer->component_generation(), removed);
}

TEST_F(ComponentIndexTest, SceneComponentGenerationFollowsLayersAndVisibility) {
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  sc->add_layer("game"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(game_layer)});
  const std::uint64_t one_layer = sc->component_generation();
  EXPECT_EQ(sc->component_generation(), one_layer);

  game_layer->add_object("obj"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(make_object_with_pose())});
  const std::uint64_t with_object = sc->component_generation();
  EXPECT_NE(with_object, one_layer);

  (*game_layer)["visible"_key] = false;
  EXPECT_NE(sc->component_generation(), with_object);
  (*game_layer)["visible"_key] = true;
  EXPECT_EQ(sc->component_generation(), with_object);

  auto other = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  sc->add_layer("other"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(other)});
  EXPECT_NE(sc->component_generation(), with_object);
}
