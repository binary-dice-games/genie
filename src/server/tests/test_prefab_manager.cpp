// MIT License © 2026 Binary Dice Games
// Tests for prefab_manager (spec/24_prefabs steps 4-6): instantiate, create,
// unpack, in-place sync, revert, apply, nesting, scene-load sync, RMI.
#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/assets/prefab_asset.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/prefab_codec.hpp"
#include "src/scene/prefab_instance_component.hpp"
#include "src/scene/prefab_links.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/prefab_manager.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace bison = bdg::bison;
namespace test = bdg::genie::test;

namespace {

dynamic_ptr as_ptr(std::shared_ptr<genie::object> o) {
  return dynamic_ptr{std::static_pointer_cast<dynamic>(std::move(o))};
}

genie::component* pose_of(genie::object& o) {
  return o.find_component("PoseComponent"_key);
}

/// The child of @p parent named @p name, or null.
genie::object* child_named(genie::object& parent, const std::string& name) {
  genie::object* found = nullptr;
  auto* ch = parent.findField<dynamic_ptr>("children"_key);
  if (ch && *ch)
    (*ch)->forEachChild<genie::object>([&](bison::key_t, genie::object& c) {
      if (c.get_as<std::string>("name"_key) == name)
        found = &c;
    });
  return found;
}

struct PrefabManagerTest : public test::GenieSessionTest {
  void SetUp() override {
    test::GenieSessionTest::SetUp();
    auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    s->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    s->save("scene.bin", ctx_->resource_dir);
    ctx_->scene_manager->load("scene.bin", "Demo"_key);
  }

  genie::prefab_manager& prefabs() {
    return *ctx_->prefab_manager;
  }

  genie::scene& demo() {
    return *ctx_->scene_manager->find("Demo"_key);
  }

  genie::layer& layer_l() {
    auto* layers = demo().findField<dynamic_ptr>("layers"_key);
    return static_cast<genie::layer&>(
        *(*layers)->findField<dynamic_ptr>("L"_key)->get());
  }

  /// An "Enemy" object (pose, tags) with a "Weapon" child (pose), in layer L.
  genie::object& make_enemy_in_scene() {
    auto root = genie::object::create("Enemy");
    (*root)["tags"_key] = std::string{"enemy"};
    root->set_component(
        "PoseComponent"_key,
        dynamic::create_instance("genie"_key, "PoseComponent"_key));
    auto weapon = genie::object::create("Weapon");
    auto wpose = dynamic::create_instance("genie"_key, "PoseComponent"_key);
    (*wpose)["rotation"_key] = 0.5f;
    weapon->set_component("PoseComponent"_key, wpose);
    root->add_child("Weapon"_key, as_ptr(weapon));
    genie::object& ref = *root;
    layer_l().add_object("Enemy"_key, as_ptr(root));
    demo().reindex_objects();
    return ref;
  }

  /// Rewrite @p path through the prefab's parsed tree, letting @p edit
  /// change it (simulates an external edit of the file).
  void edit_prefab(
      const std::string& path,
      const std::function<void(genie::object&)>& edit) {
    auto a = std::dynamic_pointer_cast<genie::prefab_asset>(
        ctx_->asset_manager->find(path, "PrefabAsset"_key));
    ASSERT_TRUE(a);
    auto tree = a->root_copy();
    edit(*tree);
    prefabs().write_prefab(path, genie::to_prefab_text(*tree));
  }

  std::string read(const std::string& path) {
    return prefabs().read_file(path).value_or("");
  }
};

} // namespace

// ── create / instantiate / unpack ────────────────────────────────────────────

TEST_F(PrefabManagerTest, CreateFromObjectWritesFileAndLinksTheObject) {
  auto& enemy = make_enemy_in_scene();
  auto asset =
      prefabs().create_from_object(enemy, "prefabs/enemy.prefab", false);
  ASSERT_TRUE(asset);
  EXPECT_NE(read("prefabs/enemy.prefab").find("\"Weapon\""), std::string::npos);
  auto* pic = genie::find_prefab_instance(enemy);
  ASSERT_NE(pic, nullptr);
  EXPECT_EQ(pic->prefab_path(), "prefabs/enemy.prefab");
  auto* weapon = child_named(enemy, "Weapon");
  ASSERT_NE(weapon, nullptr);
  EXPECT_TRUE(genie::is_locked_prefab_node(*weapon));
  EXPECT_FALSE(genie::is_locked_prefab_node(enemy))
      << "the root itself can be moved/deleted";
  EXPECT_THROW(
      prefabs().create_from_object(enemy, "prefabs/enemy.prefab", false),
      std::runtime_error)
      << "existing file without overwrite";
  EXPECT_THROW(
      prefabs().create_from_object(*weapon, "prefabs/weapon.prefab", false),
      std::runtime_error)
      << "a locked node cannot become a prefab";
}

TEST_F(PrefabManagerTest, CreateFromObjectPutsThePrefabRootAtTheOrigin) {
  auto& enemy = make_enemy_in_scene();
  static_cast<genie::pose_component*>(pose_of(enemy))->set_position(120.0f, -45.0f);
  auto asset = prefabs().create_from_object(enemy, "prefabs/enemy.prefab", false);
  ASSERT_TRUE(asset);
  auto tree = asset->root_copy();
  auto* prefab_pose = pose_of(*tree);
  ASSERT_NE(prefab_pose, nullptr);
  EXPECT_EQ(prefab_pose->get_as<std::vector<float>>("position"_key), (std::vector<float>{0.0f, 0.0f, 0.0f}))
      << "the scene position does not carry over to the prefab";

  EXPECT_EQ(pose_of(enemy)->get_as<std::vector<float>>("position"_key), (std::vector<float>{120.0f, -45.0f, 0.0f}))
      << "the source object stays where it was";
  auto copy = prefabs().instantiate_prefab("prefabs/enemy.prefab", "Demo"_key, "L"_key, nullptr, "", std::nullopt);
  EXPECT_EQ(pose_of(*copy)->get_as<std::vector<float>>("position"_key), (std::vector<float>{0.0f, 0.0f, 0.0f}));
}

TEST_F(PrefabManagerTest, WritesBakedFileAndJsonSourceWithItsMeta) {
  const auto source_dir = ctx_->resource_dir.parent_path() /
      (ctx_->resource_dir.filename().string() + "_src");
  ctx_->asset_manager->set_source_dir(source_dir);
  std::filesystem::create_directories(source_dir / "prefabs");
  // A prefab saved before baking had a "copy" meta; it becomes "prefab".
  std::ofstream(source_dir / "prefabs" / "enemy.meta")
      << R"({"toolchain": "copy", "sources": [{"role": "file", "path": "enemy.prefab"}]})";
  auto& enemy = make_enemy_in_scene();
  ASSERT_TRUE(prefabs().create_from_object(enemy, "prefabs/enemy.prefab", false));

  std::ifstream baked_in(ctx_->resource_dir / "prefabs" / "enemy.prefab", std::ios::binary);
  const std::string baked((std::istreambuf_iterator<char>(baked_in)), std::istreambuf_iterator<char>());
  ASSERT_GE(baked.size(), 4u);
  EXPECT_EQ(baked.substr(0, 4), "GPFB") << "the sandbox file is the baked binary";

  std::ifstream source_in(source_dir / "prefabs" / "enemy.prefab");
  const std::string source((std::istreambuf_iterator<char>(source_in)), std::istreambuf_iterator<char>());
  EXPECT_EQ(source, read("prefabs/enemy.prefab")) << "the source is the prefab's JSON";
  EXPECT_NE(source.find("\"genie_prefab\""), std::string::npos);
  std::ifstream meta_in(source_dir / "prefabs" / "enemy.meta");
  const std::string meta((std::istreambuf_iterator<char>(meta_in)), std::istreambuf_iterator<char>());
  EXPECT_NE(meta.find("\"prefab\""), std::string::npos) << meta;
  EXPECT_EQ(meta.find("\"copy\""), std::string::npos) << meta;

  auto a = std::dynamic_pointer_cast<genie::prefab_asset>(
      ctx_->asset_manager->find("prefabs/enemy.prefab", "PrefabAsset"_key));
  ASSERT_TRUE(a);
  EXPECT_EQ(a->revision(), genie::prefab_content_hash(baked));

  baked_in.close(); // Windows cannot delete an open file
  source_in.close();
  meta_in.close();

  // Deleting (undoing the create) removes all three, so a rebake cannot
  // bring the prefab back.
  prefabs().delete_prefab("prefabs/enemy.prefab");
  EXPECT_FALSE(std::filesystem::exists(ctx_->resource_dir / "prefabs" / "enemy.prefab"));
  EXPECT_FALSE(std::filesystem::exists(source_dir / "prefabs" / "enemy.prefab"));
  EXPECT_FALSE(std::filesystem::exists(source_dir / "prefabs" / "enemy.meta"));
  std::filesystem::remove_all(source_dir);
}

TEST_F(
    PrefabManagerTest,
    InstantiateTwiceGivesIndependentSubtreesWithUniqueIds) {
  auto& enemy = make_enemy_in_scene();
  prefabs().create_from_object(enemy, "enemy.prefab", false);
  auto a = prefabs().instantiate_prefab(
      "enemy.prefab",
      "Demo"_key,
      std::nullopt,
      nullptr,
      "A",
      std::array<float, 3>{3, 4, 0});
  auto b = prefabs().instantiate_prefab(
      "enemy.prefab", "Demo"_key, std::nullopt, nullptr, "", std::nullopt);
  EXPECT_EQ(a->get_as<std::string>("name"_key), "A");
  EXPECT_EQ(b->get_as<std::string>("name"_key), "Enemy");
  EXPECT_EQ(
      pose_of(*a)->get_as<std::vector<float>>("position"_key),
      (std::vector<float>{3, 4, 0}));
  EXPECT_NE(a->id().id, b->id().id);
  auto* wa = child_named(*a, "Weapon");
  auto* wb = child_named(*b, "Weapon");
  ASSERT_TRUE(wa && wb);
  EXPECT_NE(wa->id().id, wb->id().id);
  EXPECT_NE(wa->id().id, child_named(enemy, "Weapon")->id().id);
  EXPECT_EQ(demo().find_object(wa->id()), wa)
      << "scene index knows the new nodes";
  EXPECT_FLOAT_EQ(pose_of(*wa)->get_as<float>("rotation"_key), 0.5f);
}

TEST_F(PrefabManagerTest, UnpackRemovesLinkAndKeepsValues) {
  auto& enemy = make_enemy_in_scene();
  prefabs().create_from_object(enemy, "enemy.prefab", false);
  prefabs().unpack(enemy, false);
  EXPECT_EQ(genie::find_prefab_instance(enemy), nullptr);
  auto* weapon = child_named(enemy, "Weapon");
  ASSERT_NE(weapon, nullptr);
  EXPECT_FALSE(genie::is_locked_prefab_node(*weapon));
  EXPECT_FLOAT_EQ(pose_of(*weapon)->get_as<float>("rotation"_key), 0.5f);
  EXPECT_THROW(prefabs().unpack(enemy, false), std::runtime_error);
}

// ── sync ─────────────────────────────────────────────────────────────────────

TEST_F(PrefabManagerTest, PrefabChangeReachesNonOverriddenAndSkipsOverridden) {
  auto& enemy = make_enemy_in_scene();
  prefabs().create_from_object(enemy, "enemy.prefab", false);
  auto a = prefabs().instantiate_prefab(
      "enemy.prefab", "Demo"_key, std::nullopt, nullptr, "A", std::nullopt);
  auto* wa = child_named(*a, "Weapon");
  genie::object* weapon_before = wa;
  const auto weapon_id = wa->id();
  // Instance A overrides the weapon's scale.
  (*pose_of(*wa))["scale"_key] = std::vector<float>{9, 9};
  ASSERT_TRUE(
      genie::record_field_override(*wa, "PoseComponent"_key, "scale"_key));

  edit_prefab("enemy.prefab", [](genie::object& root) {
    (*root.find_component("PoseComponent"_key))["rotation"_key] =
        1.0f; // root rotation: implicit override
    auto* w = child_named(root, "Weapon");
    (*w->find_component("PoseComponent"_key))["rotation"_key] = 2.0f;
    (*w->find_component("PoseComponent"_key))["scale"_key] =
        std::vector<float>{3, 3};
    root["tags"_key] = std::string{"boss"};
  });
  EXPECT_GE(prefabs().sync_all(), 1U);

  wa = child_named(*a, "Weapon");
  ASSERT_EQ(wa, weapon_before) << "matched nodes are synced in place";
  EXPECT_EQ(wa->id().id, weapon_id.id);
  EXPECT_FLOAT_EQ(pose_of(*wa)->get_as<float>("rotation"_key), 2.0f)
      << "not overridden: follows prefab";
  EXPECT_EQ(
      pose_of(*wa)->get_as<std::vector<float>>("scale"_key),
      (std::vector<float>{9, 9}))
      << "overridden";
  EXPECT_EQ(a->get_as<std::string>("tags"_key), "boss");
  EXPECT_FLOAT_EQ(pose_of(*a)->get_as<float>("rotation"_key), 0.0f)
      << "root rotation never syncs";
  EXPECT_EQ(a->get_as<std::string>("name"_key), "A") << "root name never syncs";
  EXPECT_EQ(prefabs().sync_all(), 0U) << "up to date: nothing to do";
}

TEST_F(PrefabManagerTest, StructuralChangesSyncAndInstanceAdditionsSurvive) {
  auto& enemy = make_enemy_in_scene();
  prefabs().create_from_object(enemy, "enemy.prefab", false);
  auto a = prefabs().instantiate_prefab(
      "enemy.prefab", "Demo"_key, std::nullopt, nullptr, "A", std::nullopt);
  auto* wa = child_named(*a, "Weapon");

  // Instance additions: a trigger on the weapon, a child under the weapon.
  wa->set_component(
      "TriggerComponent"_key,
      dynamic::create_instance("genie"_key, "TriggerComponent"_key));
  ASSERT_TRUE(
      genie::record_component_change(*wa, "TriggerComponent"_key, true));
  auto gem = genie::object::create("Gem");
  wa->add_child("Gem"_key, as_ptr(gem));
  demo().reindex_objects();
  // Instance removal: the root's pose.
  a->remove_component("PoseComponent"_key);
  ASSERT_TRUE(genie::record_component_change(*a, "PoseComponent"_key, false));

  // The prefab gains a "Shield" node and loses "Weapon".
  edit_prefab("enemy.prefab", [](genie::object& root) {
    genie::remove_collection_entry(root, "children"_key, "Weapon"_key);
    auto shield = genie::object::create("Shield");
    root.add_child("Shield"_key, as_ptr(shield));
  });
  prefabs().sync_all();

  EXPECT_EQ(child_named(*a, "Weapon"), nullptr) << "removed from the prefab";
  auto* shield = child_named(*a, "Shield");
  ASSERT_NE(shield, nullptr) << "new prefab node appears";
  EXPECT_NE(shield->id().id, 0U);
  EXPECT_TRUE(genie::is_locked_prefab_node(*shield));
  auto* moved_gem = child_named(*a, "Gem");
  ASSERT_NE(moved_gem, nullptr)
      << "an added object under a removed node moves up";
  EXPECT_FALSE(genie::is_locked_prefab_node(*moved_gem));
  EXPECT_EQ(pose_of(*a), nullptr) << "removed component stays removed";
  EXPECT_EQ(
      genie::find_prefab_instance(*a)->get_as<std::string>(
          "added_components"_key),
      "")
      << "a mark whose node left the prefab is dropped";
}

TEST_F(PrefabManagerTest, RevertRestoresPrefabValuesAndDropsAdditions) {
  auto& enemy = make_enemy_in_scene();
  prefabs().create_from_object(enemy, "enemy.prefab", false);
  auto a = prefabs().instantiate_prefab(
      "enemy.prefab", "Demo"_key, std::nullopt, nullptr, "A", std::nullopt);
  auto* wa = child_named(*a, "Weapon");
  (*pose_of(*wa))["rotation"_key] = 7.0f;
  genie::record_field_override(*wa, "PoseComponent"_key, "rotation"_key);
  wa->add_child("Extra"_key, as_ptr(genie::object::create("Extra")));
  demo().reindex_objects();

  EXPECT_EQ(prefabs().revert(*a, {}), 2U);
  EXPECT_FLOAT_EQ(
      pose_of(*child_named(*a, "Weapon"))->get_as<float>("rotation"_key), 0.5f);
  EXPECT_EQ(child_named(*child_named(*a, "Weapon"), "Extra"), nullptr);
  EXPECT_EQ(
      genie::find_prefab_instance(*a)->get_as<std::string>("overrides"_key),
      "");
}

TEST_F(PrefabManagerTest, ApplyWritesFileClearsMarksAndUpdatesOtherInstances) {
  auto& enemy = make_enemy_in_scene();
  prefabs().create_from_object(enemy, "enemy.prefab", false);
  auto a = prefabs().instantiate_prefab(
      "enemy.prefab", "Demo"_key, std::nullopt, nullptr, "A", std::nullopt);
  auto b = prefabs().instantiate_prefab(
      "enemy.prefab", "Demo"_key, std::nullopt, nullptr, "B", std::nullopt);
  auto* wa = child_named(*a, "Weapon");
  (*pose_of(*wa))["rotation"_key] = 4.0f;
  genie::record_field_override(*wa, "PoseComponent"_key, "rotation"_key);
  wa->add_child("Gem"_key, as_ptr(genie::object::create("Gem")));
  demo().reindex_objects();

  EXPECT_EQ(prefabs().apply(*wa, {}), 2U);
  EXPECT_EQ(
      genie::find_prefab_instance(*a)->get_as<std::string>("overrides"_key),
      "");
  EXPECT_NE(read("enemy.prefab").find("\"Gem\""), std::string::npos);
  auto* wb = child_named(*b, "Weapon");
  EXPECT_FLOAT_EQ(pose_of(*wb)->get_as<float>("rotation"_key), 4.0f)
      << "the other instance follows";
  ASSERT_NE(child_named(*wb, "Gem"), nullptr)
      << "applied added object reaches the other instance";
  auto* gem_a = child_named(*child_named(*a, "Weapon"), "Gem");
  ASSERT_NE(gem_a, nullptr);
  EXPECT_TRUE(genie::is_locked_prefab_node(*gem_a))
      << "the applied object became a prefab node";
  EXPECT_EQ(child_named(*child_named(enemy, "Weapon"), "Gem") != nullptr, true)
      << "the source instance too";
}

TEST_F(PrefabManagerTest, StaleInstanceIsUpToDateAfterSceneLoad) {
  auto& enemy = make_enemy_in_scene();
  prefabs().create_from_object(enemy, "enemy.prefab", false);
  ctx_->scene_manager->save("Demo"_key, "saved.bin");
  edit_prefab("enemy.prefab", [](genie::object& root) {
    root["tags"_key] = std::string{"changed"};
  });
  // edit_prefab synced nothing itself; reload the saved scene.
  auto sc = ctx_->scene_manager->load("saved.bin", "Saved"_key);
  genie::object* loaded = nullptr;
  sc->for_each_layer_ordered([&](bison::key_t, genie::layer& l) {
    l.for_each_descendant([&](genie::object& o) {
      if (o.get_as<std::string>("name"_key) == "Enemy")
        loaded = &o;
    });
  });
  ASSERT_NE(loaded, nullptr);
  EXPECT_EQ(loaded->get_as<std::string>("tags"_key), "changed");
}

TEST_F(PrefabManagerTest, InstanceSavedWithATextRevisionResyncsOnce) {
  auto& enemy = make_enemy_in_scene();
  prefabs().create_from_object(enemy, "enemy.prefab", false);
  // Before spec/40 the revision hashed the JSON text, not the baked bytes.
  (*genie::find_prefab_instance(enemy))["synced_revision"_key] =
      genie::prefab_content_hash(read("enemy.prefab"));
  EXPECT_EQ(prefabs().sync_scene(demo()), 1U);
  EXPECT_EQ(prefabs().sync_scene(demo()), 0U);
}

TEST_F(PrefabManagerTest, MissingPrefabLeavesSavedInstanceIntact) {
  auto& enemy = make_enemy_in_scene();
  prefabs().create_from_object(enemy, "enemy.prefab", false);
  (*genie::find_prefab_instance(enemy))["synced_revision"_key] =
      std::string{"stale"};
  prefabs().delete_prefab("enemy.prefab");
  EXPECT_EQ(prefabs().sync_scene(demo()), 0U);
  EXPECT_NE(child_named(enemy, "Weapon"), nullptr);
  EXPECT_NE(genie::find_prefab_instance(enemy), nullptr);
}

// ── nesting ──────────────────────────────────────────────────────────────────

struct NestedPrefabTest : public PrefabManagerTest {
  /// sword.prefab ("Sword" with child "Blade"), knight.prefab ("Knight" with
  /// a nested sword instance "Sword"), and a knight instance "K" in the scene.
  std::shared_ptr<genie::object> make_knight() {
    auto sword = genie::object::create("Sword");
    sword->set_component(
        "PoseComponent"_key,
        dynamic::create_instance("genie"_key, "PoseComponent"_key));
    auto blade = genie::object::create("Blade");
    blade->set_component(
        "PoseComponent"_key,
        dynamic::create_instance("genie"_key, "PoseComponent"_key));
    sword->add_child("Blade"_key, as_ptr(blade));
    genie::object& sref = *sword;
    layer_l().add_object("Sword"_key, as_ptr(sword));
    demo().reindex_objects();
    prefabs().create_from_object(sref, "sword.prefab", false);

    auto knight = genie::object::create("Knight");
    genie::object& kref = *knight;
    layer_l().add_object("Knight"_key, as_ptr(knight));
    demo().reindex_objects();
    prefabs().instantiate_prefab(
        "sword.prefab", "Demo"_key, std::nullopt, &kref, "Sword", std::nullopt);
    prefabs().create_from_object(kref, "knight.prefab", false);
    return prefabs().instantiate_prefab(
        "knight.prefab", "Demo"_key, std::nullopt, nullptr, "K", std::nullopt);
  }

  genie::object* blade_of(genie::object& knight) {
    auto* s = child_named(knight, "Sword");
    return s ? child_named(*s, "Blade") : nullptr;
  }
};

TEST_F(NestedPrefabTest, InnerPrefabChangeReachesOuterInstance) {
  auto k = make_knight();
  ASSERT_NE(blade_of(*k), nullptr);
  edit_prefab("sword.prefab", [](genie::object& root) {
    (*child_named(root, "Blade")
          ->find_component("PoseComponent"_key))["rotation"_key] = 3.0f;
  });
  prefabs().sync_all();
  EXPECT_FLOAT_EQ(pose_of(*blade_of(*k))->get_as<float>("rotation"_key), 3.0f);
}

TEST_F(NestedPrefabTest, SceneOverrideOfInnerNodeIsRecordedOnOutermostAndWins) {
  auto k = make_knight();
  auto* blade = blade_of(*k);
  (*pose_of(*blade))["rotation"_key] = 8.0f;
  ASSERT_TRUE(genie::record_field_override(
      *blade, "PoseComponent"_key, "rotation"_key));
  EXPECT_NE(
      genie::find_prefab_instance(*k)
          ->get_as<std::string>("overrides"_key)
          .find("rotation"),
      std::string::npos)
      << "recorded on the outermost instance";
  EXPECT_EQ(
      genie::find_prefab_instance(*child_named(*k, "Sword"))
          ->get_as<std::string>("overrides"_key),
      "");

  edit_prefab("sword.prefab", [](genie::object& root) {
    (*child_named(root, "Blade")
          ->find_component("PoseComponent"_key))["rotation"_key] = 3.0f;
  });
  prefabs().sync_all();
  EXPECT_FLOAT_EQ(pose_of(*blade_of(*k))->get_as<float>("rotation"_key), 8.0f);
}

TEST_F(NestedPrefabTest, ApplyOfInnerOverrideGoesIntoOuterFileOnly) {
  auto k = make_knight();
  const std::string sword_before = read("sword.prefab");
  auto* blade = blade_of(*k);
  (*pose_of(*blade))["rotation"_key] = 6.0f;
  genie::record_field_override(*blade, "PoseComponent"_key, "rotation"_key);
  EXPECT_EQ(prefabs().apply(*blade, {}), 1U);
  EXPECT_EQ(read("sword.prefab"), sword_before) << "inner prefab untouched";
  const std::string knight_text = read("knight.prefab");
  EXPECT_NE(knight_text.find("PoseComponent rotation"), std::string::npos)
      << "nested override in the outer file";

  // A new instance of the knight gets the outer prefab's customization, and
  // it still wins over a later inner change.
  edit_prefab("sword.prefab", [](genie::object& root) {
    (*child_named(root, "Blade")
          ->find_component("PoseComponent"_key))["rotation"_key] = 1.0f;
  });
  auto k2 = prefabs().instantiate_prefab(
      "knight.prefab", "Demo"_key, std::nullopt, nullptr, "K2", std::nullopt);
  EXPECT_FLOAT_EQ(pose_of(*blade_of(*k2))->get_as<float>("rotation"_key), 6.0f);
}

TEST_F(NestedPrefabTest, ObjectAddedByOuterUnderNestedSurvivesInnerChange) {
  auto k = make_knight();
  auto* sword = child_named(*k, "Sword");
  sword->add_child("Gem"_key, as_ptr(genie::object::create("Gem")));
  demo().reindex_objects();
  prefabs().apply(*k, {});
  auto k2 = prefabs().instantiate_prefab(
      "knight.prefab", "Demo"_key, std::nullopt, nullptr, "K2", std::nullopt);
  ASSERT_NE(child_named(*child_named(*k2, "Sword"), "Gem"), nullptr);

  edit_prefab("sword.prefab", [](genie::object& root) {
    root["tags"_key] = std::string{"sharp"};
  });
  prefabs().sync_all();
  auto* s2 = child_named(*k2, "Sword");
  EXPECT_NE(child_named(*s2, "Gem"), nullptr)
      << "outer prefab's addition survives";
  EXPECT_EQ(s2->get_as<std::string>("tags"_key), "sharp");
}

TEST_F(NestedPrefabTest, CyclicNestingFails) {
  auto k = make_knight();
  // Put a knight instance inside the sword prefab: sword -> knight -> sword.
  auto inner_sword = prefabs().instantiate_prefab(
      "sword.prefab", "Demo"_key, std::nullopt, nullptr, "S", std::nullopt);
  prefabs().instantiate_prefab(
      "knight.prefab",
      "Demo"_key,
      std::nullopt,
      inner_sword.get(),
      "KK",
      std::nullopt);
  const std::string before = read("sword.prefab");
  try {
    prefabs().apply(*inner_sword, {});
    FAIL() << "expected a cycle error";
  } catch (const std::runtime_error& e) {
    EXPECT_NE(std::string(e.what()).find("cyclic"), std::string::npos)
        << e.what();
  }
  EXPECT_EQ(read("sword.prefab"), before) << "nothing written";
}

// ── RMI ──────────────────────────────────────────────────────────────────────

TEST_F(PrefabManagerTest, InstantiateOverRmiReturnsAnObjectProxy) {
  with_context([&](genie::context&) {
    auto& enemy = make_enemy_in_scene();
    prefabs().create_from_object(enemy, "enemy.prefab", false);
  });
  auto mgr = client_->find_manager("prefab_manager").get();
  dynamic params;
  params["prefab"_key] = std::string{"enemy.prefab"};
  params["scene"_key] = std::string{"Demo"};
  params["name"_key] = std::string{"Remote"};
  params["position"_key] = std::vector<float>{1, 2};
  dynamic result = mgr.call("instantiate"_key, std::move(params)).get();
  EXPECT_TRUE(client_->ref_proxy(result, "object"_key).has_value());
  with_context([&](genie::context&) {
    auto* obj = demo().find_object(result.get_as<bison::key_t>("id"_key));
    ASSERT_NE(obj, nullptr);
    EXPECT_EQ(obj->get_as<std::string>("name"_key), "Remote");
    EXPECT_NE(genie::find_prefab_instance(*obj), nullptr);
  });
}
