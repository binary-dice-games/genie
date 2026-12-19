// MIT License © 2026 Binary Dice Games
// Undo history view: descriptive labels, history snapshot, jump, save
// points, collapse and edit merging (spec/29_undo_history).
#include <gtest/gtest.h>

#include "src/editor/editor_command.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/scene_path.hpp"
#include "src/events/event.hpp"
#include "src/events/event_manager.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace test = bdg::genie::test;

namespace {

// A "Demo" scene with two layers ("L", "M"), loaded through scene_manager.
struct UndoHistoryTest : public test::GenieSessionTest {
  void SetUp() override {
    test::GenieSessionTest::SetUp();
    auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    for (const char* name : {"L", "M"}) {
      register_key_name(hash(name), name);
      auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
      s->add_layer(bdg::bison::key_t{name}, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    }
    s->save("scene.bin", ctx_->resource_dir);
    ctx_->scene_manager->load("scene.bin", "Demo"_key);
  }

  genie::editor_manager& em() {
    return *ctx_->editor_manager;
  }

  /// Creates a top-level object @p name in layer "L"; returns its ref.
  genie::object_ref create(const std::string& name, std::optional<genie::object_ref> parent = std::nullopt) {
    auto cmd = std::make_unique<genie::create_object_command>(
        "Demo"_key, "L"_key, parent, bdg::bison::key_t{("k_" + name).c_str()}, name);
    auto* raw = cmd.get();
    em().execute(*ctx_, std::move(cmd));
    return genie::object_ref{"Demo"_key, raw->created_id()};
  }

  void rename(const genie::object_ref& ref, const std::string& name, uint64_t merge_id = 0) {
    dynamic v;
    v["name"_key] = name;
    em().execute(*ctx_, std::make_unique<genie::set_field_command>(ref, "name"_key, std::move(v)), merge_id);
  }

  std::string name_of(const genie::object_ref& ref) {
    auto* obj = genie::resolve_object(*ctx_, ref);
    return obj ? obj->get_as<std::string>("name"_key, std::string{}) : std::string{"<gone>"};
  }

  std::vector<std::string> labels() {
    std::vector<std::string> out;
    for (const auto& e : em().history(100).entries)
      out.push_back(e.label);
    return out;
  }
};

} // namespace

// ── Descriptive labels ───────────────────────────────────────────────────────

TEST_F(UndoHistoryTest, CreateObjectLabel) {
  auto parent = create("Enemy");
  EXPECT_EQ(em().undo_description(), "Create \"Enemy\"");
  create("Eye", parent);
  EXPECT_EQ(em().undo_description(), "Create \"Eye\" under \"Enemy\"");
}

TEST_F(UndoHistoryTest, DeleteUsesNameBeforeRemoval) {
  auto ref = create("Crate");
  auto loc = genie::locate_object(*ctx_, ref);
  ASSERT_TRUE(loc.has_value());
  em().execute(*ctx_, std::make_unique<genie::remove_object_command>(ref, loc->layer_key, loc->parent_object,
                                                                     loc->own_key));
  EXPECT_EQ(em().undo_description(), "Delete \"Crate\"");
}

TEST_F(UndoHistoryTest, ComponentAndFieldLabels) {
  auto ref = create("Lamp");
  em().execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "PoseComponent"_key));
  EXPECT_EQ(em().undo_description(), "Add Pose to \"Lamp\"");

  dynamic order;
  order["sort_order"_key] = int32_t{2};
  em().execute(*ctx_, std::make_unique<genie::set_field_command>(ref, "sort_order"_key, std::move(order),
                                                                 "PoseComponent"_key));
  EXPECT_EQ(em().undo_description(), "Set \"Lamp\" Pose.Sort Order = 2");

  em().execute(*ctx_, std::make_unique<genie::remove_component_command>(ref, "PoseComponent"_key));
  EXPECT_EQ(em().undo_description(), "Remove Pose from \"Lamp\"");
}

TEST_F(UndoHistoryTest, RenameAndVisibilityLabels) {
  auto ref = create("Lamp");
  rename(ref, "Torch");
  EXPECT_EQ(em().undo_description(), "Rename \"Lamp\" to \"Torch\"");
  dynamic hide;
  hide["visible"_key] = false;
  em().execute(*ctx_, std::make_unique<genie::set_field_command>(ref, "visible"_key, std::move(hide)));
  EXPECT_EQ(em().undo_description(), "Hide \"Torch\"");
}

TEST_F(UndoHistoryTest, GizmoMoveRotateScaleLabels) {
  auto ref = create("Player");
  em().execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "PoseComponent"_key));
  auto call = [&](const char* method, dynamic params) {
    em().execute(*ctx_, std::make_unique<genie::call_method_command>(ref, bdg::bison::key_t{method},
                                                                     std::move(params), bdg::bison::key_t{method},
                                                                     dynamic{}, "PoseComponent"_key));
  };
  dynamic pos;
  pos["x"_key] = 120.0f;
  pos["y"_key] = 48.0f;
  call("set_position", std::move(pos));
  EXPECT_EQ(em().undo_description(), "Move \"Player\" to (120, 48)");
  EXPECT_EQ(em().history(10).entries.back().kind, genie::history_kind::move);
  dynamic rot;
  rot["radians"_key] = 0.785398163f;
  call("set_rotation", std::move(rot));
  EXPECT_EQ(em().undo_description(), "Rotate \"Player\" to 45 deg");
  dynamic scl;
  scl["x"_key] = 2.0f;
  scl["y"_key] = 2.0f;
  call("set_scale", std::move(scl));
  EXPECT_EQ(em().undo_description(), "Scale \"Player\" to (2, 2)");
}

TEST_F(UndoHistoryTest, LayerFieldLabels) {
  dynamic dist;
  dist["camera_distance"_key] = 2.0f;
  em().execute(*ctx_, std::make_unique<genie::set_layer_field_command>("Demo"_key, "L"_key, "camera_distance"_key,
                                                                       std::move(dist)));
  EXPECT_EQ(em().undo_description(), "Set layer \"L\" Camera Distance = 2");
  dynamic lock;
  lock["locked"_key] = true;
  em().execute(*ctx_,
               std::make_unique<genie::set_layer_field_command>("Demo"_key, "L"_key, "locked"_key, std::move(lock)));
  EXPECT_EQ(em().undo_description(), "Lock layer \"L\"");
}

TEST_F(UndoHistoryTest, ReparentLabels) {
  auto head = create("Head");
  auto eye = create("Eye");
  auto loc = genie::locate_object(*ctx_, eye);
  ASSERT_TRUE(loc.has_value());
  em().execute(*ctx_, std::make_unique<genie::reparent_object_command>(eye, loc->layer_key, loc->parent_object,
                                                                       loc->own_key, "L"_key, head, "k_eye2"_key));
  EXPECT_EQ(em().undo_description(), "Move \"Eye\" under \"Head\"");
  loc = genie::locate_object(*ctx_, eye);
  ASSERT_TRUE(loc.has_value());
  em().execute(*ctx_, std::make_unique<genie::reparent_object_command>(eye, loc->layer_key, loc->parent_object,
                                                                       loc->own_key, "M"_key, std::nullopt,
                                                                       "k_eye3"_key));
  EXPECT_EQ(em().undo_description(), "Move \"Eye\" to layer \"M\"");
}

TEST_F(UndoHistoryTest, LabelStableAfterRename) {
  auto ref = create("Lamp");
  em().execute(*ctx_, std::make_unique<genie::add_component_command>(ref, "PoseComponent"_key));
  rename(ref, "Torch");
  EXPECT_EQ(labels()[1], "Add Pose to \"Lamp\"");
}

TEST_F(UndoHistoryTest, GroupKeepsLabelAndListsChildren) {
  ASSERT_TRUE(em().begin_group("AI: two objects"));
  create("A");
  create("B");
  em().end_group();
  auto h = em().history(10);
  ASSERT_EQ(h.entries.size(), 1u);
  EXPECT_EQ(h.entries[0].label, "AI: two objects");
  EXPECT_EQ(h.entries[0].kind, genie::history_kind::group);
  EXPECT_EQ(h.entries[0].child_count, 2u);
  EXPECT_EQ(h.entries[0].children, (std::vector<std::string>{"Create \"A\"", "Create \"B\""}));
}

// ── Snapshot and serial ──────────────────────────────────────────────────────

TEST_F(UndoHistoryTest, EmptyHistoryHasPositionZero) {
  auto h = em().history(10);
  EXPECT_TRUE(h.entries.empty());
  EXPECT_EQ(h.position, 0u);
  EXPECT_EQ(h.total, 0u);
}

TEST_F(UndoHistoryTest, OrderIsOldestFirstThenNextRedo) {
  create("A");
  create("B");
  create("C");
  ASSERT_TRUE(em().undo(*ctx_));
  ASSERT_TRUE(em().undo(*ctx_));
  auto h = em().history(10);
  EXPECT_EQ(h.position, 1u);
  EXPECT_EQ(h.total, 3u);
  EXPECT_EQ(labels(), (std::vector<std::string>{"Create \"A\"", "Create \"B\"", "Create \"C\""}));
}

TEST_F(UndoHistoryTest, LimitKeepsEntriesAroundPosition) {
  for (int i = 0; i < 10; ++i)
    create("O" + std::to_string(i));
  auto h = em().history(4);
  EXPECT_EQ(h.entries.size(), 4u);
  EXPECT_EQ(h.first_index, 6u);
  EXPECT_EQ(h.entries.back().label, "Create \"O9\"");
}

TEST_F(UndoHistoryTest, SerialBumpsOnEveryStackChange) {
  uint64_t s = em().history_serial();
  auto ref = create("A");
  EXPECT_GT(em().history_serial(), s);
  s = em().history_serial();
  em().undo(*ctx_);
  EXPECT_GT(em().history_serial(), s);
  s = em().history_serial();
  em().redo(*ctx_);
  EXPECT_GT(em().history_serial(), s);
  s = em().history_serial();
  em().mark_saved("Demo"_key, "scenes/a.scene");
  EXPECT_GT(em().history_serial(), s);
  s = em().history_serial();
  em().clear_history();
  EXPECT_GT(em().history_serial(), s);
  (void)ref;
}

TEST_F(UndoHistoryTest, ChannelSentOnStackChange) {
  int fired = 0;
  auto sub = ctx_->event_manager->subscribe(genie::editor_manager::kHistoryChannel,
                                            [&](const genie::event&) { ++fired; });
  create("A");
  em().mark_saved("Demo"_key, "scenes/a.scene");
  ctx_->event_manager->dispatch({genie::editor_manager::kHistoryChannel});
  ctx_->event_manager->unsubscribe(sub);
  EXPECT_EQ(fired, 2);
}

// ── Jump ─────────────────────────────────────────────────────────────────────

TEST_F(UndoHistoryTest, JumpBackForwardAndToInitialState) {
  auto ref = create("A");
  rename(ref, "B");
  rename(ref, "C");
  ASSERT_TRUE(em().jump_to(*ctx_, 2, em().history_serial()));
  EXPECT_EQ(name_of(ref), "B");
  EXPECT_EQ(em().undo_depth(), 2u);
  ASSERT_TRUE(em().jump_to(*ctx_, 0, em().history_serial()));
  EXPECT_EQ(name_of(ref), "<gone>");
  ASSERT_TRUE(em().jump_to(*ctx_, 3, em().history_serial()));
  EXPECT_EQ(name_of(ref), "C");
}

TEST_F(UndoHistoryTest, JumpRefusals) {
  auto ref = create("A");
  rename(ref, "B");
  const uint64_t serial = em().history_serial();
  EXPECT_FALSE(em().jump_to(*ctx_, 2, serial)); // already current
  EXPECT_FALSE(em().jump_to(*ctx_, 3, serial)); // out of range
  rename(ref, "C");
  EXPECT_FALSE(em().jump_to(*ctx_, 0, serial)); // stale serial
  ASSERT_TRUE(em().begin_group("g"));
  EXPECT_FALSE(em().jump_to(*ctx_, 0, em().history_serial()));
  em().end_group();
  EXPECT_EQ(name_of(ref), "C");
}

TEST_F(UndoHistoryTest, JumpSendsOneSceneEventAndCountsRevisions) {
  auto ref = create("A");
  rename(ref, "B");
  rename(ref, "C");
  int fired = 0;
  ctx_->event_manager->dispatch();
  auto sub = ctx_->event_manager->subscribe("on_editor_scene_changed"_key, [&](const genie::event&) { ++fired; });
  const uint64_t rev = em().revision();
  ASSERT_TRUE(em().jump_to(*ctx_, 0, em().history_serial()));
  ctx_->event_manager->dispatch({"on_editor_scene_changed"_key});
  ctx_->event_manager->unsubscribe(sub);
  EXPECT_EQ(fired, 1);
  EXPECT_EQ(em().revision(), rev + 3);
}

TEST_F(UndoHistoryTest, NewActionAfterJumpClearsRedo) {
  auto ref = create("A");
  rename(ref, "B");
  rename(ref, "C");
  ASSERT_TRUE(em().jump_to(*ctx_, 1, em().history_serial()));
  rename(ref, "D");
  EXPECT_EQ(em().redo_depth(), 0u);
  EXPECT_EQ(labels().back(), "Rename \"A\" to \"D\"");
}

// ── Save points ──────────────────────────────────────────────────────────────

TEST_F(UndoHistoryTest, SaveRecordsPointAtPosition) {
  create("A");
  em().mark_saved("Demo"_key, "scenes/a.scene");
  auto h = em().history(10);
  ASSERT_EQ(h.save_points.size(), 1u);
  EXPECT_EQ(h.save_points[0].position, 1u);
  EXPECT_EQ(h.save_points[0].path, "scenes/a.scene");
  EXPECT_FALSE(h.save_points[0].opened);
}

TEST_F(UndoHistoryTest, SameFileSamePositionUpdatesInsteadOfAdding) {
  create("A");
  em().mark_saved("Demo"_key, "scenes/a.scene");
  em().mark_saved("Demo"_key, "scenes/a.scene");
  EXPECT_EQ(em().history(10).save_points.size(), 1u);
  em().mark_saved("Demo"_key, "scenes/b.scene"); // Save As
  EXPECT_EQ(em().history(10).save_points.size(), 2u);
}

TEST_F(UndoHistoryTest, NewActionAfterUndoDropsUnreachablePoints) {
  auto ref = create("A");
  em().mark_saved("Demo"_key, "scenes/a.scene"); // position 1
  rename(ref, "B");
  em().mark_saved("Demo"_key, "scenes/b.scene"); // position 2
  em().undo(*ctx_);
  rename(ref, "C"); // drops the redo entry and the point at 2
  auto h = em().history(10);
  ASSERT_EQ(h.save_points.size(), 1u);
  EXPECT_EQ(h.save_points[0].path, "scenes/a.scene");
}

TEST_F(UndoHistoryTest, JumpToSavePointRestoresSavedState) {
  auto ref = create("A");
  rename(ref, "Saved");
  em().mark_saved("Demo"_key, "scenes/a.scene");
  rename(ref, "Later");
  const auto point = em().history(10).save_points.at(0);
  ASSERT_TRUE(em().jump_to(*ctx_, point.position, em().history_serial()));
  EXPECT_EQ(name_of(ref), "Saved");
}

TEST_F(UndoHistoryTest, IsSavedTracksPosition) {
  auto ref = create("A");
  EXPECT_FALSE(em().is_saved("Demo"_key, "scenes/a.scene"));
  em().mark_saved("Demo"_key, "scenes/a.scene");
  EXPECT_TRUE(em().is_saved("Demo"_key, "scenes/a.scene"));
  rename(ref, "B");
  EXPECT_FALSE(em().is_saved("Demo"_key, "scenes/a.scene"));
  em().undo(*ctx_);
  EXPECT_TRUE(em().is_saved("Demo"_key, "scenes/a.scene"));
}

TEST_F(UndoHistoryTest, ClearHistoryDropsPoints) {
  create("A");
  em().mark_saved("Demo"_key, "scenes/a.scene");
  em().clear_history();
  EXPECT_TRUE(em().history(10).save_points.empty());
}

// ── Collapse ─────────────────────────────────────────────────────────────────

TEST_F(UndoHistoryTest, CollapseDiscardsOlderEntriesKeepsChosen) {
  auto ref = create("A");
  rename(ref, "B");
  rename(ref, "C");
  rename(ref, "D");
  const uint64_t rev = em().revision();
  EXPECT_EQ(em().collapse_before(2, em().history_serial()), 2u);
  EXPECT_EQ(labels(), (std::vector<std::string>{"Rename \"B\" to \"C\"", "Rename \"C\" to \"D\""}));
  EXPECT_EQ(em().undo_depth(), 2u);
  EXPECT_EQ(em().revision(), rev);
  EXPECT_EQ(name_of(ref), "D");
  em().undo(*ctx_);
  em().undo(*ctx_);
  EXPECT_FALSE(em().undo(*ctx_));
  EXPECT_EQ(name_of(ref), "B");
}

TEST_F(UndoHistoryTest, CollapseShiftsAndDropsSavePoints) {
  auto ref = create("A");
  em().mark_saved("Demo"_key, "scenes/old.scene"); // position 1: dropped
  rename(ref, "B");
  em().mark_saved("Demo"_key, "scenes/base.scene"); // position 2: new base
  rename(ref, "C");
  em().mark_saved("Demo"_key, "scenes/top.scene"); // position 3
  ASSERT_EQ(em().collapse_before(2, em().history_serial()), 2u);
  auto points = em().history(10).save_points;
  ASSERT_EQ(points.size(), 2u);
  EXPECT_EQ(points[0].path, "scenes/base.scene");
  EXPECT_EQ(points[0].position, 0u);
  EXPECT_EQ(points[1].path, "scenes/top.scene");
  EXPECT_EQ(points[1].position, 1u);
}

TEST_F(UndoHistoryTest, CollapseRefusals) {
  auto ref = create("A");
  rename(ref, "B");
  rename(ref, "C");
  em().undo(*ctx_);
  const uint64_t serial = em().history_serial();
  EXPECT_EQ(em().collapse_before(0, serial), 0u);
  EXPECT_EQ(em().collapse_before(3, serial), 0u); // redo entry
  EXPECT_EQ(em().collapse_before(1, serial - 1), 0u);
  ASSERT_TRUE(em().begin_group("g"));
  EXPECT_EQ(em().collapse_before(1, em().history_serial()), 0u);
  em().end_group();
  EXPECT_EQ(em().history(10).total, 3u);
}

// ── Merging ──────────────────────────────────────────────────────────────────

TEST_F(UndoHistoryTest, SameFieldSameIdMerges) {
  auto ref = create("A");
  rename(ref, "Ab", 7);
  rename(ref, "Abc", 7);
  rename(ref, "Abcd", 7);
  EXPECT_EQ(em().undo_depth(), 2u);
  EXPECT_EQ(em().undo_description(), "Rename \"A\" to \"Abcd\"");
  em().undo(*ctx_);
  EXPECT_EQ(name_of(ref), "A");
  em().redo(*ctx_);
  EXPECT_EQ(name_of(ref), "Abcd");
}

TEST_F(UndoHistoryTest, MergeNeedsSameNonZeroId) {
  auto ref = create("A");
  rename(ref, "B");
  rename(ref, "C");
  EXPECT_EQ(em().undo_depth(), 3u);
  rename(ref, "D", 1);
  rename(ref, "E", 2);
  EXPECT_EQ(em().undo_depth(), 5u);
}

TEST_F(UndoHistoryTest, MergeNeedsSameTargetAndField) {
  auto a = create("A");
  auto b = create("B");
  rename(a, "A2", 5);
  rename(b, "B2", 5);
  EXPECT_EQ(em().undo_depth(), 4u);
}

TEST_F(UndoHistoryTest, UndoOrSaveBreaksMerging) {
  auto ref = create("A");
  rename(ref, "B", 9);
  em().undo(*ctx_);
  em().redo(*ctx_);
  rename(ref, "C", 9);
  EXPECT_EQ(em().undo_depth(), 3u);
  em().mark_saved("Demo"_key, "scenes/a.scene");
  rename(ref, "D", 9);
  EXPECT_EQ(em().undo_depth(), 4u);
  EXPECT_EQ(em().history(10).save_points.at(0).position, 3u);
}

TEST_F(UndoHistoryTest, NoMergeInsideGroup) {
  auto ref = create("A");
  ASSERT_TRUE(em().begin_group("g"));
  rename(ref, "B", 3);
  rename(ref, "C", 3);
  em().end_group();
  EXPECT_EQ(em().history(10).entries.back().child_count, 2u);
}
