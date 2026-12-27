// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/editor/editor_command.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/scene_path.hpp"
#include "src/events/event.hpp"
#include "src/events/event_manager.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include "src/rmi/rmi.hpp"

#include <memory>
#include <optional>
#include <vector>

using namespace bdg::bison;
using namespace bdg::bison::rmi;

namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace bison = bdg::bison;
namespace test = bdg::genie::test;

namespace {

// A headless genie::server session's genie::context (editor_manager wired up
// exactly as production code sees it -- GenieSessionTest)
// with an empty "Demo" scene (one layer "L", no objects) loaded through
// scene_manager. Individual tests populate it further via
// editor_manager::execute(), exercising the same path a real hierarchy
// window would.
struct EditorManagerTest : public test::GenieSessionTest {
  void SetUp() override {
    test::GenieSessionTest::SetUp();

    auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    s->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    s->save("scene.bin", ctx_->resource_dir);
    ctx_->scene_manager->load("scene.bin", "Demo"_key);
  }
};

// A throwaway Object subclass, registered only so tests can exercise
// create_object_command's object_class parameter against a real registered
// class beyond the shipped base "Object" (see object.hpp's "Subclassing
// for scripting/extension" doc comment). Safe to call more than once
// (dynamic::addClass() returns false, not throwing, on a duplicate
// registration -- see register_asset()'s own doc comment).
class test_widget_object : public genie::object {
 public:
  explicit test_widget_object(dynamic&& base) : object(std::move(base)) {}
};

void register_test_widget_object() {
  auto proto = dynamic_ptr{"TestWidgetObject"_rkey, {}};
  proto->addField("power"_rkey, field{int32_t{7}, attr<DisplayName>("Power")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Test Widget"));
  dynamic::addClass("genie"_key, std::move(proto), "Object"_key,
                     dynamic::make_factory<test_widget_object>("genie"_key, "TestWidgetObject"_key));
}

} // namespace

// ── Undo/redo stack mechanics ────────────────────────────────────────────────

TEST_F(EditorManagerTest, ExecuteAppliesRedoImmediatelyAndEnablesUndo) {
  EXPECT_FALSE(ctx_->editor_manager->can_undo());

  auto cmd = std::make_unique<genie::create_object_command>("Demo"_key, "L"_key, std::nullopt, "obj"_key, "A");
  ctx_->editor_manager->execute(*ctx_, std::move(cmd));

  EXPECT_TRUE(ctx_->editor_manager->can_undo());
  EXPECT_FALSE(ctx_->editor_manager->can_redo());

  auto* lyr = genie::resolve_layer(*ctx_, "Demo"_key, "L"_key);
  ASSERT_NE(lyr, nullptr);
  size_t count = 0;
  lyr->for_each_descendant([&](genie::object&) { ++count; });
  EXPECT_EQ(count, 1u);
}

TEST_F(EditorManagerTest, UndoReversesAndRedoReappliesACreate) {
  auto cmd = std::make_unique<genie::create_object_command>("Demo"_key, "L"_key, std::nullopt, "obj"_key, "A");
  auto* raw_cmd = cmd.get();
  ctx_->editor_manager->execute(*ctx_, std::move(cmd));
  auto id = raw_cmd->created_id();

  EXPECT_NE(genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, id}), nullptr);

  EXPECT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, id}), nullptr);
  EXPECT_TRUE(ctx_->editor_manager->can_redo());

  EXPECT_TRUE(ctx_->editor_manager->redo(*ctx_));
  EXPECT_NE(genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, id}), nullptr);
}

TEST_F(EditorManagerTest, UndoOnAnEmptyStackIsANoOp) {
  EXPECT_FALSE(ctx_->editor_manager->undo(*ctx_));
}

TEST_F(EditorManagerTest, RedoOnAnEmptyStackIsANoOp) {
  EXPECT_FALSE(ctx_->editor_manager->redo(*ctx_));
}

TEST_F(EditorManagerTest, ExecutingANewCommandClearsTheRedoStack) {
  auto cmd_a = std::make_unique<genie::create_object_command>("Demo"_key, "L"_key, std::nullopt, "a"_key, "A");
  ctx_->editor_manager->execute(*ctx_, std::move(cmd_a));
  ctx_->editor_manager->undo(*ctx_);
  ASSERT_TRUE(ctx_->editor_manager->can_redo());

  auto cmd_b = std::make_unique<genie::create_object_command>("Demo"_key, "L"_key, std::nullopt, "b"_key, "B");
  ctx_->editor_manager->execute(*ctx_, std::move(cmd_b));
  EXPECT_FALSE(ctx_->editor_manager->can_redo());
}

// ── create_object_command ────────────────────────────────────────────────────

TEST_F(EditorManagerTest, CreateNestedChildRelinksParentPointers) {
  // Proves the object::add_child()-doesn't-relink gap is closed by
  // create_object_command's attach_object() call: world_transform()/the
  // object_parent chain must be correct for a nested (non-layer-root) create.
  auto cmd_parent =
      std::make_unique<genie::create_object_command>("Demo"_key, "L"_key, std::nullopt, "parent"_key, "Parent");
  auto* parent_cmd = cmd_parent.get();
  ctx_->editor_manager->execute(*ctx_, std::move(cmd_parent));
  auto parent_id = parent_cmd->created_id();

  auto cmd_child = std::make_unique<genie::create_object_command>(
      "Demo"_key, "L"_key, genie::object_ref{"Demo"_key, parent_id}, "child"_key, "Child");
  auto* child_cmd = cmd_child.get();
  ctx_->editor_manager->execute(*ctx_, std::move(cmd_child));
  auto child_id = child_cmd->created_id();

  auto* child = genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, child_id});
  ASSERT_NE(child, nullptr);
  auto parent_ud = std::dynamic_pointer_cast<genie::object_parent>(child->getUserdata());
  ASSERT_NE(parent_ud, nullptr);
  EXPECT_NE(parent_ud->parent, nullptr);
  EXPECT_EQ(parent_ud->owning_layer, genie::resolve_layer(*ctx_, "Demo"_key, "L"_key));
}

TEST_F(EditorManagerTest, UndoOfANestedCreateRemovesOnlyTheChild) {
  auto cmd_parent =
      std::make_unique<genie::create_object_command>("Demo"_key, "L"_key, std::nullopt, "parent"_key, "Parent");
  auto* parent_cmd = cmd_parent.get();
  ctx_->editor_manager->execute(*ctx_, std::move(cmd_parent));
  auto parent_id = parent_cmd->created_id();

  auto cmd_child = std::make_unique<genie::create_object_command>(
      "Demo"_key, "L"_key, genie::object_ref{"Demo"_key, parent_id}, "child"_key, "Child");
  auto* child_cmd = cmd_child.get();
  ctx_->editor_manager->execute(*ctx_, std::move(cmd_child));
  auto child_id = child_cmd->created_id();

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, child_id}), nullptr);
  EXPECT_NE(genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, parent_id}), nullptr);
}

TEST_F(EditorManagerTest, CreateWithAnExplicitObjectClassInstantiatesThatConcreteType) {
  register_test_widget_object();
  auto cmd = std::make_unique<genie::create_object_command>(
      "Demo"_key, "L"_key, std::nullopt, "obj"_key, "Widget", "TestWidgetObject"_key);
  auto* create_cmd = cmd.get();
  ctx_->editor_manager->execute(*ctx_, std::move(cmd));
  auto id = create_cmd->created_id();

  auto* obj = genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, id});
  ASSERT_NE(obj, nullptr);
  EXPECT_NE(dynamic_cast<test_widget_object*>(obj), nullptr);
  EXPECT_EQ((*obj)["power"_key].as<int32_t>(), 7); // inherited default from the registered class
}

TEST_F(EditorManagerTest, UndoRedoOfACreateWithAnExplicitObjectClassPreservesItsConcreteType) {
  register_test_widget_object();
  auto cmd = std::make_unique<genie::create_object_command>(
      "Demo"_key, "L"_key, std::nullopt, "obj"_key, "Widget", "TestWidgetObject"_key);
  auto* create_cmd = cmd.get();
  ctx_->editor_manager->execute(*ctx_, std::move(cmd));
  auto id = create_cmd->created_id();

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, id}), nullptr);

  ASSERT_TRUE(ctx_->editor_manager->redo(*ctx_));
  auto* obj = genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, id});
  ASSERT_NE(obj, nullptr);
  EXPECT_NE(dynamic_cast<test_widget_object*>(obj), nullptr);
}

TEST_F(EditorManagerTest, CreateWithAnUnregisteredObjectClassFallsBackToAPlainObject) {
  auto cmd = std::make_unique<genie::create_object_command>(
      "Demo"_key, "L"_key, std::nullopt, "obj"_key, "Ghost", bison::key_t{"NoSuchClass"});
  auto* create_cmd = cmd.get();
  ctx_->editor_manager->execute(*ctx_, std::move(cmd));
  auto id = create_cmd->created_id();

  auto* obj = genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, id});
  ASSERT_NE(obj, nullptr);
  EXPECT_EQ((*obj)["name"_key].as<std::string>(), "Ghost");
}

// ── remove_object_command ────────────────────────────────────────────────────

TEST_F(EditorManagerTest, RemoveObjectCommandEvictsAndUndoRestoresIt) {
  auto cmd = std::make_unique<genie::create_object_command>("Demo"_key, "L"_key, std::nullopt, "obj"_key, "A");
  auto* create_cmd = cmd.get();
  ctx_->editor_manager->execute(*ctx_, std::move(cmd));
  auto id = create_cmd->created_id();

  auto remove_cmd = std::make_unique<genie::remove_object_command>(
      genie::object_ref{"Demo"_key, id}, "L"_key, std::nullopt, "obj"_key);
  ctx_->editor_manager->execute(*ctx_, std::move(remove_cmd));
  EXPECT_EQ(genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, id}), nullptr);

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  auto* restored = genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, id});
  ASSERT_NE(restored, nullptr);
  EXPECT_EQ((*restored)["name"_key].as<std::string>(), "A");
}

// ── add_component_command / remove_component_command ────────────────────────

TEST_F(EditorManagerTest, AddComponentCommandAttachesADefaultInstanceAndUndoRemovesIt) {
  auto cmd = std::make_unique<genie::create_object_command>("Demo"_key, "L"_key, std::nullopt, "obj"_key, "A");
  auto* create_cmd = cmd.get();
  ctx_->editor_manager->execute(*ctx_, std::move(cmd));
  auto id = create_cmd->created_id();
  auto* obj = genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, id});
  ASSERT_NE(obj, nullptr);
  EXPECT_EQ(obj->find_component("PoseComponent"_key), nullptr);

  auto add_cmd =
      std::make_unique<genie::add_component_command>(genie::object_ref{"Demo"_key, id}, "PoseComponent"_key);
  ctx_->editor_manager->execute(*ctx_, std::move(add_cmd));
  EXPECT_NE(obj->find_component("PoseComponent"_key), nullptr);

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(obj->find_component("PoseComponent"_key), nullptr);
}

TEST_F(EditorManagerTest, RemoveComponentCommandDetachesAndUndoRestoresFieldEdits) {
  auto cmd = std::make_unique<genie::create_object_command>("Demo"_key, "L"_key, std::nullopt, "obj"_key, "A");
  auto* create_cmd = cmd.get();
  ctx_->editor_manager->execute(*ctx_, std::move(cmd));
  auto id = create_cmd->created_id();
  auto* obj = genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, id});
  ASSERT_NE(obj, nullptr);

  ctx_->editor_manager->execute(
      *ctx_, std::make_unique<genie::add_component_command>(genie::object_ref{"Demo"_key, id}, "PoseComponent"_key));

  // Edit a field on the component directly (bypassing the command queue) so
  // removal is proven to preserve it via a clone, not just recreate a
  // default instance on undo.
  auto* comp = obj->find_component("PoseComponent"_key);
  ASSERT_NE(comp, nullptr);
  (*comp)["rotation"_key] = 42.0f;

  auto remove_cmd =
      std::make_unique<genie::remove_component_command>(genie::object_ref{"Demo"_key, id}, "PoseComponent"_key);
  ctx_->editor_manager->execute(*ctx_, std::move(remove_cmd));
  EXPECT_EQ(obj->find_component("PoseComponent"_key), nullptr);

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  auto* restored = obj->find_component("PoseComponent"_key);
  ASSERT_NE(restored, nullptr);
  EXPECT_FLOAT_EQ((*restored)["rotation"_key].as<float>(), 42.0f);
}

TEST_F(EditorManagerTest, RemoveComponentCommandWithNoSuchComponentIsANoOp) {
  auto cmd = std::make_unique<genie::create_object_command>("Demo"_key, "L"_key, std::nullopt, "obj"_key, "A");
  auto* create_cmd = cmd.get();
  ctx_->editor_manager->execute(*ctx_, std::move(cmd));
  auto id = create_cmd->created_id();

  auto remove_cmd =
      std::make_unique<genie::remove_component_command>(genie::object_ref{"Demo"_key, id}, "PoseComponent"_key);
  ctx_->editor_manager->execute(*ctx_, std::move(remove_cmd));

  // Nothing to undo -- redo() found no matching component and never
  // captured a clone, so the command is inert both ways.
  ASSERT_TRUE(ctx_->editor_manager->can_undo());
  EXPECT_TRUE(ctx_->editor_manager->undo(*ctx_));
}

TEST_F(EditorManagerTest, RemoveComponentCommandKeepsTheLayerComponentIndexConsistent) {
  // add_component_command::undo() and remove_component_command::redo() both
  // detach a component -- exercised through the real undo/redo path (rather
  // than calling object::remove_component() directly) to prove neither
  // still bypasses it via a raw remove_collection_entry() call, which would
  // leave the owning layer's component index (spec/04_scene_graph/DESIGN.md)
  // stale.
  auto cmd = std::make_unique<genie::create_object_command>("Demo"_key, "L"_key, std::nullopt, "obj"_key, "A");
  auto* create_cmd = cmd.get();
  ctx_->editor_manager->execute(*ctx_, std::move(cmd));
  auto id = create_cmd->created_id();

  auto* lyr = genie::resolve_layer(*ctx_, "Demo"_key, "L"_key);
  ASSERT_NE(lyr, nullptr);
  auto count_pose_components = [&] {
    int count = 0;
    lyr->for_each_component<genie::pose_component>(
        "PoseComponent"_key, [&](genie::object&, genie::pose_component&) { ++count; });
    return count;
  };

  EXPECT_EQ(count_pose_components(), 0);

  ctx_->editor_manager->execute(
      *ctx_, std::make_unique<genie::add_component_command>(genie::object_ref{"Demo"_key, id}, "PoseComponent"_key));
  EXPECT_EQ(count_pose_components(), 1);

  ctx_->editor_manager->execute(
      *ctx_,
      std::make_unique<genie::remove_component_command>(genie::object_ref{"Demo"_key, id}, "PoseComponent"_key));
  EXPECT_EQ(count_pose_components(), 0);

  // remove_component_command::undo() restores via object::set_component(),
  // already covered by SetComponentOnAnAttachedObjectIsPickedUpByTheNextQuery
  // in test_component_index.cpp -- round-trip it here too for full coverage
  // of this command pair specifically.
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(count_pose_components(), 1);

  // add_component_command::undo() is the other detach path.
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(count_pose_components(), 0);
}

// ── set_field_command ────────────────────────────────────────────────────────

TEST_F(EditorManagerTest, SetFieldCommandSetsAndUndoRestoresTheOldValue) {
  auto cmd = std::make_unique<genie::create_object_command>("Demo"_key, "L"_key, std::nullopt, "obj"_key, "Old");
  auto* create_cmd = cmd.get();
  ctx_->editor_manager->execute(*ctx_, std::move(cmd));
  auto id = create_cmd->created_id();

  dynamic new_value;
  new_value["name"_key] = std::string{"New"};
  auto set_cmd =
      std::make_unique<genie::set_field_command>(genie::object_ref{"Demo"_key, id}, "name"_key, new_value);
  ctx_->editor_manager->execute(*ctx_, std::move(set_cmd));

  auto* obj = genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, id});
  ASSERT_NE(obj, nullptr);
  EXPECT_EQ((*obj)["name"_key].as<std::string>(), "New");

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ((*obj)["name"_key].as<std::string>(), "Old");
}

TEST_F(EditorManagerTest, SetFieldCommandOnAComponentTargetsTheComponentNotTheObject) {
  auto cmd = std::make_unique<genie::create_object_command>("Demo"_key, "L"_key, std::nullopt, "obj"_key, "A");
  auto* create_cmd = cmd.get();
  ctx_->editor_manager->execute(*ctx_, std::move(cmd));
  auto id = create_cmd->created_id();
  ctx_->editor_manager->execute(
      *ctx_, std::make_unique<genie::add_component_command>(genie::object_ref{"Demo"_key, id}, "PoseComponent"_key));

  dynamic new_value;
  new_value["rotation"_key] = 7.5f;
  auto set_cmd = std::make_unique<genie::set_field_command>(
      genie::object_ref{"Demo"_key, id}, "rotation"_key, new_value, "PoseComponent"_key);
  ctx_->editor_manager->execute(*ctx_, std::move(set_cmd));

  auto* obj = genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, id});
  ASSERT_NE(obj, nullptr);
  auto* comp = obj->find_component("PoseComponent"_key);
  ASSERT_NE(comp, nullptr);
  EXPECT_FLOAT_EQ((*comp)["rotation"_key].as<float>(), 7.5f);
  // The object itself must not have gained a stray top-level field.
  EXPECT_EQ(obj->findField<float>("rotation"_key), nullptr);

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_FLOAT_EQ((*comp)["rotation"_key].as<float>(), 0.0f); // PoseComponent's registered default.
}

// ── call_method_command ──────────────────────────────────────────────────────

TEST_F(EditorManagerTest, CallMethodCommandInvokesRedoAndUndoMethods) {
  auto cmd = std::make_unique<genie::create_object_command>("Demo"_key, "L"_key, std::nullopt, "obj"_key, "Counter");
  auto* create_cmd = cmd.get();
  ctx_->editor_manager->execute(*ctx_, std::move(cmd));
  auto id = create_cmd->created_id();

  // No built-in genie::object method fits here, so attach two test-only
  // instance-level methods directly to the already-loaded live object --
  // dynamic::call()'s findMethod() checks instance-level methods_ before
  // the class chain, so this exercises call_method_command identically to
  // a real class-registered method.
  auto* obj = genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, id});
  ASSERT_NE(obj, nullptr);
  (*obj)["count"_key] = int32_t{0};
  obj->addMethod(
      "bump"_rkey, method{[](dynamic& self, const dynamic&) -> dynamic {
        self["count"_key] = self["count"_key].as<int32_t>() + 1;
        return dynamic{};
      }});
  obj->addMethod(
      "unbump"_rkey, method{[](dynamic& self, const dynamic&) -> dynamic {
        self["count"_key] = self["count"_key].as<int32_t>() - 1;
        return dynamic{};
      }});

  auto call_cmd = std::make_unique<genie::call_method_command>(
      genie::object_ref{"Demo"_key, id}, "bump"_key, dynamic{}, "unbump"_key, dynamic{});
  ctx_->editor_manager->execute(*ctx_, std::move(call_cmd));
  EXPECT_EQ((*obj)["count"_key].as<int32_t>(), 1);

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ((*obj)["count"_key].as<int32_t>(), 0);
}

TEST_F(EditorManagerTest, CallMethodCommandOnAComponentTargetsTheComponentAndDirtyTracksTheQuadTree) {
  // Iteration 3's transform gizmo (src/imgui/genie_ui_renderer.cpp) commits
  // drags through call_method_command's component_class parameter rather
  // than set_field_command, specifically so PoseComponent's real
  // set_position() setter (which marks the owning layer's quad-tree cells
  // dirty) runs -- not a raw field write. This test exercises that
  // parameter directly, mirroring
  // SetFieldCommandOnAComponentTargetsTheComponentNotTheObject.
  auto cmd = std::make_unique<genie::create_object_command>("Demo"_key, "L"_key, std::nullopt, "obj"_key, "A");
  auto* create_cmd = cmd.get();
  ctx_->editor_manager->execute(*ctx_, std::move(cmd));
  auto id = create_cmd->created_id();
  ctx_->editor_manager->execute(
      *ctx_, std::make_unique<genie::add_component_command>(genie::object_ref{"Demo"_key, id}, "PoseComponent"_key));

  dynamic new_params, old_params;
  new_params["x"_key] = 12.0f;
  new_params["y"_key] = -4.0f;
  old_params["x"_key] = 0.0f;
  old_params["y"_key] = 0.0f;
  auto move_cmd = std::make_unique<genie::call_method_command>(genie::object_ref{"Demo"_key, id}, "set_position"_key,
      new_params, "set_position"_key, old_params, "PoseComponent"_key);
  ctx_->editor_manager->execute(*ctx_, std::move(move_cmd));

  auto* obj = genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, id});
  ASSERT_NE(obj, nullptr);
  auto* comp = dynamic_cast<genie::pose_component*>(obj->find_component("PoseComponent"_key));
  ASSERT_NE(comp, nullptr);
  genie::vec2 position = static_cast<genie::vec2>(genie::vec2_field_view((*comp)["position"_key]));
  EXPECT_FLOAT_EQ(position.x, 12.0f);
  EXPECT_FLOAT_EQ(position.y, -4.0f);
  // The object itself must not have gained a stray top-level field.
  EXPECT_EQ(obj->findField<std::vector<float>>("position"_key), nullptr);

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  position = static_cast<genie::vec2>(genie::vec2_field_view((*comp)["position"_key]));
  EXPECT_FLOAT_EQ(position.x, 0.0f);
  EXPECT_FLOAT_EQ(position.y, 0.0f);
}

// ── reparent_object_command ──────────────────────────────────────────────────

TEST_F(EditorManagerTest, ReparentObjectCommandMovesATopLevelObjectUnderAnotherObject) {
  auto cmd_a = std::make_unique<genie::create_object_command>("Demo"_key, "L"_key, std::nullopt, "a"_key, "A");
  auto* a_cmd = cmd_a.get();
  ctx_->editor_manager->execute(*ctx_, std::move(cmd_a));
  auto a_id = a_cmd->created_id();

  auto cmd_b = std::make_unique<genie::create_object_command>("Demo"_key, "L"_key, std::nullopt, "b"_key, "B");
  auto* b_cmd = cmd_b.get();
  ctx_->editor_manager->execute(*ctx_, std::move(cmd_b));
  auto b_id = b_cmd->created_id();

  genie::object_ref a_ref{"Demo"_key, a_id};
  genie::object_ref b_ref{"Demo"_key, b_id};

  auto reparent_cmd = std::make_unique<genie::reparent_object_command>(
      b_ref, "L"_key, std::nullopt, "b"_key, "L"_key, a_ref, "b_under_a"_key);
  ctx_->editor_manager->execute(*ctx_, std::move(reparent_cmd));

  auto* a = genie::resolve_object(*ctx_, a_ref);
  ASSERT_NE(a, nullptr);
  auto* b = genie::resolve_object(*ctx_, b_ref);
  ASSERT_NE(b, nullptr);

  auto parent_ud = std::dynamic_pointer_cast<genie::object_parent>(b->getUserdata());
  ASSERT_NE(parent_ud, nullptr);
  EXPECT_EQ(parent_ud->parent, a);

  // b's collection entry under a's "children" holds the same object.
  auto* children = a->findField<bison::dynamic_ptr>("children"_key);
  ASSERT_NE(children, nullptr);
  bool found = false;
  (*children)->forEachChild<genie::object>([&](bison::key_t, genie::object& child) {
    if (&child == b)
      found = true;
  });
  EXPECT_TRUE(found);
}

TEST_F(EditorManagerTest, ReparentObjectCommandUndoRestoresTheOriginalParent) {
  auto cmd_a = std::make_unique<genie::create_object_command>("Demo"_key, "L"_key, std::nullopt, "a"_key, "A");
  auto* a_cmd = cmd_a.get();
  ctx_->editor_manager->execute(*ctx_, std::move(cmd_a));
  auto a_id = a_cmd->created_id();

  auto cmd_b = std::make_unique<genie::create_object_command>("Demo"_key, "L"_key, std::nullopt, "b"_key, "B");
  auto* b_cmd = cmd_b.get();
  ctx_->editor_manager->execute(*ctx_, std::move(cmd_b));
  auto b_id = b_cmd->created_id();

  genie::object_ref a_ref{"Demo"_key, a_id};
  genie::object_ref b_ref{"Demo"_key, b_id};

  ctx_->editor_manager->execute(*ctx_,
      std::make_unique<genie::reparent_object_command>(
          b_ref, "L"_key, std::nullopt, "b"_key, "L"_key, a_ref, "b_under_a"_key));

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));

  // b is a top-level object of L again, not a's child.
  auto* a = genie::resolve_object(*ctx_, a_ref);
  ASSERT_NE(a, nullptr);
  auto* b = genie::resolve_object(*ctx_, b_ref);
  ASSERT_NE(b, nullptr);
  auto parent_ud = std::dynamic_pointer_cast<genie::object_parent>(b->getUserdata());
  ASSERT_NE(parent_ud, nullptr);
  EXPECT_EQ(parent_ud->parent, nullptr);
}

TEST_F(EditorManagerTest, ReparentObjectCommandPreservesTheMovedObjectsIdAndSubtree) {
  auto cmd_parent =
      std::make_unique<genie::create_object_command>("Demo"_key, "L"_key, std::nullopt, "parent"_key, "Parent");
  auto* parent_cmd = cmd_parent.get();
  ctx_->editor_manager->execute(*ctx_, std::move(cmd_parent));
  auto parent_id = parent_cmd->created_id();

  auto cmd_child = std::make_unique<genie::create_object_command>(
      "Demo"_key, "L"_key, genie::object_ref{"Demo"_key, parent_id}, "child"_key, "Child");
  auto* child_cmd = cmd_child.get();
  ctx_->editor_manager->execute(*ctx_, std::move(cmd_child));
  auto child_id = child_cmd->created_id();

  auto cmd_new_home =
      std::make_unique<genie::create_object_command>("Demo"_key, "L"_key, std::nullopt, "new_home"_key, "NewHome");
  auto* new_home_cmd = cmd_new_home.get();
  ctx_->editor_manager->execute(*ctx_, std::move(cmd_new_home));
  auto new_home_id = new_home_cmd->created_id();

  genie::object_ref parent_ref{"Demo"_key, parent_id};
  genie::object_ref new_home_ref{"Demo"_key, new_home_id};

  // Move "Parent" (with its "Child" subtree) under "NewHome".
  ctx_->editor_manager->execute(*ctx_,
      std::make_unique<genie::reparent_object_command>(
          parent_ref, "L"_key, std::nullopt, "parent"_key, "L"_key, new_home_ref, "parent_under_new_home"_key));

  // The moved object keeps its own id and is still findable by it.
  auto* moved_parent = genie::resolve_object(*ctx_, parent_ref);
  ASSERT_NE(moved_parent, nullptr);
  EXPECT_EQ((*moved_parent)["id"_key].as<bison::key_t>().id, parent_id.id);

  // Its child subtree moved along with it and is still resolvable.
  auto* child = genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, child_id});
  ASSERT_NE(child, nullptr);
  auto child_parent_ud = std::dynamic_pointer_cast<genie::object_parent>(child->getUserdata());
  ASSERT_NE(child_parent_ud, nullptr);
  EXPECT_EQ(child_parent_ud->parent, moved_parent);
}

// ── Selection (transient, not undo-tracked) ──────────────────────────────────

TEST_F(EditorManagerTest, SelectSetsCurrentSelection) {
  EXPECT_FALSE(ctx_->editor_manager->current_selection().has_value());

  genie::object_ref ref{"Demo"_key, bison::key_t{123u}};
  ctx_->editor_manager->select(ref);
  auto sel = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(sel.has_value());
  EXPECT_EQ(sel->scene_name.id, ref.scene_name.id);
  EXPECT_EQ(sel->object_id.id, ref.object_id.id);
}

TEST_F(EditorManagerTest, ClearSelectionResetsCurrentSelection) {
  ctx_->editor_manager->select(genie::object_ref{"Demo"_key, bison::key_t{123u}});
  ctx_->editor_manager->clear_selection();
  EXPECT_FALSE(ctx_->editor_manager->current_selection().has_value());
}

TEST_F(EditorManagerTest, SelectDoesNotAffectUndoRedoStacks) {
  ctx_->editor_manager->select(genie::object_ref{"Demo"_key, bison::key_t{123u}});
  EXPECT_FALSE(ctx_->editor_manager->can_undo());
  EXPECT_FALSE(ctx_->editor_manager->can_redo());
}

// ── Multi-selection ───────────────────────────────────────────────────────────

TEST_F(EditorManagerTest, SelectReplacesTheWholeSelectionWithOneEntry) {
  genie::object_ref a{"Demo"_key, bison::key_t{1u}};
  genie::object_ref b{"Demo"_key, bison::key_t{2u}};
  ctx_->editor_manager->toggle_selection(a);
  ctx_->editor_manager->toggle_selection(b);
  ASSERT_EQ(ctx_->editor_manager->selected_objects().size(), 2u);

  ctx_->editor_manager->select(a);
  EXPECT_EQ(ctx_->editor_manager->selected_objects().size(), 1u);
  EXPECT_TRUE(ctx_->editor_manager->is_selected(a));
  EXPECT_FALSE(ctx_->editor_manager->is_selected(b));
}

TEST_F(EditorManagerTest, ToggleSelectionAddsThenRemovesWithoutDisturbingOthers) {
  genie::object_ref a{"Demo"_key, bison::key_t{1u}};
  genie::object_ref b{"Demo"_key, bison::key_t{2u}};
  ctx_->editor_manager->select(a);
  ctx_->editor_manager->toggle_selection(b);
  EXPECT_TRUE(ctx_->editor_manager->is_selected(a));
  EXPECT_TRUE(ctx_->editor_manager->is_selected(b));

  ctx_->editor_manager->toggle_selection(b);
  EXPECT_TRUE(ctx_->editor_manager->is_selected(a));
  EXPECT_FALSE(ctx_->editor_manager->is_selected(b));
}

TEST_F(EditorManagerTest, SetSelectionReplacesWithACallerSuppliedList) {
  genie::object_ref a{"Demo"_key, bison::key_t{1u}};
  genie::object_ref b{"Demo"_key, bison::key_t{2u}};
  genie::object_ref c{"Demo"_key, bison::key_t{3u}};
  ctx_->editor_manager->select(a);

  ctx_->editor_manager->set_selection({a, b, c});
  auto selected = ctx_->editor_manager->selected_objects();
  ASSERT_EQ(selected.size(), 3u);
  EXPECT_TRUE(ctx_->editor_manager->is_selected(a));
  EXPECT_TRUE(ctx_->editor_manager->is_selected(b));
  EXPECT_TRUE(ctx_->editor_manager->is_selected(c));
}

TEST_F(EditorManagerTest, CurrentSelectionReturnsThePrimaryMostRecentlyAddedEntry) {
  genie::object_ref a{"Demo"_key, bison::key_t{1u}};
  genie::object_ref b{"Demo"_key, bison::key_t{2u}};
  ctx_->editor_manager->select(a);
  ctx_->editor_manager->toggle_selection(b);

  auto primary = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(primary.has_value());
  EXPECT_EQ(*primary, b);

  ctx_->editor_manager->set_selection({b, a});
  primary = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(primary.has_value());
  EXPECT_EQ(*primary, a);
}

TEST_F(EditorManagerTest, ClearSelectionEmptiesTheWholeSelectionSet) {
  ctx_->editor_manager->set_selection(
      {genie::object_ref{"Demo"_key, bison::key_t{1u}}, genie::object_ref{"Demo"_key, bison::key_t{2u}}});
  ctx_->editor_manager->clear_selection();
  EXPECT_TRUE(ctx_->editor_manager->selected_objects().empty());
  EXPECT_FALSE(ctx_->editor_manager->current_selection().has_value());
}

TEST_F(EditorManagerTest, ToggleAndSetSelectionDoNotAffectUndoRedoStacks) {
  ctx_->editor_manager->toggle_selection(genie::object_ref{"Demo"_key, bison::key_t{1u}});
  ctx_->editor_manager->set_selection({genie::object_ref{"Demo"_key, bison::key_t{2u}}});
  EXPECT_FALSE(ctx_->editor_manager->can_undo());
  EXPECT_FALSE(ctx_->editor_manager->can_redo());
}

// ── Transform tool (transient, not undo-tracked) ─────────────────────────────

TEST_F(EditorManagerTest, ToolDefaultsToNone) {
  EXPECT_EQ(ctx_->editor_manager->current_tool(), genie::transform_tool::none);
}

TEST_F(EditorManagerTest, SetToolChangesCurrentTool) {
  ctx_->editor_manager->set_tool(genie::transform_tool::move);
  EXPECT_EQ(ctx_->editor_manager->current_tool(), genie::transform_tool::move);
  ctx_->editor_manager->set_tool(genie::transform_tool::scale);
  EXPECT_EQ(ctx_->editor_manager->current_tool(), genie::transform_tool::scale);
}

TEST_F(EditorManagerTest, SetToolDoesNotAffectUndoRedoStacks) {
  ctx_->editor_manager->set_tool(genie::transform_tool::rotate);
  EXPECT_FALSE(ctx_->editor_manager->can_undo());
  EXPECT_FALSE(ctx_->editor_manager->can_redo());
}

// ── Debug view + grid overlay (transient, not undo-tracked) ─────────────────

TEST_F(EditorManagerTest, DebugViewDefaultsToNormal) {
  EXPECT_EQ(ctx_->editor_manager->current_debug_view(), genie::viewport_debug_view::normal);
}

TEST_F(EditorManagerTest, SetDebugViewChangesCurrentDebugView) {
  ctx_->editor_manager->set_debug_view(genie::viewport_debug_view::wireframe);
  EXPECT_EQ(ctx_->editor_manager->current_debug_view(), genie::viewport_debug_view::wireframe);
  ctx_->editor_manager->set_debug_view(genie::viewport_debug_view::normal_buffer);
  EXPECT_EQ(ctx_->editor_manager->current_debug_view(), genie::viewport_debug_view::normal_buffer);
}

TEST_F(EditorManagerTest, SetDebugViewDoesNotAffectUndoRedoStacks) {
  ctx_->editor_manager->set_debug_view(genie::viewport_debug_view::color_buffer);
  EXPECT_FALSE(ctx_->editor_manager->can_undo());
  EXPECT_FALSE(ctx_->editor_manager->can_redo());
}

TEST_F(EditorManagerTest, ShowPhysicsOverlayDefaultsToFalseAndToggles) {
  EXPECT_FALSE(ctx_->editor_manager->show_physics_overlay());
  ctx_->editor_manager->set_show_physics_overlay(true);
  EXPECT_TRUE(ctx_->editor_manager->show_physics_overlay());
  EXPECT_FALSE(ctx_->editor_manager->can_undo());
}

TEST_F(EditorManagerTest, ShowGridDefaultsToFalse) {
  EXPECT_FALSE(ctx_->editor_manager->show_grid());
}

TEST_F(EditorManagerTest, SetShowGridChangesShowGrid) {
  ctx_->editor_manager->set_show_grid(true);
  EXPECT_TRUE(ctx_->editor_manager->show_grid());
  ctx_->editor_manager->set_show_grid(false);
  EXPECT_FALSE(ctx_->editor_manager->show_grid());
}

TEST_F(EditorManagerTest, SetShowGridDoesNotAffectUndoRedoStacks) {
  ctx_->editor_manager->set_show_grid(true);
  EXPECT_FALSE(ctx_->editor_manager->can_undo());
  EXPECT_FALSE(ctx_->editor_manager->can_redo());
}

// ── Event delivery is enqueue-only ───────────────────────────────────────────

TEST_F(EditorManagerTest, SceneChangedEventIsEnqueuedNotDeliveredUntilAnExplicitDispatch) {
  bool fired = false;
  auto sub =
      ctx_->event_manager->subscribe("on_editor_scene_changed"_key, [&](const genie::event&) { fired = true; });

  auto cmd = std::make_unique<genie::create_object_command>("Demo"_key, "L"_key, std::nullopt, "obj"_key, "A");
  ctx_->editor_manager->execute(*ctx_, std::move(cmd));

  // execute() must only enqueue -- never dispatch() inline (see
  // editor_manager's class doc comment).
  EXPECT_FALSE(fired);

  ctx_->event_manager->dispatch({"on_editor_scene_changed"_key});
  EXPECT_TRUE(fired);

  ctx_->event_manager->unsubscribe(sub);
}

TEST_F(EditorManagerTest, SelectEventIsAlsoEnqueuedNotDeliveredSynchronously) {
  bool fired = false;
  auto sub =
      ctx_->event_manager->subscribe("on_editor_select_object"_key, [&](const genie::event&) { fired = true; });

  ctx_->editor_manager->select(genie::object_ref{"Demo"_key, bison::key_t{123u}});
  EXPECT_FALSE(fired);

  ctx_->event_manager->dispatch({"on_editor_select_object"_key});
  EXPECT_TRUE(fired);

  ctx_->event_manager->unsubscribe(sub);
}

// ── Command groups, revision, scene commands (22_mcp_server) ────────────────

TEST_F(EditorManagerTest, GroupIsOneUndoStepAndRedoRestoresAllMembers) {
  auto& em = *ctx_->editor_manager;
  ASSERT_TRUE(em.begin_group("AI: two objects"));
  EXPECT_TRUE(em.in_group());
  EXPECT_FALSE(em.begin_group("nested")) << "only one group may be open";
  auto a = std::make_unique<genie::create_object_command>("Demo"_key, "L"_key, std::nullopt, "a"_key, "A");
  auto b = std::make_unique<genie::create_object_command>("Demo"_key, "L"_key, std::nullopt, "b"_key, "B");
  auto id_a = a->created_id();
  auto* raw_a = a.get();
  auto* raw_b = b.get();
  em.execute(*ctx_, std::move(a));
  em.execute(*ctx_, std::move(b));
  // Commands run immediately, even while collected into the group.
  EXPECT_NE(genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, raw_a->created_id()}), nullptr);
  EXPECT_FALSE(em.can_undo()) << "nothing is on the stack until end_group()";
  em.end_group();
  (void)id_a;

  EXPECT_EQ(em.undo_depth(), 1u);
  EXPECT_EQ(em.undo_description(), "AI: two objects");
  ASSERT_TRUE(em.undo(*ctx_));
  EXPECT_EQ(genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, raw_a->created_id()}), nullptr);
  EXPECT_EQ(genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, raw_b->created_id()}), nullptr);
  ASSERT_TRUE(em.redo(*ctx_));
  EXPECT_NE(genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, raw_a->created_id()}), nullptr);
  EXPECT_NE(genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, raw_b->created_id()}), nullptr);
}

TEST_F(EditorManagerTest, AbortedGroupUndoesItsCommandsAndLeavesNoHistory) {
  auto& em = *ctx_->editor_manager;
  ASSERT_TRUE(em.begin_group("doomed"));
  auto cmd = std::make_unique<genie::create_object_command>("Demo"_key, "L"_key, std::nullopt, "a"_key, "A");
  auto* raw = cmd.get();
  em.execute(*ctx_, std::move(cmd));
  const auto id = raw->created_id();
  em.abort_group(*ctx_);
  EXPECT_FALSE(em.in_group());
  EXPECT_FALSE(em.can_undo());
  EXPECT_EQ(genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, id}), nullptr);
}

TEST_F(EditorManagerTest, EmptyGroupPushesNothingAndRevisionCountsEdits) {
  auto& em = *ctx_->editor_manager;
  const auto r0 = em.revision();
  ASSERT_TRUE(em.begin_group("empty"));
  em.end_group();
  EXPECT_FALSE(em.can_undo());
  EXPECT_EQ(em.revision(), r0);

  em.execute(*ctx_, std::make_unique<genie::create_object_command>("Demo"_key, "L"_key, std::nullopt, "a"_key, "A"));
  EXPECT_EQ(em.revision(), r0 + 1);
  em.undo(*ctx_);
  em.redo(*ctx_);
  EXPECT_EQ(em.revision(), r0 + 3);
}

TEST_F(EditorManagerTest, CreateSceneCommandRegistersAndUndoUnloads) {
  auto& em = *ctx_->editor_manager;
  em.execute(*ctx_, std::make_unique<genie::create_scene_command>("Fresh", std::vector<std::string>{"Back", "Front"}));
  auto sc = ctx_->scene_manager->find("Fresh"_key);
  ASSERT_NE(sc, nullptr);
  size_t layers = 0;
  sc->for_each_layer_ordered([&](bdg::bison::key_t, genie::layer&) { ++layers; });
  EXPECT_EQ(layers, 2u);
  em.undo(*ctx_);
  EXPECT_EQ(ctx_->scene_manager->find("Fresh"_key), nullptr);
  em.redo(*ctx_);
  EXPECT_NE(ctx_->scene_manager->find("Fresh"_key), nullptr);
}

TEST(EditorManagerGizmoTest, IconCategoriesAreVisibleUntilHidden) {
  auto em = genie::editor_manager::instantiate(nullptr, nullptr);
  EXPECT_TRUE(em->gizmo_category_visible("Lights"));
  em->set_gizmo_category_visible("Lights", false);
  EXPECT_FALSE(em->gizmo_category_visible("Lights"));
  EXPECT_TRUE(em->gizmo_category_visible("Audio"));
  em->set_gizmo_category_visible("Lights", true);
  EXPECT_TRUE(em->gizmo_category_visible("Lights"));
}

// ── Active and selected layer (spec/25_camera_parallax/PLAN.md step 6) ──────

namespace {

struct EditorLayerTest : public test::GenieSessionTest {
  void SetUp() override {
    test::GenieSessionTest::SetUp();
    auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    auto front = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    auto back = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    (*back)["order"_key] = int32_t{1};
    s->add_layer("Front"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(front)});
    s->add_layer("Back"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(back)});
    s->save("layers.bin", ctx_->resource_dir);
    ctx_->scene_manager->load("layers.bin", "Demo"_key);
  }

  genie::object_ref create_in(bison::key_t layer_key, const char* name) {
    auto cmd = std::make_unique<genie::create_object_command>(
        "Demo"_key, layer_key, std::nullopt, bison::key_t{name}, name);
    auto* raw = cmd.get();
    ctx_->editor_manager->execute(*ctx_, std::move(cmd));
    return genie::object_ref{"Demo"_key, raw->created_id()};
  }
};

} // namespace

TEST_F(EditorLayerTest, ActiveLayerFallsBackToFirstLayer) {
  auto active = ctx_->editor_manager->active_layer(*ctx_, "Demo"_key);
  ASSERT_TRUE(active.has_value());
  EXPECT_EQ(active->id, "Front"_key.id);
  EXPECT_FALSE(ctx_->editor_manager->active_layer(*ctx_, "Missing"_key).has_value());
}

TEST_F(EditorLayerTest, SelectingObjectActivatesItsLayer) {
  auto ref = create_in("Back"_key, "Tree");
  ctx_->editor_manager->select(ref);
  auto active = ctx_->editor_manager->active_layer(*ctx_, "Demo"_key);
  ASSERT_TRUE(active.has_value());
  EXPECT_EQ(active->id, "Back"_key.id);

  // The layer stays active once the selection is cleared.
  ctx_->editor_manager->clear_selection();
  active = ctx_->editor_manager->active_layer(*ctx_, "Demo"_key);
  ASSERT_TRUE(active.has_value());
  EXPECT_EQ(active->id, "Back"_key.id);
}

TEST_F(EditorLayerTest, SelectLayerClearsObjectAndAssetSelection) {
  auto ref = create_in("Front"_key, "Rock");
  ctx_->editor_manager->select(ref);
  ctx_->editor_manager->select_layer("Demo"_key, "Back"_key);

  EXPECT_FALSE(ctx_->editor_manager->current_selection().has_value());
  EXPECT_FALSE(ctx_->editor_manager->current_asset().has_value());
  auto selected = ctx_->editor_manager->selected_layer();
  ASSERT_TRUE(selected.has_value());
  EXPECT_EQ(selected->second.id, "Back"_key.id);
  EXPECT_EQ(ctx_->editor_manager->active_layer(*ctx_, "Demo"_key)->id, "Back"_key.id);

  // Selecting an object (or an asset) clears the layer selection again.
  ctx_->editor_manager->select(ref);
  EXPECT_FALSE(ctx_->editor_manager->selected_layer().has_value());
  ctx_->editor_manager->select_layer("Demo"_key, "Back"_key);
  ctx_->editor_manager->select_asset("FontAsset", "fonts/a.ttf");
  EXPECT_FALSE(ctx_->editor_manager->selected_layer().has_value());
}

TEST_F(EditorLayerTest, RemovedActiveLayerFallsBack) {
  ctx_->editor_manager->set_active_layer("Demo"_key, "Gone"_key);
  auto active = ctx_->editor_manager->active_layer(*ctx_, "Demo"_key);
  ASSERT_TRUE(active.has_value());
  EXPECT_EQ(active->id, "Front"_key.id);
}

TEST_F(EditorLayerTest, SetLayerFieldUndoRedo) {
  dynamic value;
  value["camera_distance"_key] = 3.0f;
  ctx_->editor_manager->execute(
      *ctx_, std::make_unique<genie::set_layer_field_command>("Demo"_key, "Back"_key, "camera_distance"_key, value));
  genie::layer* back = genie::resolve_layer(*ctx_, "Demo"_key, "Back"_key);
  ASSERT_NE(back, nullptr);
  EXPECT_FLOAT_EQ(back->camera_distance(), 3.0f);

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_FLOAT_EQ(back->camera_distance(), 1.0f);
  ASSERT_TRUE(ctx_->editor_manager->redo(*ctx_));
  EXPECT_FLOAT_EQ(back->camera_distance(), 3.0f);
}

TEST_F(EditorLayerTest, SetLayerOrderRefreshesLayerOrder) {
  dynamic value;
  value["order"_key] = int32_t{-1};
  ctx_->editor_manager->execute(
      *ctx_, std::make_unique<genie::set_layer_field_command>("Demo"_key, "Back"_key, "order"_key, value));
  auto sc = ctx_->scene_manager->find("Demo"_key);
  std::vector<uint32_t> order;
  sc->for_each_layer_ordered([&](bison::key_t key, genie::layer&) { order.push_back(key.id); });
  ASSERT_EQ(order.size(), 2u);
  EXPECT_EQ(order[0], "Back"_key.id);
  // First layer in order is now the fallback active layer.
  EXPECT_EQ(ctx_->editor_manager->active_layer(*ctx_, "Demo"_key)->id, "Back"_key.id);
}

TEST_F(EditorLayerTest, ActiveLayerFallbackPrefersReferencePlaneLayer) {
  // "Front" comes first in draw order but is a parallax layer: the fallback
  // picks the gameplay (distance 1) layer instead.
  genie::layer* front = genie::resolve_layer(*ctx_, "Demo"_key, "Front"_key);
  ASSERT_NE(front, nullptr);
  (*front)["camera_distance"_key] = 3.0f;
  EXPECT_EQ(ctx_->editor_manager->active_layer(*ctx_, "Demo"_key)->id, "Back"_key.id);
  (*front)["camera_distance"_key] = 1.0f;
  (*front)["screen_space"_key] = true;
  EXPECT_EQ(ctx_->editor_manager->active_layer(*ctx_, "Demo"_key)->id, "Back"_key.id);
}

// ── Layer lock (spec/09_editor/DESIGN.md section 3) ─────────────────────────

namespace {

void set_layer_bool(genie::context& ctx, bison::key_t field_name, bool value) {
  dynamic v;
  v[field_name] = value;
  ctx.editor_manager->execute(ctx, std::make_unique<genie::set_layer_field_command>("Demo"_key, "L"_key, field_name, v));
}

} // namespace

TEST_F(EditorManagerTest, ExecuteRefusesEveryEditToALockedLayer) {
  auto create = std::make_unique<genie::create_object_command>("Demo"_key, "L"_key, std::nullopt, "a"_key, "A");
  auto* raw = create.get();
  ASSERT_TRUE(ctx_->editor_manager->execute(*ctx_, std::move(create)));
  const genie::object_ref ref{"Demo"_key, raw->created_id()};
  set_layer_bool(*ctx_, "locked"_key, true);
  ASSERT_TRUE(genie::is_layer_locked(*ctx_, "Demo"_key, "L"_key));
  ASSERT_TRUE(genie::is_object_locked(*ctx_, ref));
  const auto revision = ctx_->editor_manager->revision();

  dynamic name;
  name["name"_key] = std::string{"Renamed"};
  EXPECT_FALSE(ctx_->editor_manager->execute(
      *ctx_, std::make_unique<genie::set_field_command>(ref, "name"_key, name)));
  EXPECT_FALSE(ctx_->editor_manager->execute(
      *ctx_, std::make_unique<genie::create_object_command>("Demo"_key, "L"_key, std::nullopt, "b"_key, "B")));
  EXPECT_FALSE(ctx_->editor_manager->execute(
      *ctx_, std::make_unique<genie::remove_object_command>(ref, "L"_key, std::nullopt, "a"_key)));
  EXPECT_FALSE(ctx_->editor_manager->execute(
      *ctx_, std::make_unique<genie::add_component_command>(ref, "PoseComponent"_key)));
  dynamic order;
  order["order"_key] = int32_t{3};
  EXPECT_FALSE(ctx_->editor_manager->execute(
      *ctx_, std::make_unique<genie::set_layer_field_command>("Demo"_key, "L"_key, "order"_key, order)));

  EXPECT_EQ(ctx_->editor_manager->revision(), revision) << "nothing ran";
  auto* obj = genie::resolve_object(*ctx_, ref);
  ASSERT_NE(obj, nullptr);
  EXPECT_EQ(obj->get_as<std::string>("name"_key), "A");
  EXPECT_EQ(obj->find_component("PoseComponent"_key), nullptr);
}

TEST_F(EditorManagerTest, LockAndVisibilityStayEditableOnALockedLayer) {
  set_layer_bool(*ctx_, "locked"_key, true);
  auto* lyr = genie::resolve_layer(*ctx_, "Demo"_key, "L"_key);
  ASSERT_NE(lyr, nullptr);

  set_layer_bool(*ctx_, "visible"_key, false);
  EXPECT_FALSE(lyr->visible());
  set_layer_bool(*ctx_, "locked"_key, false);
  EXPECT_FALSE(lyr->locked());
  EXPECT_TRUE(ctx_->editor_manager->execute(
      *ctx_, std::make_unique<genie::create_object_command>("Demo"_key, "L"_key, std::nullopt, "a"_key, "A")));

  // Undo walks back through the lock history like any edit.
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_)); // create
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_)); // unlock
  EXPECT_TRUE(lyr->locked());
}

TEST_F(EditorManagerTest, ReparentKeepsTheWorldTransformAndUndoRestoresThePose) {
  auto make = [&](const char* key, float x, float rotation) {
    auto cmd = std::make_unique<genie::create_object_command>(
        "Demo"_key, "L"_key, std::nullopt, bison::key_t{key}, key);
    auto* raw = cmd.get();
    ctx_->editor_manager->execute(*ctx_, std::move(cmd));
    genie::object_ref ref{"Demo"_key, raw->created_id()};
    ctx_->editor_manager->execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "PoseComponent"_key));
    auto* pose = static_cast<genie::pose_component*>(
        genie::resolve_object(*ctx_, ref)->find_component("PoseComponent"_key));
    pose->set_position(x, 0.0f);
    pose->set_rotation(rotation);
    return ref;
  };
  const auto a = make("a", 10.0f, 1.5707963f);
  const auto b = make("b", 30.0f, 0.0f);
  auto world = [&] { return genie::resolve_object(*ctx_, b)->world_transform(); };
  const auto before = world();

  ctx_->editor_manager->execute(*ctx_,
      std::make_unique<genie::reparent_object_command>(b, "L"_key, std::nullopt, "b"_key, "L"_key, a, "b2"_key));
  EXPECT_NEAR(world().tx, before.tx, 1e-3f);
  EXPECT_NEAR(world().ty, before.ty, 1e-3f);
  EXPECT_NEAR(world().m00, before.m00, 1e-4f);
  EXPECT_NEAR(world().m10, before.m10, 1e-4f);

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  auto* pose = genie::resolve_object(*ctx_, b)->find_component("PoseComponent"_key);
  EXPECT_FLOAT_EQ(pose->get_as<std::vector<float>>("position"_key, {})[0], 30.0f);
  EXPECT_FLOAT_EQ(pose->get_as<float>("rotation"_key, -1.0f), 0.0f);
}

TEST_F(EditorManagerTest, AClickRunsOnReleaseAndADragDropsIt) {
  auto& em = *ctx_->editor_manager;
  int runs = 0;
  em.run_on_click_release([&] { ++runs; });
  EXPECT_EQ(runs, 1); // button not held: at once

  em.update_pointer(true, false);
  em.run_on_click_release([&] { ++runs; });
  EXPECT_EQ(runs, 1);
  EXPECT_TRUE(em.update_pointer(false, false));
  EXPECT_EQ(runs, 2);

  em.update_pointer(true, false);
  em.run_on_click_release([&] { ++runs; });
  em.update_pointer(true, true);
  EXPECT_FALSE(em.update_pointer(false, false));
  EXPECT_EQ(runs, 2);
}

// ── Grid slicing and snapping (spec/21_editor_ux 4.2) ────────────────────────

TEST_F(EditorManagerTest, SliceRangesAreKeptPerAxisAndClamped) {
  auto& em = *ctx_->editor_manager;
  EXPECT_FALSE(em.slicing());
  EXPECT_EQ(em.current_slice_mode(), genie::slice_mode::fade);
  EXPECT_FALSE(em.snap_to_grid());

  em.set_slice_range(genie::tile_axis::row, {true, -3, 1000});
  EXPECT_TRUE(em.slicing());
  EXPECT_EQ(em.slice_range_of(genie::tile_axis::row), (genie::slice_range{true, 0, 512}));
  EXPECT_EQ(em.slice_range_of(genie::tile_axis::level), genie::slice_range{});
}
