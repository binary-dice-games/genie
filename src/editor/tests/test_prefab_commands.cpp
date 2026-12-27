// MIT License © 2026 Binary Dice Games
// Tests for prefab override tracking in the editor commands and for the
// undoable prefab commands (spec/24_prefabs step 7).
#include <gtest/gtest.h>

#include "src/editor/asset_drop.hpp"
#include "src/editor/editor_command.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/prefab_commands.hpp"
#include "src/editor/scene_path.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/prefab_instance_component.hpp"
#include "src/scene/prefab_links.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/prefab_manager.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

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

struct PrefabCommandsTest : public test::GenieSessionTest {
  void SetUp() override {
    test::GenieSessionTest::SetUp();
    auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    s->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    s->save("scene.bin", ctx_->resource_dir);
    ctx_->scene_manager->load("scene.bin", "Demo"_key);

    // "Enemy" with child "Weapon", saved as enemy.prefab; instance "A".
    auto root = genie::object::create("Enemy");
    root->set_component(
        "PoseComponent"_key,
        dynamic::create_instance("genie"_key, "PoseComponent"_key));
    auto weapon = genie::object::create("Weapon");
    weapon->set_component(
        "PoseComponent"_key,
        dynamic::create_instance("genie"_key, "PoseComponent"_key));
    root->add_child("Weapon"_key, as_ptr(weapon));
    enemy_ = root.get();
    layer_l().add_object("Enemy"_key, as_ptr(root));
    demo().reindex_objects();
    ctx_->prefab_manager->create_from_object(*enemy_, "enemy.prefab", false);
    a_ = ctx_->prefab_manager
             ->instantiate_prefab(
                 "enemy.prefab",
                 "Demo"_key,
                 std::nullopt,
                 nullptr,
                 "A",
                 std::nullopt)
             .get();
  }

  genie::scene& demo() {
    return *ctx_->scene_manager->find("Demo"_key);
  }
  genie::layer& layer_l() {
    auto* layers = demo().findField<dynamic_ptr>("layers"_key);
    return static_cast<genie::layer&>(
        *(*layers)->findField<dynamic_ptr>("L"_key)->get());
  }
  genie::object_ref ref(genie::object& o) {
    return genie::object_ref{"Demo"_key, o.id()};
  }
  genie::prefab_instance_component& pic(genie::object& o) {
    return *genie::find_prefab_instance(o);
  }
  void exec(std::unique_ptr<genie::editor_command> cmd) {
    ctx_->editor_manager->execute(*ctx_, std::move(cmd));
  }
  std::unique_ptr<genie::editor_command> set_rotation(
      genie::object& o,
      float v) {
    dynamic value;
    value["rotation"_key] = v;
    return std::make_unique<genie::set_field_command>(
        ref(o), "rotation"_key, std::move(value), "PoseComponent"_key);
  }

  genie::object* enemy_ = nullptr;
  genie::object* a_ = nullptr;
};

} // namespace

// ── override tracking ────────────────────────────────────────────────────────

TEST_F(PrefabCommandsTest, SetFieldRecordsOverrideAndUndoRemovesIt) {
  auto* weapon = child_named(*a_, "Weapon");
  exec(set_rotation(*weapon, 1.5f));
  EXPECT_NE(
      pic(*a_)
          .get_as<std::string>("overrides"_key)
          .find("PoseComponent rotation"),
      std::string::npos);
  ctx_->editor_manager->undo(*ctx_);
  EXPECT_EQ(pic(*a_).get_as<std::string>("overrides"_key), "");
  ctx_->editor_manager->redo(*ctx_);
  EXPECT_NE(pic(*a_).get_as<std::string>("overrides"_key), "");
}

TEST_F(PrefabCommandsTest, SettingAnInstancesMeshImageRecordsOneOverride) {
  // The sprite's image lives on its SpriteComponent (spec/42_sprite_surface):
  // the Inspector assigns it through set_image().
  enemy_->set_component("SpriteComponent"_key, dynamic::create_instance("genie"_key, "SpriteComponent"_key));
  ctx_->prefab_manager->create_from_object(*enemy_, "sprite.prefab", false);
  auto* b = ctx_->prefab_manager->instantiate_prefab("sprite.prefab", "Demo"_key, std::nullopt, nullptr, "B",
      std::nullopt).get();
  ASSERT_NE(b, nullptr);

  dynamic redo_params, undo_params;
  redo_params["name"_key] = std::string{"textures/a.atlas#hero"};
  undo_params["name"_key] = std::string{};
  exec(std::make_unique<genie::call_method_command>(ref(*b), "set_image"_key, std::move(redo_params),
      "set_image"_key, std::move(undo_params), "SpriteComponent"_key));

  const std::string overrides = pic(*b).get_as<std::string>("overrides"_key);
  const std::string mark = "SpriteComponent image";
  const auto first = overrides.find(mark);
  ASSERT_NE(first, std::string::npos) << overrides;
  EXPECT_EQ(overrides.find(mark, first + 1), std::string::npos) << overrides;
  ctx_->editor_manager->undo(*ctx_);
  EXPECT_EQ(pic(*b).get_as<std::string>("overrides"_key), "");
}

TEST_F(PrefabCommandsTest, UndoOfASecondEditKeepsTheEarlierOverride) {
  auto* weapon = child_named(*a_, "Weapon");
  exec(set_rotation(*weapon, 1.0f));
  exec(set_rotation(*weapon, 2.0f));
  ctx_->editor_manager->undo(*ctx_);
  EXPECT_NE(pic(*a_).get_as<std::string>("overrides"_key), "")
      << "the first edit's mark stays";
}

TEST_F(PrefabCommandsTest, RootImplicitFieldsAreNotRecorded) {
  dynamic value;
  value["position"_key] = std::vector<float>{5, 5};
  exec(std::make_unique<genie::set_field_command>(
      ref(*a_), "position"_key, std::move(value), "PoseComponent"_key));
  EXPECT_EQ(pic(*a_).get_as<std::string>("overrides"_key), "");
}

TEST_F(PrefabCommandsTest, SetterMethodCallRecordsTheField) {
  auto* weapon = child_named(*a_, "Weapon");
  dynamic redo_params;
  redo_params["x"_key] = 3.0f;
  redo_params["y"_key] = 4.0f;
  dynamic undo_params;
  undo_params["x"_key] = 0.0f;
  undo_params["y"_key] = 0.0f;
  exec(std::make_unique<genie::call_method_command>(
      ref(*weapon),
      "set_position"_key,
      std::move(redo_params),
      "set_position"_key,
      std::move(undo_params),
      "PoseComponent"_key));
  EXPECT_NE(
      pic(*a_)
          .get_as<std::string>("overrides"_key)
          .find("PoseComponent position"),
      std::string::npos);
  ctx_->editor_manager->undo(*ctx_);
  EXPECT_EQ(pic(*a_).get_as<std::string>("overrides"_key), "");
}

TEST_F(PrefabCommandsTest, AddAndRemoveComponentRecordAndUndo) {
  auto* weapon = child_named(*a_, "Weapon");
  exec(std::make_unique<genie::add_component_command>(
      ref(*weapon), "TriggerComponent"_key));
  EXPECT_NE(
      pic(*a_)
          .get_as<std::string>("added_components"_key)
          .find("TriggerComponent"),
      std::string::npos);
  ctx_->editor_manager->undo(*ctx_);
  EXPECT_EQ(pic(*a_).get_as<std::string>("added_components"_key), "");

  exec(std::make_unique<genie::remove_component_command>(
      ref(*weapon), "PoseComponent"_key));
  EXPECT_NE(
      pic(*a_)
          .get_as<std::string>("removed_components"_key)
          .find("PoseComponent"),
      std::string::npos);
  ctx_->editor_manager->undo(*ctx_);
  EXPECT_EQ(pic(*a_).get_as<std::string>("removed_components"_key), "");
}

TEST_F(PrefabCommandsTest, DeletingOrMovingAPrefabNodeIsRefused) {
  auto* weapon = child_named(*a_, "Weapon");
  auto loc = genie::locate_object(*ctx_, ref(*weapon));
  ASSERT_TRUE(loc);
  exec(std::make_unique<genie::remove_object_command>(
      ref(*weapon), loc->layer_key, loc->parent_object, loc->own_key));
  EXPECT_NE(child_named(*a_, "Weapon"), nullptr);
  exec(std::make_unique<genie::reparent_object_command>(
      ref(*weapon),
      loc->layer_key,
      loc->parent_object,
      loc->own_key,
      "L"_key,
      std::nullopt,
      "Moved"_key));
  EXPECT_EQ(child_named(*a_, "Weapon"), weapon) << "still under the instance";
  ctx_->editor_manager->undo(*ctx_);
  EXPECT_EQ(child_named(*a_, "Weapon"), weapon);
}

TEST_F(PrefabCommandsTest, DuplicateOfAPrefabNodeIsAnAddedObject) {
  auto* weapon = child_named(*a_, "Weapon");
  auto loc = genie::locate_object(*ctx_, ref(*weapon));
  auto cmd =
      std::make_unique<genie::duplicate_object_command>(ref(*weapon), *loc);
  auto* raw = cmd.get();
  exec(std::move(cmd));
  auto* copy = demo().find_object(raw->created_id());
  ASSERT_NE(copy, nullptr);
  EXPECT_FALSE(genie::is_locked_prefab_node(*copy));
  EXPECT_EQ(copy->get_as<bison::key_t>("prefab_node"_key).id, 0U);
}

TEST_F(PrefabCommandsTest, NoOverridesAreRecordedDuringPlay) {
  ctx_->editor_manager->enter_edit_mode(*ctx_);
  ctx_->editor_manager->play(*ctx_);
  ASSERT_TRUE(ctx_->editor_manager->in_play_session());
  auto* weapon = child_named(*a_, "Weapon");
  exec(set_rotation(*weapon, 1.5f));
  EXPECT_EQ(pic(*a_).get_as<std::string>("overrides"_key), "");
}

// ── prefab commands ──────────────────────────────────────────────────────────

TEST_F(PrefabCommandsTest, InstantiateUndoRedoKeepsTheSameObject) {
  auto cmd = std::make_unique<genie::instantiate_prefab_command>(
      "enemy.prefab",
      "Demo"_key,
      std::nullopt,
      std::nullopt,
      "B",
      std::nullopt);
  auto* raw = cmd.get();
  exec(std::move(cmd));
  const auto id = raw->created_id();
  auto* b = demo().find_object(id);
  ASSERT_NE(b, nullptr);
  ctx_->editor_manager->undo(*ctx_);
  EXPECT_EQ(demo().find_object(id), nullptr);
  ctx_->editor_manager->redo(*ctx_);
  EXPECT_EQ(demo().find_object(id), b);
}

// ── Scene view drop ──────────────────────────────────────────────────────────

namespace {

/// A 200x100 view at the origin, zoom 2, camera at (10, 20): screen (150, 70)
/// is world (35, 30).
genie::view_2d drop_view() {
  genie::view_2d v;
  v.camera = {10.0f, 20.0f};
  v.zoom = 2.0f;
  v.size = {200.0f, 100.0f};
  return v;
}

std::vector<float> position_of(genie::object& o) {
  auto* pose = o.find_component("PoseComponent"_key);
  return pose ? pose->get_as<std::vector<float>>("position"_key) : std::vector<float>{};
}

std::optional<bdg::bison::key_t> drop_enemy(genie::context& ctx, genie::vec2 screen_point) {
  auto ref = genie::drop_asset_at(ctx, "Demo"_key, {"PrefabAsset", "enemy.prefab"}, drop_view(), screen_point);
  return ref ? std::optional<bdg::bison::key_t>{ref->object_id} : std::nullopt;
}

} // namespace

TEST_F(PrefabCommandsTest, DropWithoutSelectionAddsATopLevelInstanceUnderTheCursor) {
  ctx_->editor_manager->clear_selection();
  auto id = drop_enemy(*ctx_, {150.0f, 70.0f});
  ASSERT_TRUE(id);
  auto* dropped = demo().find_object(*id);
  ASSERT_NE(dropped, nullptr);
  EXPECT_NE(genie::find_prefab_instance(*dropped), nullptr);
  EXPECT_EQ(position_of(*dropped), (std::vector<float>{35.0f, 30.0f, 0.0f}));
  EXPECT_FALSE(ctx_->editor_manager->current_selection()) << "the drop selects nothing";
  ctx_->editor_manager->undo(*ctx_);
  EXPECT_EQ(demo().find_object(*id), nullptr) << "one undo step";
}

TEST_F(PrefabCommandsTest, DropAddsChildrenOfTheSelectionAndKeepsItSelected) {
  static_cast<genie::pose_component*>(a_->find_component("PoseComponent"_key))->set_position(5.0f, 10.0f);
  ctx_->editor_manager->select(ref(*a_));
  auto first = drop_enemy(*ctx_, {150.0f, 70.0f});
  auto second = drop_enemy(*ctx_, {110.0f, 50.0f});
  ASSERT_TRUE(first);
  ASSERT_TRUE(second);
  auto sel = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(sel);
  EXPECT_EQ(sel->object_id, a_->id()) << "the parent stays selected";
  auto* child = demo().find_object(*first);
  ASSERT_NE(child, nullptr);
  EXPECT_NE(child_named(*a_, child->get_as<std::string>("name"_key)), nullptr);
  EXPECT_EQ(position_of(*child), (std::vector<float>{30.0f, 20.0f, 0.0f})) << "local to the parent";
  auto* other = demo().find_object(*second);
  ASSERT_NE(other, nullptr);
  EXPECT_EQ(position_of(*other), (std::vector<float>{10.0f, 10.0f, 0.0f}));
}

TEST_F(PrefabCommandsTest, ApplyUndoRestoresFileBytesAndOtherInstances) {
  const std::string before =
      ctx_->prefab_manager->read_file("enemy.prefab").value();
  auto* weapon = child_named(*a_, "Weapon");
  exec(set_rotation(*weapon, 2.5f));
  auto* enemy_weapon = child_named(*enemy_, "Weapon");
  ASSERT_FLOAT_EQ(
      enemy_weapon->find_component("PoseComponent"_key)
          ->get_as<float>("rotation"_key),
      0.0f);

  exec(std::make_unique<genie::apply_prefab_command>(
      ref(*a_), "enemy.prefab", ref(*a_), genie::override_filter{}));
  EXPECT_FLOAT_EQ(
      enemy_weapon->find_component("PoseComponent"_key)
          ->get_as<float>("rotation"_key),
      2.5f);
  EXPECT_EQ(pic(*a_).get_as<std::string>("overrides"_key), "");

  ctx_->editor_manager->undo(*ctx_);
  EXPECT_EQ(ctx_->prefab_manager->read_file("enemy.prefab").value(), before)
      << "exact old bytes";
  EXPECT_FLOAT_EQ(
      enemy_weapon->find_component("PoseComponent"_key)
          ->get_as<float>("rotation"_key),
      0.0f);
  EXPECT_NE(pic(*a_).get_as<std::string>("overrides"_key), "")
      << "the mark is back";
  EXPECT_FLOAT_EQ(
      child_named(*a_, "Weapon")
          ->find_component("PoseComponent"_key)
          ->get_as<float>("rotation"_key),
      2.5f);

  ctx_->editor_manager->redo(*ctx_);
  EXPECT_FLOAT_EQ(
      enemy_weapon->find_component("PoseComponent"_key)
          ->get_as<float>("rotation"_key),
      2.5f);
}

TEST_F(PrefabCommandsTest, RevertUndoBringsBackValuesAndAddedObjects) {
  auto* weapon = child_named(*a_, "Weapon");
  exec(set_rotation(*weapon, 2.5f));
  weapon->add_child("Gem"_key, as_ptr(genie::object::create("Gem")));
  demo().reindex_objects();
  exec(std::make_unique<genie::revert_prefab_command>(
      ref(*a_), ref(*a_), genie::override_filter{}));
  EXPECT_EQ(child_named(*weapon, "Gem"), nullptr);
  EXPECT_FLOAT_EQ(
      weapon->find_component("PoseComponent"_key)
          ->get_as<float>("rotation"_key),
      0.0f);
  ctx_->editor_manager->undo(*ctx_);
  EXPECT_EQ(child_named(*a_, "Weapon"), weapon) << "same live object";
  EXPECT_NE(child_named(*weapon, "Gem"), nullptr);
  EXPECT_FLOAT_EQ(
      weapon->find_component("PoseComponent"_key)
          ->get_as<float>("rotation"_key),
      2.5f);
}

TEST_F(PrefabCommandsTest, CreateUndoRemovesNewFileAndLink) {
  auto plain = genie::object::create("Crate");
  auto* crate = plain.get();
  layer_l().add_object("Crate"_key, as_ptr(plain));
  demo().reindex_objects();
  exec(std::make_unique<genie::create_prefab_command>(
      ref(*crate), "crate.prefab", false));
  EXPECT_NE(genie::find_prefab_instance(*crate), nullptr);
  ctx_->editor_manager->undo(*ctx_);
  EXPECT_EQ(genie::find_prefab_instance(*crate), nullptr);
  EXPECT_FALSE(ctx_->prefab_manager->read_file("crate.prefab").has_value());
  ctx_->editor_manager->redo(*ctx_);
  EXPECT_NE(genie::find_prefab_instance(*crate), nullptr);
  EXPECT_TRUE(ctx_->prefab_manager->read_file("crate.prefab").has_value());
}

TEST_F(PrefabCommandsTest, UnpackUndoRestoresTheLink) {
  exec(std::make_unique<genie::unpack_prefab_command>(ref(*a_), false));
  EXPECT_EQ(genie::find_prefab_instance(*a_), nullptr);
  ctx_->editor_manager->undo(*ctx_);
  ASSERT_NE(genie::find_prefab_instance(*a_), nullptr);
  EXPECT_TRUE(genie::is_locked_prefab_node(*child_named(*a_, "Weapon")));
}

TEST_F(PrefabCommandsTest, FailedCommandLeavesSceneUnchanged) {
  auto cmd = std::make_unique<genie::create_prefab_command>(
      ref(*enemy_), "enemy.prefab", false);
  auto* raw = cmd.get();
  exec(std::move(cmd));
  EXPECT_FALSE(raw->error().empty()) << "file exists, no overwrite";
  EXPECT_NE(genie::find_prefab_instance(*enemy_), nullptr);
}
