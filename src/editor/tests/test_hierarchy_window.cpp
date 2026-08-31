// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/editor/editor_manager.hpp"
#include "src/editor/hierarchy_window.hpp"
#include "src/editor/scene_path.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/tests/genie_standalone_test_fixture.hpp"

#include "src/rmi/rmi.hpp"

#include <ui/ui_element.hpp>

#include <memory>
#include <optional>
#include <string>

using namespace bdg::bison;
using namespace bdg::bison::rmi;

namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace bison = bdg::bison;
namespace test = bdg::genie::test;

namespace {

// A "Demo" scene (one empty layer "L") loaded and a HierarchyWindow
// instantiated and pointed at it -- exercises the exact same
// instantiate()/init()/on_event() path production code goes through,
// entirely in-process through genie::standalone (MIGRATION_PLAN.md step 9;
// this used to go through a real bison::rmi::client/proxy pair over an
// in-process transport against genie::server, per wish's own
// test_file_dialog.cpp pattern -- genie only ever runs standalone).
class HierarchyWindowTest : public test::GenieStandaloneTest {
  using proxy_t = bison::rmi::proxy::dynamic;

 protected:
  void SetUp() override {
    test::GenieStandaloneTest::SetUp();

    auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    s->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    s->save("scene.bin", ctx_->resource_dir);
    ctx_->scene_manager->load("scene.bin", "Demo"_key);

    proxy_.emplace(sa_->instantiate("genie"_key, "HierarchyWindow"_key).get());
    ASSERT_TRUE(proxy_->valid());
    root_ = test::find_form_root(ctx_->ui_objects);
    ASSERT_FALSE(root_.empty());

    dynamic params;
    params["scene"_key] = std::string{"Demo"};
    proxy_->set(std::move(params)).get();
  }

  void TearDown() override {
    proxy_.reset();
    test::GenieStandaloneTest::TearDown();
  }

  bison::key_t widget_id(const std::string& path) const {
    auto it = ctx_->ui_objects.find(root_ + "." + path);
    if (it == ctx_->ui_objects.end() || !it->second)
      return bison::key_t{};
    return (*it->second)["__wish_id"_key].as<bison::key_t>();
  }

  size_t table_row_count() const {
    auto it = ctx_->ui_objects.find(root_ + ".vbox.tree_table");
    if (it == ctx_->ui_objects.end())
      return 0;
    auto* cf = it->second->findField("children"_key);
    if (!cf || !cf->is<dynamic_ptr>())
      return 0;
    return cf->as<dynamic_ptr>()->size();
  }

  // Text of the Label at row row_idx (this window's Table is single-column,
  // one Label per row) -- mirrors test_file_dialog.cpp's cell_text() helper.
  std::string row_label(size_t row_idx) const {
    auto it = ctx_->ui_objects.find(root_ + ".vbox.tree_table");
    if (it == ctx_->ui_objects.end())
      return {};
    auto* children_f = it->second->findField("children"_key);
    if (!children_f || !children_f->is<dynamic_ptr>())
      return {};
    auto& row_field = children_f->as<dynamic_ptr>()->at(row_idx);
    if (!row_field.is<dynamic_ptr>())
      return {};
    auto& row = *row_field.as<dynamic_ptr>();

    auto* row_children_f = row.findField("children"_key);
    if (!row_children_f || !row_children_f->is<dynamic_ptr>())
      return {};
    auto& label_field = row_children_f->as<dynamic_ptr>()->at(size_t{0});
    if (!label_field.is<dynamic_ptr>())
      return {};
    auto& label = *label_field.as<dynamic_ptr>();

    auto* text_f = label.findField("text"_key);
    if (!text_f || !text_f->is<std::string>())
      return {};
    return text_f->as<std::string>();
  }

  void fire(const std::string& widget_path, bison::key_t event_name, dynamic payload = dynamic{}) {
    auto id = widget_id(widget_path);
    auto h = ctx_->top_level_handlers.find(root_);
    ASSERT_NE(h, ctx_->top_level_handlers.end());
    h->second->on_event(id, event_name, std::move(payload));
  }

  // "Create" is a MenuButton (see hierarchy_window.hpp's "Create-by-class
  // picker" section): the create action fires as a "clicked" event on a
  // specific MenuItem child, not on btn_create's own id. Only "Object"
  // (category "General") is registered as an Object descendant in this
  // test binary, so it's always the sole entry, at "cat0.item0".
  void click_create() {
    fire("vbox.toolbar.btn_create.cat0.item0", "clicked"_key);
  }

  void select_row(int32_t idx) {
    dynamic payload;
    payload["index"_key] = idx;
    auto h = ctx_->top_level_handlers.find(root_);
    ASSERT_NE(h, ctx_->top_level_handlers.end());
    h->second->on_event(widget_id("vbox.tree_table"), "row_selected"_key, std::move(payload));
  }

  void activate_row(int32_t idx) {
    dynamic payload;
    payload["index"_key] = idx;
    auto h = ctx_->top_level_handlers.find(root_);
    ASSERT_NE(h, ctx_->top_level_handlers.end());
    h->second->on_event(widget_id("vbox.tree_table"), "row_activated"_key, std::move(payload));
  }

  // Clears the current selection so the next "Create" click adds a
  // top-level sibling instead of nesting under whatever "Create" (which
  // always selects what it just made) left selected. Goes straight through
  // editor_manager rather than the UI -- there's no "clear selection" button
  // to click, and this is just test setup, not the behavior under test.
  void deselect() {
    ctx_->editor_manager->clear_selection();
  }

  void select_row_with_mods(int32_t idx, bool ctrl, bool shift) {
    dynamic payload;
    payload["index"_key] = idx;
    payload["ctrl"_key] = ctrl;
    payload["shift"_key] = shift;
    auto h = ctx_->top_level_handlers.find(root_);
    ASSERT_NE(h, ctx_->top_level_handlers.end());
    h->second->on_event(widget_id("vbox.tree_table"), "row_selected"_key, std::move(payload));
  }

  // Hand-constructs the wish-level "dropped" event contract (see wish's
  // docs/ui-elements.md "Drag and drop" section) directly on a row's own
  // widget id -- a live ImGui drag gesture isn't needed to prove this
  // window's own handler logic, the same precedent test_inspector_window.cpp
  // already established for iteration 4's asset-drop handling.
  void drop_onto_row(int32_t target_row_idx, bison::key_t dragged_object_id) {
    dynamic payload;
    payload["type"_key] = std::string{"HierarchyObject"};
    payload["payload"_key] = std::to_string(dragged_object_id.id);
    auto h = ctx_->top_level_handlers.find(root_);
    ASSERT_NE(h, ctx_->top_level_handlers.end());
    h->second->on_event(
        widget_id("vbox.tree_table.rows." + std::to_string(target_row_idx)), "dropped"_key, std::move(payload));
  }

  std::optional<proxy_t> proxy_;
  std::string root_;
};

// A throwaway Object subclass, registered only so tests can exercise the
// create menu's category grouping and "create by class" flow (see
// object.hpp's "Subclassing for scripting/extension" doc comment) against
// a real registered class beyond the shipped base "Object". Category
// "ZZZ Test" deliberately sorts after "General" (Object's own category)
// alphabetically, so it never displaces "Object" from being cat0/item0 --
// protecting click_create()'s hardcoded path for every other test in this
// file, regardless of gtest execution order within this binary's process
// (dynamic::addClass() registration is process-global, not per-test).
// Safe to call more than once (dynamic::addClass() returns false, not
// throwing, on a duplicate registration -- see register_asset()'s own doc
// comment).
class test_npc_object : public genie::object {
 public:
  explicit test_npc_object(dynamic&& base) : object(std::move(base)) {}
};

void register_test_npc_object() {
  auto proto = dynamic_ptr{"TestNpcObject"_key, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Test NPC"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("ZZZ Test"));
  dynamic::addClass(
      "genie"_key, std::move(proto), "Object"_key, dynamic::make_factory<test_npc_object>("genie"_key, "TestNpcObject"_key));
}

} // namespace

// Registers the extra Object subclass *before* HierarchyWindowTest::SetUp()
// builds the window, so populate_create_choices() (called once from
// on_init()) picks it up -- avoids destroying and re-instantiating a
// second HierarchyWindow mid-test, which would leave two "__form_..." roots
// in ctx_->ui_objects and make find_form_root() ambiguous.
class HierarchyWindowWithSubclassTest : public HierarchyWindowTest {
 protected:
  void SetUp() override {
    register_test_npc_object();
    HierarchyWindowTest::SetUp();
  }
};

// ── Tree construction ────────────────────────────────────────────────────────

TEST_F(HierarchyWindowTest, InstantiationBuildsExpectedWindowTree) {
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.toolbar.btn_create"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.toolbar.btn_remove"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.tree_table"));
}

TEST_F(HierarchyWindowTest, SettingSceneShowsTheLayerRow) {
  EXPECT_EQ(table_row_count(), 1u);
}

// A dynamically stamped row must be a real wish::ui_table_row / ui_label,
// not a type-sliced plain ui_element carrying only the CLASS field: wish's
// render_table()/render_label() static_cast the node to that subclass and
// read members off it, an out-of-bounds read on a plain ui_element.
TEST_F(HierarchyWindowTest, StampedRowsAreTheirRealConcreteTypes) {
  auto row_it = ctx_->ui_objects.find(root_ + ".vbox.tree_table.rows.0");
  ASSERT_NE(row_it, ctx_->ui_objects.end());
  ASSERT_TRUE(row_it->second);
  EXPECT_NE(dynamic_cast<wish::ui_table_row*>(row_it->second.get()), nullptr);

  auto label_it = ctx_->ui_objects.find(root_ + ".vbox.tree_table.rows.0.label");
  ASSERT_NE(label_it, ctx_->ui_objects.end());
  ASSERT_TRUE(label_it->second);
  EXPECT_NE(dynamic_cast<wish::ui_label*>(label_it->second.get()), nullptr);
}

// ── Create ────────────────────────────────────────────────────────────────────

TEST_F(HierarchyWindowTest, CreateWithNoSelectionAddsATopLevelObjectUnderTheFirstLayer) {
  click_create();
  EXPECT_EQ(table_row_count(), 2u);
}

TEST_F(HierarchyWindowTest, CreateUnderASelectedObjectNestsTheNewObject) {
  click_create();
  ASSERT_EQ(table_row_count(), 2u);

  select_row(1);
  click_create();
  ASSERT_EQ(table_row_count(), 3u);

  // Row 2 (the nested child) is indented deeper than row 1 (its parent) --
  // "New Object" starts later in the string once more indent is prepended.
  EXPECT_GT(row_label(2).find("New Object"), row_label(1).find("New Object"));
}

// ── Remove ────────────────────────────────────────────────────────────────────

TEST_F(HierarchyWindowTest, RemoveDeletesTheSelectedObjectAndItsSubtree) {
  click_create();
  select_row(1);
  click_create(); // nested child
  ASSERT_EQ(table_row_count(), 3u);

  select_row(1); // re-select the top-level object (owns the nested child)
  fire("vbox.toolbar.btn_remove", "clicked"_key);
  EXPECT_EQ(table_row_count(), 1u); // back to just the layer row
}

TEST_F(HierarchyWindowTest, RemoveWithNoSelectionIsANoOp) {
  fire("vbox.toolbar.btn_remove", "clicked"_key);
  EXPECT_EQ(table_row_count(), 1u);
}

// ── Expand/collapse via double-click ─────────────────────────────────────────

TEST_F(HierarchyWindowTest, DoubleClickCollapsesAndExpandsANonLeafRow) {
  click_create();
  select_row(1);
  click_create();
  ASSERT_EQ(table_row_count(), 3u);

  activate_row(1); // collapse the parent object -- hides its child row
  EXPECT_EQ(table_row_count(), 2u);

  activate_row(1); // expand again
  EXPECT_EQ(table_row_count(), 3u);
}

TEST_F(HierarchyWindowTest, DoubleClickOnALeafRowIsANoOp) {
  click_create();
  ASSERT_EQ(table_row_count(), 2u);
  activate_row(1); // the created object has no children -- nothing to toggle
  EXPECT_EQ(table_row_count(), 2u);
}

// ── Undo/redo integration (through editor_manager, driven by the UI) ────────

TEST_F(HierarchyWindowTest, CreateGoesThroughEditorManagersUndoStack) {
  EXPECT_FALSE(ctx_->editor_manager->can_undo());
  click_create();
  EXPECT_TRUE(ctx_->editor_manager->can_undo());
}

TEST_F(HierarchyWindowTest, UndoingACreateAndThenPumpingDispatchRefreshesTheRowList) {
  click_create();
  ASSERT_EQ(table_row_count(), 2u);

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  // undo() only enqueues "on_editor_scene_changed" (editor_manager never
  // dispatches synchronously) -- this window's row list only refreshes once
  // its own on_event() next runs and drains it (a documented limitation:
  // nothing else currently triggers a dispatch() -- see hierarchy_window's
  // class doc comment). An out-of-range row_selected is a clean way to
  // reach the end of on_event() with no side effect of its own.
  dynamic payload;
  payload["index"_key] = int32_t{-1};
  fire("vbox.tree_table", "row_selected"_key, std::move(payload));
  EXPECT_EQ(table_row_count(), 1u);
}

// ── External (non-widget-triggered) selection changes ───────────────────────

// Mirrors the Viewport's click-to-select path (genie_ui_renderer.cpp's
// try_select_object_at()): a selection change made directly through
// editor_manager, not via any Hierarchy window widget event, so nothing
// calls hierarchy_window::on_event()'s own dispatch(). Without
// genie::standalone::pump_editor_events() (called from app/main.cpp's idle
// loop in production), this change would sit undelivered until the user
// separately interacted with the Hierarchy window.
TEST_F(HierarchyWindowTest, ExternalSelectionChangeIsSyncedByPumpEditorEvents) {
  click_create(); // row 1, selected via its own on_event()-driven dispatch
  ASSERT_EQ(table_row_count(), 2u);

  auto it = ctx_->ui_objects.find(root_ + ".vbox.tree_table.rows.1");
  ASSERT_NE(it, ctx_->ui_objects.end());
  EXPECT_TRUE((*it->second)["selected"_key].as<bool>());

  // Clear the selection directly through editor_manager -- enqueues
  // "on_editor_select_object" but dispatches nothing.
  ctx_->editor_manager->clear_selection();
  it = ctx_->ui_objects.find(root_ + ".vbox.tree_table.rows.1");
  ASSERT_NE(it, ctx_->ui_objects.end());
  EXPECT_TRUE((*it->second)["selected"_key].as<bool>()); // stale -- not yet delivered

  sa_->pump_editor_events();
  it = ctx_->ui_objects.find(root_ + ".vbox.tree_table.rows.1");
  ASSERT_NE(it, ctx_->ui_objects.end());
  EXPECT_FALSE((*it->second)["selected"_key].as<bool>()); // now synced
}

// ── Multi-selection ───────────────────────────────────────────────────────────

TEST_F(HierarchyWindowTest, PlainClickReplacesTheWholeSelectionWithOneRow) {
  click_create();
  deselect(); // "Create" leaves what it just made selected; start clean
  click_create();
  deselect();
  ASSERT_EQ(table_row_count(), 3u); // layer + two top-level siblings

  select_row_with_mods(1, /*ctrl=*/true, /*shift=*/false);
  select_row_with_mods(2, /*ctrl=*/true, /*shift=*/false);
  ASSERT_EQ(ctx_->editor_manager->selected_objects().size(), 2u);

  select_row_with_mods(1, /*ctrl=*/false, /*shift=*/false);
  EXPECT_EQ(ctx_->editor_manager->selected_objects().size(), 1u);
}

TEST_F(HierarchyWindowTest, CtrlClickTogglesARowIntoAndOutOfTheSelection) {
  click_create();
  deselect();
  click_create();
  deselect();
  ASSERT_EQ(table_row_count(), 3u);

  select_row_with_mods(1, /*ctrl=*/false, /*shift=*/false);
  select_row_with_mods(2, /*ctrl=*/true, /*shift=*/false);
  EXPECT_EQ(ctx_->editor_manager->selected_objects().size(), 2u);

  // Ctrl-clicking row 2 again removes it, leaving only row 1.
  select_row_with_mods(2, /*ctrl=*/true, /*shift=*/false);
  auto selected = ctx_->editor_manager->selected_objects();
  ASSERT_EQ(selected.size(), 1u);
}

TEST_F(HierarchyWindowTest, ShiftClickRangeSelectsFromTheAnchorRow) {
  click_create();
  deselect();
  click_create();
  deselect();
  ASSERT_EQ(table_row_count(), 3u); // layer row (0) + two top-level objects (1, 2)

  select_row_with_mods(1, /*ctrl=*/false, /*shift=*/false); // anchor = row 1
  select_row_with_mods(2, /*ctrl=*/false, /*shift=*/true); // range-select 1..2
  EXPECT_EQ(ctx_->editor_manager->selected_objects().size(), 2u);
}

// ── Reparenting via drag-and-drop ────────────────────────────────────────────

TEST_F(HierarchyWindowTest, DroppingARowOntoAnotherObjectRowNestsItUnderTarget) {
  click_create(); // A (top-level)
  auto a_id = ctx_->editor_manager->current_selection()->object_id;
  deselect(); // so the next create is also top-level, not nested under A
  click_create(); // B (top-level)
  auto b_id = ctx_->editor_manager->current_selection()->object_id;
  ASSERT_EQ(table_row_count(), 3u);

  // A and B are both top-level siblings of the same layer, so their row
  // order (rows 1 and 2) isn't guaranteed to match creation order -- find
  // out which row is actually A by selecting row 1 and checking what got
  // selected, rather than assuming.
  select_row(1);
  bool row1_is_a = ctx_->editor_manager->current_selection()->object_id.id == a_id.id;
  int32_t a_row = row1_is_a ? 1 : 2;

  // Drag B onto A: B should become a child of A.
  drop_onto_row(a_row, b_id);

  ASSERT_EQ(table_row_count(), 3u); // still 3 rows -- moved, not removed

  auto* b_obj = genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, b_id});
  ASSERT_NE(b_obj, nullptr);
  auto parent_ud = std::dynamic_pointer_cast<genie::object_parent>(b_obj->getUserdata());
  ASSERT_NE(parent_ud, nullptr);
  auto* a_obj = genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, a_id});
  EXPECT_EQ(parent_ud->parent, a_obj);

  // A is now the layer's only top-level object, so B (its only child) is
  // deterministically at row 2, indented deeper than A at row 1 -- the same
  // "nested child" indent signal CreateUnderASelectedObjectNestsTheNewObject
  // checks (both objects are named "New Object" by "Create", so indent
  // depth, not label text, is what actually proves nesting).
  EXPECT_GT(row_label(2).find("New Object"), row_label(1).find("New Object"));
}

TEST_F(HierarchyWindowTest, DroppingANestedRowOntoTheLayerRowMovesItToTopLevel) {
  click_create(); // row 1: "Parent" (top-level)
  select_row(1);
  click_create(); // row 2: nested under Parent
  auto child_id = ctx_->editor_manager->current_selection()->object_id;
  ASSERT_EQ(table_row_count(), 3u);

  drop_onto_row(0, child_id); // drop the nested child onto the layer row

  auto* child_obj = genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, child_id});
  ASSERT_NE(child_obj, nullptr);
  auto parent_ud = std::dynamic_pointer_cast<genie::object_parent>(child_obj->getUserdata());
  ASSERT_NE(parent_ud, nullptr);
  EXPECT_EQ(parent_ud->parent, nullptr); // top-level of the layer now
}

TEST_F(HierarchyWindowTest, DroppingARowOntoItselfIsANoOp) {
  click_create();
  auto a_id = ctx_->editor_manager->current_selection()->object_id;
  ASSERT_EQ(table_row_count(), 2u);

  bool could_undo_before = ctx_->editor_manager->can_undo();
  drop_onto_row(1, a_id);

  // A self-drop must be rejected before ever constructing a command --
  // no new undo entry, no row-count change.
  EXPECT_EQ(ctx_->editor_manager->can_undo(), could_undo_before);
  EXPECT_EQ(table_row_count(), 2u);
}

TEST_F(HierarchyWindowTest, DroppingARowOntoItsOwnDescendantIsANoOp) {
  click_create(); // row 1: "Parent"
  auto parent_id = ctx_->editor_manager->current_selection()->object_id;
  select_row(1);
  click_create(); // row 2: nested "Child"
  auto child_id = ctx_->editor_manager->current_selection()->object_id;
  ASSERT_EQ(table_row_count(), 3u);

  // Attempt to drop Parent (row 1) onto its own Child (row 2) -- must be
  // rejected; Parent must keep its original (no) parent.
  drop_onto_row(2, parent_id);

  auto* parent_obj = genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, parent_id});
  ASSERT_NE(parent_obj, nullptr);
  auto parent_ud = std::dynamic_pointer_cast<genie::object_parent>(parent_obj->getUserdata());
  ASSERT_NE(parent_ud, nullptr);
  EXPECT_EQ(parent_ud->parent, nullptr); // still top-level, drop was rejected

  auto* child_obj = genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, child_id});
  ASSERT_NE(child_obj, nullptr); // child untouched
}

TEST_F(HierarchyWindowTest, ReparentGoesThroughEditorManagersUndoStack) {
  click_create(); // A (top-level)
  auto a_id = ctx_->editor_manager->current_selection()->object_id;
  deselect(); // so the next create is also top-level, not nested under A
  click_create(); // B (top-level)
  auto b_id = ctx_->editor_manager->current_selection()->object_id;
  ASSERT_EQ(table_row_count(), 3u);

  // A and B are both top-level siblings of the same layer, so their row
  // order (rows 1 and 2) isn't guaranteed to match creation order -- see
  // DroppingARowOntoAnotherObjectRowNestsItUnderTarget's own comment on why.
  select_row(1);
  bool row1_is_a = ctx_->editor_manager->current_selection()->object_id.id == a_id.id;
  int32_t a_row = row1_is_a ? 1 : 2;

  drop_onto_row(a_row, b_id); // B under A -- exactly one new undo entry
  ASSERT_TRUE(ctx_->editor_manager->can_undo());

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  auto* b_obj = genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, b_id});
  ASSERT_NE(b_obj, nullptr);
  auto parent_ud = std::dynamic_pointer_cast<genie::object_parent>(b_obj->getUserdata());
  ASSERT_NE(parent_ud, nullptr);
  EXPECT_EQ(parent_ud->parent, nullptr); // back to top-level after undo
}

// ── Remove with multiple selected rows ───────────────────────────────────────

TEST_F(HierarchyWindowTest, RemoveWithMultipleSelectedRowsRemovesAllOfThem) {
  click_create(); // row 1
  deselect();
  click_create(); // row 2
  ASSERT_EQ(table_row_count(), 3u);

  select_row_with_mods(1, /*ctrl=*/false, /*shift=*/false);
  select_row_with_mods(2, /*ctrl=*/true, /*shift=*/false);
  ASSERT_EQ(ctx_->editor_manager->selected_objects().size(), 2u);

  fire("vbox.toolbar.btn_remove", "clicked"_key);
  EXPECT_EQ(table_row_count(), 1u); // back to just the layer row
}

TEST_F(HierarchyWindowTest, RemoveWithAnAncestorAndDescendantBothSelectedRemovesOnce) {
  click_create(); // row 1: Parent
  select_row(1);
  click_create(); // row 2: nested Child
  ASSERT_EQ(table_row_count(), 3u);

  // Select both Parent and its own Child -- removing must not try to
  // resolve Child a second time after Parent's subtree removal already
  // deleted it.
  select_row_with_mods(1, /*ctrl=*/false, /*shift=*/false);
  select_row_with_mods(2, /*ctrl=*/true, /*shift=*/false);
  ASSERT_EQ(ctx_->editor_manager->selected_objects().size(), 2u);

  fire("vbox.toolbar.btn_remove", "clicked"_key);
  EXPECT_EQ(table_row_count(), 1u); // back to just the layer row, no crash
}

// ── Create-by-class picker ───────────────────────────────────────────────────

TEST_F(HierarchyWindowTest, CreateMenuListsObjectByDefault) {
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.toolbar.btn_create.cat0"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.toolbar.btn_create.cat0.item0"));
}

TEST_F(HierarchyWindowWithSubclassTest, CreateMenuGroupsARegisteredSubclassIntoItsOwnCategory) {
  // "General" (Object) sorts before "ZZZ Test" (TestNpcObject) -- two
  // distinct category submenus, each with exactly one item.
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.toolbar.btn_create.cat0.item0"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.toolbar.btn_create.cat1.item0"));
  EXPECT_FALSE(ctx_->ui_objects.count(root_ + ".vbox.toolbar.btn_create.cat1.item1"));
  EXPECT_FALSE(ctx_->ui_objects.count(root_ + ".vbox.toolbar.btn_create.cat2"));
}

TEST_F(HierarchyWindowWithSubclassTest, PickingARegisteredSubclassCreatesThatConcreteType) {
  fire("vbox.toolbar.btn_create.cat1.item0", "clicked"_key); // the TestNpcObject entry
  ASSERT_EQ(table_row_count(), 2u);

  auto selection = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(selection.has_value());
  auto* obj = genie::resolve_object(*ctx_, *selection);
  ASSERT_NE(obj, nullptr);
  EXPECT_NE(dynamic_cast<test_npc_object*>(obj), nullptr);
  EXPECT_EQ(obj->get_as<std::string>("name"_key, std::string{}), "New Test NPC");
}

TEST_F(HierarchyWindowWithSubclassTest, PickingTheBaseObjectEntryStillCreatesAPlainObject) {
  click_create(); // cat0.item0 -- still the plain "Object" entry
  ASSERT_EQ(table_row_count(), 2u);

  auto selection = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(selection.has_value());
  auto* obj = genie::resolve_object(*ctx_, *selection);
  ASSERT_NE(obj, nullptr);
  EXPECT_EQ(dynamic_cast<test_npc_object*>(obj), nullptr);
  EXPECT_EQ(obj->get_as<std::string>("name"_key, std::string{}), "New Object");
}
