// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/editor/editor_manager.hpp"
#include "src/editor/hierarchy_window.hpp"
#include "src/editor/scene_path.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/genie_server.hpp"

#include "src/rmi/rmi.hpp"

#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

using namespace bdg::bison;
using namespace bdg::bison::rmi;
using namespace bdg::bison::rmi::transport;

namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace bison = bdg::bison;

namespace {

// Mirrors src/server/tests/test_genie_context.cpp's tracking_server.
class tracking_server : public genie::server {
 public:
  tracking_server(server_transport_iface& t, std::unique_ptr<wish::renderer> r) : genie::server(t, std::move(r)) {}

  std::mutex mtx;
  std::vector<genie::context*> sessions;

 protected:
  void on_session_created(wish::context& s) override {
    genie::server::on_session_created(s);
    std::lock_guard<std::mutex> lk(mtx);
    sessions.push_back(&static_cast<genie::context&>(s));
  }
};

// Finds the "__form_..." top-level root key in session.ui_objects (no dot --
// mirrors wish's own tests/test_file_dialog.cpp helper).
std::string find_form_root(const auto& objects) {
  for (const auto& [k, _] : objects) {
    if (k.rfind("__form_", 0) == 0 && k.find('.') == std::string::npos)
      return k;
  }
  return {};
}

// Real RMI client + genie::server over an in-process transport, with a
// "Demo" scene (one empty layer "L") loaded and a HierarchyWindow
// instantiated and pointed at it -- exercises the exact same
// instantiate()/init()/on_event() path production code goes through, per
// wish's own test_file_dialog.cpp pattern (SessionCapturingServer + a real
// bison::rmi::client, not a hand-built context).
class HierarchyWindowTest : public ::testing::Test {
  using proxy_t = bison::rmi::proxy::dynamic;

 protected:
  void SetUp() override {
    srv_ = std::make_unique<tracking_server>(transport_, std::make_unique<wish::null_renderer>());
    srv_->start();
    client_ = std::make_unique<client>(transport_.connect());
    client_->connect();
    {
      std::lock_guard<std::mutex> lk(srv_->mtx);
      ASSERT_EQ(srv_->sessions.size(), 1u);
      ctx_ = srv_->sessions[0];
    }

    auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    s->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    s->save("scene.bin", ctx_->resource_dir);
    ctx_->scene_manager->load("scene.bin", "Demo"_key);

    proxy_.emplace(client_->instantiate("genie"_key, "HierarchyWindow"_key).get());
    ASSERT_TRUE(proxy_->valid());
    root_ = find_form_root(ctx_->ui_objects);
    ASSERT_FALSE(root_.empty());

    dynamic params;
    params["scene"_key] = std::string{"Demo"};
    proxy_->set(std::move(params)).get();
  }

  void TearDown() override {
    proxy_.reset();
    client_->disconnect();
    client_.reset();
    srv_->stop();
    srv_.reset();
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

  memory_server_transport transport_;
  std::unique_ptr<tracking_server> srv_;
  std::unique_ptr<client> client_;
  std::optional<proxy_t> proxy_;
  std::string root_;
  genie::context* ctx_ = nullptr;
};

} // namespace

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

// ── Create ────────────────────────────────────────────────────────────────────

TEST_F(HierarchyWindowTest, CreateWithNoSelectionAddsATopLevelObjectUnderTheFirstLayer) {
  fire("vbox.toolbar.btn_create", "clicked"_key);
  EXPECT_EQ(table_row_count(), 2u);
}

TEST_F(HierarchyWindowTest, CreateUnderASelectedObjectNestsTheNewObject) {
  fire("vbox.toolbar.btn_create", "clicked"_key);
  ASSERT_EQ(table_row_count(), 2u);

  select_row(1);
  fire("vbox.toolbar.btn_create", "clicked"_key);
  ASSERT_EQ(table_row_count(), 3u);

  // Row 2 (the nested child) is indented deeper than row 1 (its parent) --
  // "New Object" starts later in the string once more indent is prepended.
  EXPECT_GT(row_label(2).find("New Object"), row_label(1).find("New Object"));
}

// ── Remove ────────────────────────────────────────────────────────────────────

TEST_F(HierarchyWindowTest, RemoveDeletesTheSelectedObjectAndItsSubtree) {
  fire("vbox.toolbar.btn_create", "clicked"_key);
  select_row(1);
  fire("vbox.toolbar.btn_create", "clicked"_key); // nested child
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
  fire("vbox.toolbar.btn_create", "clicked"_key);
  select_row(1);
  fire("vbox.toolbar.btn_create", "clicked"_key);
  ASSERT_EQ(table_row_count(), 3u);

  activate_row(1); // collapse the parent object -- hides its child row
  EXPECT_EQ(table_row_count(), 2u);

  activate_row(1); // expand again
  EXPECT_EQ(table_row_count(), 3u);
}

TEST_F(HierarchyWindowTest, DoubleClickOnALeafRowIsANoOp) {
  fire("vbox.toolbar.btn_create", "clicked"_key);
  ASSERT_EQ(table_row_count(), 2u);
  activate_row(1); // the created object has no children -- nothing to toggle
  EXPECT_EQ(table_row_count(), 2u);
}

// ── Undo/redo integration (through editor_manager, driven by the UI) ────────

TEST_F(HierarchyWindowTest, CreateGoesThroughEditorManagersUndoStack) {
  EXPECT_FALSE(ctx_->editor_manager->can_undo());
  fire("vbox.toolbar.btn_create", "clicked"_key);
  EXPECT_TRUE(ctx_->editor_manager->can_undo());
}

TEST_F(HierarchyWindowTest, UndoingACreateAndThenPumpingDispatchRefreshesTheRowList) {
  fire("vbox.toolbar.btn_create", "clicked"_key);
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

// ── Multi-selection ───────────────────────────────────────────────────────────

TEST_F(HierarchyWindowTest, PlainClickReplacesTheWholeSelectionWithOneRow) {
  fire("vbox.toolbar.btn_create", "clicked"_key);
  deselect(); // "Create" leaves what it just made selected; start clean
  fire("vbox.toolbar.btn_create", "clicked"_key);
  deselect();
  ASSERT_EQ(table_row_count(), 3u); // layer + two top-level siblings

  select_row_with_mods(1, /*ctrl=*/true, /*shift=*/false);
  select_row_with_mods(2, /*ctrl=*/true, /*shift=*/false);
  ASSERT_EQ(ctx_->editor_manager->selected_objects().size(), 2u);

  select_row_with_mods(1, /*ctrl=*/false, /*shift=*/false);
  EXPECT_EQ(ctx_->editor_manager->selected_objects().size(), 1u);
}

TEST_F(HierarchyWindowTest, CtrlClickTogglesARowIntoAndOutOfTheSelection) {
  fire("vbox.toolbar.btn_create", "clicked"_key);
  deselect();
  fire("vbox.toolbar.btn_create", "clicked"_key);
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
  fire("vbox.toolbar.btn_create", "clicked"_key);
  deselect();
  fire("vbox.toolbar.btn_create", "clicked"_key);
  deselect();
  ASSERT_EQ(table_row_count(), 3u); // layer row (0) + two top-level objects (1, 2)

  select_row_with_mods(1, /*ctrl=*/false, /*shift=*/false); // anchor = row 1
  select_row_with_mods(2, /*ctrl=*/false, /*shift=*/true); // range-select 1..2
  EXPECT_EQ(ctx_->editor_manager->selected_objects().size(), 2u);
}

// ── Reparenting via drag-and-drop ────────────────────────────────────────────

TEST_F(HierarchyWindowTest, DroppingARowOntoAnotherObjectRowNestsItUnderTarget) {
  fire("vbox.toolbar.btn_create", "clicked"_key); // A (top-level)
  auto a_id = ctx_->editor_manager->current_selection()->object_id;
  deselect(); // so the next create is also top-level, not nested under A
  fire("vbox.toolbar.btn_create", "clicked"_key); // B (top-level)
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
  fire("vbox.toolbar.btn_create", "clicked"_key); // row 1: "Parent" (top-level)
  select_row(1);
  fire("vbox.toolbar.btn_create", "clicked"_key); // row 2: nested under Parent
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
  fire("vbox.toolbar.btn_create", "clicked"_key);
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
  fire("vbox.toolbar.btn_create", "clicked"_key); // row 1: "Parent"
  auto parent_id = ctx_->editor_manager->current_selection()->object_id;
  select_row(1);
  fire("vbox.toolbar.btn_create", "clicked"_key); // row 2: nested "Child"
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
  fire("vbox.toolbar.btn_create", "clicked"_key); // row 1: A
  deselect();
  fire("vbox.toolbar.btn_create", "clicked"_key); // row 2: B
  auto b_id = ctx_->editor_manager->current_selection()->object_id;
  ASSERT_EQ(table_row_count(), 3u);

  drop_onto_row(1, b_id); // B under A -- exactly one new undo entry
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
  fire("vbox.toolbar.btn_create", "clicked"_key); // row 1
  deselect();
  fire("vbox.toolbar.btn_create", "clicked"_key); // row 2
  ASSERT_EQ(table_row_count(), 3u);

  select_row_with_mods(1, /*ctrl=*/false, /*shift=*/false);
  select_row_with_mods(2, /*ctrl=*/true, /*shift=*/false);
  ASSERT_EQ(ctx_->editor_manager->selected_objects().size(), 2u);

  fire("vbox.toolbar.btn_remove", "clicked"_key);
  EXPECT_EQ(table_row_count(), 1u); // back to just the layer row
}

TEST_F(HierarchyWindowTest, RemoveWithAnAncestorAndDescendantBothSelectedRemovesOnce) {
  fire("vbox.toolbar.btn_create", "clicked"_key); // row 1: Parent
  select_row(1);
  fire("vbox.toolbar.btn_create", "clicked"_key); // row 2: nested Child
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
