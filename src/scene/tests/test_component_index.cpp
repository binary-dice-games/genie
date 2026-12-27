// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/net/replicator.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/text_component.hpp"
#include "src/server/genie_registry.hpp"

#include <algorithm>
#include <memory>
#include <vector>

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

// ── Incremental structural changes (spec/59_main_loop_performance 3.4) ─────

namespace {

dynamic_ptr as_ptr(const std::shared_ptr<genie::object>& obj) {
  return dynamic_ptr{std::static_pointer_cast<dynamic>(obj)};
}

std::vector<genie::object*> pose_owners(genie::layer& lyr) {
  std::vector<genie::object*> out;
  lyr.for_each_component<genie::pose_component>("PoseComponent"_key,
      [&out](genie::object& o, genie::pose_component&) { out.push_back(&o); });
  return out;
}

} // namespace

TEST_F(ComponentIndexTest, SpawningAFreshObjectKeepsTheIndexBuilt) {
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto first = make_object_with_pose();
  game_layer->add_object("first"_key, as_ptr(first));
  ASSERT_EQ(pose_owners(*game_layer).size(), 1u);
  const auto before = game_layer->component_generation();

  auto root = make_object_with_pose();
  auto child = make_object_with_pose();
  root->add_child("child"_key, as_ptr(child));
  game_layer->add_object("root"_key, as_ptr(root));
  EXPECT_TRUE(game_layer->component_index_built());
  EXPECT_NE(game_layer->component_generation(), before);
  EXPECT_EQ(game_layer->object_count(), 3u);

  auto grandchild = make_object_with_pose();
  child->add_child("grandchild"_key, as_ptr(grandchild));
  EXPECT_TRUE(game_layer->component_index_built());
  EXPECT_EQ(grandchild->linked_parent(), child.get());
  EXPECT_EQ(game_layer->object_count(), 4u);

  const auto owners = pose_owners(*game_layer);
  ASSERT_EQ(owners.size(), 4u);
  for (auto* o : {first.get(), root.get(), child.get(), grandchild.get()})
    EXPECT_EQ(std::count(owners.begin(), owners.end(), o), 1) << "every object is indexed once";
}

TEST_F(ComponentIndexTest, ReplacingAnEntryForgetsTheOldObject) {
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto old_obj = make_object_with_pose();
  game_layer->add_object("slot"_key, as_ptr(old_obj));
  ASSERT_EQ(pose_owners(*game_layer).size(), 1u);

  auto new_obj = make_object_with_pose();
  game_layer->add_object("slot"_key, as_ptr(new_obj));
  EXPECT_EQ(pose_owners(*game_layer), std::vector<genie::object*>{new_obj.get()});

  auto parent = make_object_with_pose();
  game_layer->add_object("parent"_key, as_ptr(parent));
  auto old_child = make_object_with_pose();
  parent->add_child("c"_key, as_ptr(old_child));
  auto new_child = make_object_with_pose();
  parent->add_child("c"_key, as_ptr(new_child));
  const auto owners = pose_owners(*game_layer);
  EXPECT_EQ(std::count(owners.begin(), owners.end(), old_child.get()), 0);
  EXPECT_EQ(std::count(owners.begin(), owners.end(), new_child.get()), 1);
}

TEST_F(ComponentIndexTest, MovingALinkedObjectWithoutRemoveSubtreeNeverDuplicatesIt) {
  // A move written straight into the collections (as some editor paths
  // do) re-adds an object that is still indexed where it was.
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto mover = make_object_with_pose();
  auto target = make_object_with_pose();
  game_layer->add_object("mover"_key, as_ptr(mover));
  game_layer->add_object("target"_key, as_ptr(target));
  ASSERT_EQ(pose_owners(*game_layer).size(), 2u);

  dynamic_ptr moved = genie::remove_collection_entry(*game_layer, "objects"_key, "mover"_key);
  target->add_child("mover"_key, moved);
  const auto owners = pose_owners(*game_layer);
  EXPECT_EQ(owners.size(), 2u);
  EXPECT_EQ(std::count(owners.begin(), owners.end(), mover.get()), 1);
  EXPECT_EQ(mover->linked_parent(), target.get());
}

TEST_F(ComponentIndexTest, OwnedCollectionsAreInsertedInPlaceAndNeverShared) {
  auto a = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto b = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  a->add_child("x"_key, as_ptr(make_object_with_pose()));
  const dynamic* collection = (*a)["children"_key].as<dynamic_ptr>().get();
  a->add_child("y"_key, as_ptr(make_object_with_pose()));
  EXPECT_EQ((*a)["children"_key].as<dynamic_ptr>().get(), collection) << "inserted in place";

  // Two fresh objects never share a collection (the prototype default).
  auto* b_children = b->findField<dynamic_ptr>("children"_key);
  EXPECT_TRUE(!b_children || !*b_children || (*b_children)->findField<dynamic_ptr>("x"_key) == nullptr);

  // A clone copies its collection once, leaving the original alone.
  auto clone = std::static_pointer_cast<genie::object>(std::shared_ptr<dynamic>(a->clone_ptr()));
  clone->add_child("z"_key, as_ptr(make_object_with_pose()));
  EXPECT_EQ((*a)["children"_key].as<dynamic_ptr>()->findField<dynamic_ptr>("z"_key), nullptr);
  EXPECT_NE((*clone)["children"_key].as<dynamic_ptr>()->findField<dynamic_ptr>("z"_key), nullptr);
  EXPECT_NE((*clone)["children"_key].as<dynamic_ptr>()->findField<dynamic_ptr>("y"_key), nullptr);
}

TEST_F(ComponentIndexTest, IndexAndUnindexSubtreeKeepFindObjectCurrent) {
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  sc->add_layer("game"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(game_layer)});
  auto root = genie::object::create("root");
  auto child = genie::object::create("child");
  root->add_child("child"_key, as_ptr(child));
  game_layer->add_object("root"_key, as_ptr(root));

  sc->index_subtree(*root);
  EXPECT_EQ(sc->find_object(root->id()), root.get());
  EXPECT_EQ(sc->find_object(child->id()), child.get());

  // An id that now names another object is left alone.
  auto impostor = genie::object::create("impostor");
  (*impostor)["id"_key] = child->id();
  sc->index_subtree(*impostor);
  sc->unindex_subtree(*root);
  EXPECT_EQ(sc->find_object(root->id()), nullptr);
  EXPECT_EQ(sc->find_object(child->id()), impostor.get());
}

// ── The scene's id index (spec/66 CPU-1) ────────────────────────────────────

namespace {

std::shared_ptr<genie::object> plain_object(const std::string& name) {
  return genie::object::create(name);
}

dynamic_ptr as_dynamic(const std::shared_ptr<genie::object>& obj) {
  return dynamic_ptr{std::static_pointer_cast<dynamic>(obj)};
}

} // namespace

TEST_F(ComponentIndexTest, IdIndexFollowsChangesWithoutRebuilding) {
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  sc->ensure_object_index();
  const auto rebuilds = sc->debug_index_rebuilds();

  auto parent = plain_object("parent");
  lyr->add_object("parent"_key, as_dynamic(parent));
  auto child = plain_object("child");
  parent->add_child("child"_key, as_dynamic(child));
  sc->ensure_object_index();
  EXPECT_EQ(sc->find_object(parent->id()), parent.get());
  EXPECT_EQ(sc->find_object(child->id()), child.get());

  const auto child_id = child->id();
  lyr->remove_subtree(*child);
  genie::remove_collection_entry(*parent, "children"_key, "child"_key);
  sc->ensure_object_index();
  EXPECT_EQ(sc->find_object(child_id), nullptr);
  EXPECT_EQ(sc->debug_index_rebuilds(), rebuilds);
}

TEST_F(ComponentIndexTest, IdIndexIsRebuiltAfterALayerChange) {
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = plain_object("obj");
  lyr->add_object("obj"_key, as_dynamic(obj));
  sc->ensure_object_index();
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  sc->ensure_object_index();
  EXPECT_EQ(sc->find_object(obj->id()), obj.get());

  sc->remove_layer("L"_key);
  EXPECT_EQ(sc->find_object(obj->id()), nullptr);
  EXPECT_EQ(lyr->owning_scene(), nullptr);
}

TEST_F(ComponentIndexTest, ALayerOutlivingItsSceneForgetsIt) {
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  {
    auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  }
  EXPECT_EQ(lyr->owning_scene(), nullptr);
  lyr->add_object("obj"_key, as_dynamic(plain_object("obj")));
}

// ── Culling of raised objects (spec/66 BUG-2) ───────────────────────────────

TEST_F(ComponentIndexTest, RaisedObjectsAreFoundWhereTheyAreDrawn) {
  for (const auto& [pitch, heading] :
       {std::pair{genie::view_pitch::top, genie::view_heading::north},
        std::pair{genie::view_pitch::isometric, genie::view_heading::north},
        std::pair{genie::view_pitch::top, genie::view_heading::east}}) {
    genie::view_2d view;
    view.pitch = pitch;
    view.heading = heading;
    view.level_height = 32.0f;
    const genie::rect seen{{-50.0f, -50.0f}, {50.0f, 50.0f}};

    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    auto obj = make_object_with_pose();
    auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
    obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
    auto* pose = dynamic_cast<genie::pose_component*>(obj->find_component("PoseComponent"_key));
    // Its floor point is outside the view; 100 up, it is drawn inside.
    const genie::vec2 floor = view.ground_vector({0.0f, 90.0f});
    pose->set_position(floor.x, floor.y);
    lyr->add_object("obj"_key, as_dynamic(obj));
    EXPECT_TRUE(lyr->query(lyr->cull_rect(view, seen)).empty());

    pose->set_z(100.0f); // must report the change itself
    EXPECT_FALSE(lyr->query(lyr->cull_rect(view, seen)).empty()) << static_cast<int>(heading);
    EXPECT_TRUE(lyr->query(seen).empty());
  }
}

TEST_F(ComponentIndexTest, RemovingSubtreesKeepsTheOrderOfTheRest) {
  auto game_layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  std::vector<std::shared_ptr<genie::object>> objects;
  const bdg::bison::key_t names[] = {"a"_key, "b"_key, "c"_key, "d"_key, "e"_key};
  for (const bdg::bison::key_t name : names) {
    objects.push_back(make_object_with_pose());
    game_layer->add_object(name, dynamic_ptr{std::static_pointer_cast<dynamic>(objects.back())});
  }
  const auto visited = [&] {
    std::vector<genie::object*> order;
    game_layer->for_each_component<genie::pose_component>(
        "PoseComponent"_key, [&](genie::object& o, genie::pose_component&) { order.push_back(&o); });
    return order;
  };
  const std::vector<genie::object*> before = visited();
  ASSERT_EQ(before.size(), 5u);

  game_layer->remove_subtree(*before[1]);
  game_layer->remove_subtree(*before[3]);
  EXPECT_EQ(visited(), (std::vector<genie::object*>{before[0], before[2], before[4]}));

  // Removing one while visiting: it is not visited afterwards.
  std::vector<genie::object*> order;
  game_layer->for_each_component<genie::pose_component>(
      "PoseComponent"_key, [&](genie::object& o, genie::pose_component&) {
        order.push_back(&o);
        if (&o == before[0])
          game_layer->remove_subtree(*before[2]);
      });
  EXPECT_EQ(order, (std::vector<genie::object*>{before[0], before[4]}));
}

// ── Text culling index (spec/66 REN-5) ──────────────────────────────────────

namespace {

size_t texts_near(genie::layer& lyr, float x) {
  std::vector<genie::object*> out;
  lyr.query_texts({{x - 1.0f, -1.0f}, {x + 1.0f, 1.0f}}, out);
  return out.size();
}

genie::text_component* add_text(genie::object& obj) {
  auto text = dynamic::instantiate<genie::text_component>("genie"_key, "TextComponent"_key);
  auto* raw = text.get();
  (*text)["width"_key] = 20.0f;
  (*text)["height"_key] = 10.0f;
  obj.set_component("TextComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(text)});
  return raw;
}

} // namespace

TEST_F(ComponentIndexTest, TheTextIndexFollowsItsTexts) {
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = make_object_with_pose();
  lyr->add_object("t"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  EXPECT_EQ(texts_near(*lyr, 0.0f), 0u);

  auto* text = add_text(*obj); // added after the first build
  EXPECT_EQ(texts_near(*lyr, 0.0f), 1u);
  EXPECT_EQ(texts_near(*lyr, 100.0f), 0u);

  auto* pose = dynamic_cast<genie::pose_component*>(obj->find_component("PoseComponent"_key));
  pose->set_position(100.0f, 0.0f);
  EXPECT_EQ(texts_near(*lyr, 100.0f), 1u);
  EXPECT_EQ(texts_near(*lyr, 0.0f), 0u);

  text->set_box_size(300.0f, 10.0f);
  EXPECT_EQ(texts_near(*lyr, 0.0f), 1u);
  ASSERT_TRUE(text->set_pivot({0.0f, 0.5f})); // the box now starts at the object
  EXPECT_EQ(texts_near(*lyr, 0.0f), 0u);

  obj->remove_component("TextComponent"_key);
  EXPECT_EQ(texts_near(*lyr, 200.0f), 0u);
}

TEST_F(ComponentIndexTest, ARemovedObjectLeavesTheTextIndex) {
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = make_object_with_pose();
  add_text(*obj);
  lyr->add_object("t"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  EXPECT_EQ(texts_near(*lyr, 0.0f), 1u);
  lyr->remove_subtree(*obj);
  EXPECT_EQ(texts_near(*lyr, 0.0f), 0u);
}

// Replication writes component fields directly, and then reports them.
TEST_F(ComponentIndexTest, AReplicatedTextSizeReachesTheTextIndex) {
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = make_object_with_pose();
  add_text(*obj);
  lyr->add_object("t"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  ASSERT_EQ(texts_near(*lyr, 100.0f), 0u);
  genie::replicator::write_value(
      *obj, genie::replicated_field_ref{"TextComponent"_key, "width"_key, false}, bdg::bison::field{300.0f});
  EXPECT_EQ(texts_near(*lyr, 100.0f), 1u);
}
