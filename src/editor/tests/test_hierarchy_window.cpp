// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/editor/editor_icons.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/hierarchy_window.hpp"
#include "src/editor/scene_path.hpp"
#include "src/events/event_manager.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/occluder_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/sketch_layer.hpp"
#include "src/scene/agent_info_component.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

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

std::string HierarchyWindowTest_category_path(const bdg::genie::context& ctx, const std::string& root, const char* label);

namespace {

// A "Demo" scene (one empty layer "L") loaded and a HierarchyWindow
// instantiated and pointed at it -- exercises the exact same
// instantiate()/init()/on_event() path production code goes through,
// a genie::client instantiating it over RMI against a headless genie::server
// (GenieSessionTest), per wish's own test_file_dialog.cpp pattern.
class HierarchyWindowTest : public test::GenieSessionTest {
  using proxy_t = bison::rmi::proxy::dynamic;

 protected:
  void SetUp() override {
    test::GenieSessionTest::SetUp();

    auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    s->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    s->save("scene.bin", ctx_->resource_dir);
    ctx_->scene_manager->load("scene.bin", "Demo"_key);

    proxy_.emplace(
        client_->instantiate("genie"_key, "HierarchyWindow"_key).get());
    ASSERT_TRUE(proxy_->valid());
    root_ = test::find_form_root(ctx_->ui_objects);
    ASSERT_FALSE(root_.empty());

    dynamic params;
    params["scene"_key] = std::string{"Demo"};
    proxy_->set(std::move(params)).get();
  }

  void TearDown() override {
    proxy_.reset();
    test::GenieSessionTest::TearDown();
  }

  bison::key_t widget_id(const std::string& path) const {
    auto it = ctx_->ui_objects.find(root_ + "." + path);
    if (it == ctx_->ui_objects.end() || !it->second)
      return bison::key_t{};
    return (*it->second)["__wish_id"_key].as<bison::key_t>();
  }

  // One TreeNode per addressable row (layers and objects) at
  // "vbox.tree.rows.<index>", in DFS pre-order.
  size_t table_row_count() const {
    size_t n = 0;
    const std::string prefix = root_ + ".vbox.tree.rows.";
    for (const auto& [path, elem] : ctx_->ui_objects)
      if (path.rfind(prefix, 0) == 0 && path.find('.', prefix.size()) == std::string::npos)
        ++n;
    return n;
  }

  wish::ui_element_ptr row_node(size_t row_idx) const {
    auto it = ctx_->ui_objects.find(root_ + ".vbox.tree.rows." + std::to_string(row_idx));
    return it != ctx_->ui_objects.end() ? it->second : wish::ui_element_ptr{};
  }

  std::string row_label(size_t row_idx) const {
    auto node = row_node(row_idx);
    return node ? node->get_as<std::string>("label"_key, std::string{}) : std::string{};
  }

  /// A row's label without its "  [...]" notes.
  std::string label_name(size_t row_idx) const {
    std::string l = row_label(row_idx);
    auto pos = l.find("  [");
    return pos == std::string::npos ? l : l.substr(0, pos);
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
  // test binary, so it's always the sole entry, at "cat0.item0" (the "Empty" template).
  void click_create() {
    fire("vbox.toolbar.btn_create.cat0.item0", "clicked"_key);
  }

  // Forces a rebuild of the rows from the scene (after raw test edits to it)
  // through the search box's "changed" handler, which refreshes directly.
  void refresh_tree() {
    dynamic payload;
    payload["value"_key] = std::string{};
    fire("vbox.toolbar.search", "changed"_key, std::move(payload));
  }

  void select_row(int32_t idx) {
    select_row_with_mods(idx, false, false);
  }

  void toggle_row(int32_t idx, bool open) {
    dynamic payload;
    payload["open"_key] = open;
    fire("vbox.tree.rows." + std::to_string(idx), "toggled"_key, std::move(payload));
  }

  // Context-menu action on a row ("rename", "duplicate", "delete", "frame").
  void row_menu(int32_t idx, const std::string& item) {
    fire("vbox.tree.rows." + std::to_string(idx) + ".menu." + item, "clicked"_key);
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
    payload["ctrl"_key] = ctrl;
    payload["shift"_key] = shift;
    fire("vbox.tree.rows." + std::to_string(idx), "clicked"_key, std::move(payload));
  }

  // Hand-constructs the wish-level "dropped" event contract (see wish's
  // docs/ui-elements.md "Drag and drop" section) directly on a row's own
  // widget id -- a live ImGui drag gesture isn't needed to prove this
  // window's own handler logic, the same precedent test_inspector_window.cpp
  // already established for iteration 4's asset-drop handling.
  void drop_onto_row(int32_t target_row_idx, bison::key_t dragged_object_id, float rel_y = 0.5f) {
    dynamic payload;
    payload["rel_y"_key] = rel_y;
    payload["type"_key] = std::string{"HierarchyObject"};
    payload["payload"_key] = std::to_string(dragged_object_id.id);
    auto h = ctx_->top_level_handlers.find(root_);
    ASSERT_NE(h, ctx_->top_level_handlers.end());
    h->second->on_event(
        widget_id("vbox.tree.rows." + std::to_string(target_row_idx)), "dropped"_key, std::move(payload));
  }

  /// A layer row dragged onto another row (layer reorder, "layer:<key id>" payload).
  void drop_layer_onto_row(int32_t target_row_idx, bison::key_t dragged_layer, float rel_y = 0.5f) {
    dynamic payload;
    payload["rel_y"_key] = rel_y;
    payload["type"_key] = std::string{"HierarchyObject"};
    payload["payload"_key] = "layer:" + std::to_string(dragged_layer.id);
    auto h = ctx_->top_level_handlers.find(root_);
    ASSERT_NE(h, ctx_->top_level_handlers.end());
    h->second->on_event(
        widget_id("vbox.tree.rows." + std::to_string(target_row_idx)), "dropped"_key, std::move(payload));
  }

  /// Adds a second game layer "M" and a sketch layer "Plan" to the scene, then rebuilds the rows.
  void add_layers() {
    auto scene = ctx_->scene_manager->find("Demo"_key);
    bison::register_key_name(bison::hash("M"), "M");
    bison::register_key_name(bison::hash("L"), "L");
    auto m = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    (*m)["order"_key] = int32_t{1};
    scene->add_layer("M"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(m)});
    auto* plan = genie::create_sketch_layer(*scene, "Plan");
    (*plan)["order"_key] = int32_t{2};
    scene->refresh_layers_order();
    refresh_tree();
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
  auto proto = dynamic_ptr{"TestNpcObject"_rkey, {}};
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
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.toolbar.search"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.tree"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.tree.scene")) << "scene root node";
}

TEST_F(HierarchyWindowTest, SettingSceneShowsTheLayerRow) {
  EXPECT_EQ(table_row_count(), 1u);
}

// A dynamically stamped node must be a real wish::ui_tree_node, not a
// type-sliced plain ui_element: wish's render_tree_node() static_casts the
// node to that subclass and reads members off it.
TEST_F(HierarchyWindowTest, StampedRowsAreTheirRealConcreteTypes) {
  auto node = row_node(0);
  ASSERT_TRUE(node);
  EXPECT_NE(dynamic_cast<wish::ui_tree_node*>(node.get()), nullptr);
  EXPECT_EQ(node->get_as<std::string>("icon"_key, std::string{}), genie::genie_icon("layers"));
}

TEST_F(HierarchyWindowTest, ObjectNodesShowTheirClassOrComponentIcon) {
  click_create();
  auto node = row_node(1);
  ASSERT_TRUE(node);
  EXPECT_EQ(node->get_as<std::string>("icon"_key, std::string{}), genie::genie_icon("object"));
  EXPECT_TRUE(node->get_as<bool>("open_on_arrow"_key, false));
  EXPECT_EQ(node->get_as<std::string>("drag_type"_key, std::string{}), "HierarchyObject");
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

  // Row 2 (the nested child) is a child TreeNode of row 1's node.
  auto parent = row_node(1);
  auto child = row_node(2);
  ASSERT_TRUE(parent && child);
  bool nested = false;
  parent->for_each_child_ordered([&](bison::key_t, wish::ui_element& e) { nested = nested || &e == child.get(); });
  EXPECT_TRUE(nested);
  EXPECT_FALSE(parent->get_as<bool>("leaf"_key, true));
}

// ── Remove ────────────────────────────────────────────────────────────────────

TEST_F(HierarchyWindowTest, RemoveDeletesTheSelectedObjectAndItsSubtree) {
  click_create();
  select_row(1);
  click_create(); // nested child
  ASSERT_EQ(table_row_count(), 3u);

  select_row(1); // re-select the top-level object (owns the nested child)
  row_menu(1, "delete");
  EXPECT_EQ(table_row_count(), 1u); // back to just the layer row
}

TEST_F(HierarchyWindowTest, LayerRowsOfferNoObjectActions) {
  EXPECT_FALSE(ctx_->ui_objects.count(root_ + ".vbox.tree.rows.0.menu.delete"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.tree.rows.0.menu.create")) << "Create Child";
}

TEST_F(HierarchyWindowTest, ContextMenuOnAnUnselectedRowSelectsItFirst) {
  click_create();
  deselect();
  click_create();
  deselect();
  select_row(1);
  row_menu(2, "delete"); // acts on row 2 (selected first), not on row 1
  EXPECT_EQ(table_row_count(), 2u);
  EXPECT_EQ(row_label(1), "Empty");
}

TEST_F(HierarchyWindowTest, ContextMenuDuplicateAndCreateChild) {
  click_create();
  row_menu(1, "duplicate");
  ASSERT_EQ(table_row_count(), 3u);
  EXPECT_TRUE(row_label(1) == "Empty (1)" || row_label(2) == "Empty (1)");
  select_row(1); // whichever: create a child under row 1
  fire("vbox.tree.rows.1.menu.create.c0.i0", "clicked"_key);
  ASSERT_EQ(table_row_count(), 4u);
  auto loc = genie::locate_object(*ctx_, *ctx_->editor_manager->current_selection());
  ASSERT_TRUE(loc && loc->parent_object);
}

TEST_F(HierarchyWindowTest, SpriteRowsOfferAddOccluderUndoably) {
  click_create();
  const auto sel = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(sel);
  auto* obj = genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, sel->object_id});
  ASSERT_NE(obj, nullptr);
  auto sprite = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(sprite)});
  // Rebuild the tree so the row's menu sees the sprite.
  deselect();
  select_row(1);
  row_menu(1, "add_occluder");
  ASSERT_NE(obj->find_component("OccluderComponent"_key), nullptr);
  EXPECT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(obj->find_component("OccluderComponent"_key), nullptr);
}

TEST_F(HierarchyWindowTest, DoubleClickRequestsFrameAndRenameRequestsFocus) {
  click_create();
  auto frames = ctx_->editor_manager->frame_requests();
  fire("vbox.tree.rows.1", "activated"_key);
  EXPECT_EQ(ctx_->editor_manager->frame_requests(), frames + 1);
  auto renames = ctx_->editor_manager->rename_requests();
  row_menu(1, "rename");
  EXPECT_EQ(ctx_->editor_manager->rename_requests(), renames + 1);
}

TEST_F(HierarchyWindowTest, SearchShowsMatchesWithTheirAncestors) {
  click_create();
  select_row(1);
  click_create(); // nested under row 1
  deselect();
  click_create(); // top-level sibling
  ASSERT_EQ(table_row_count(), 4u);
  // Rename the nested one so it alone matches.
  auto nested = genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, ctx_->editor_manager->current_selection()->object_id});
  ASSERT_NE(nested, nullptr);
  (*nested)["name"_key] = std::string{"Needle"};
  dynamic payload;
  payload["value"_key] = std::string{"needle"};
  fire("vbox.toolbar.search", "changed"_key, std::move(payload));
  // Layer + the matching object (the top-level one created last).
  EXPECT_EQ(table_row_count(), 2u);
  fire("vbox.toolbar.search", "changed"_key, [] {
    dynamic p;
    p["value"_key] = std::string{};
    return p;
  }());
  EXPECT_EQ(table_row_count(), 4u);
}

// ── Expand/collapse via the arrow ("toggled") ───────────────────────────────

TEST_F(HierarchyWindowTest, ToggledCollapseSurvivesRebuildsUntilTheChildIsSelected) {
  click_create();
  select_row(1);
  click_create();
  ASSERT_EQ(table_row_count(), 3u);
  deselect();

  toggle_row(1, false); // collapse the parent object
  server_->pump_editor_events(); // any rebuild keeps it collapsed
  ASSERT_TRUE(row_node(1));
  EXPECT_FALSE(row_node(1)->get_as<bool>("open"_key, true));

  select_row(2); // selecting the hidden child reveals it
  EXPECT_TRUE(row_node(1)->get_as<bool>("open"_key, false));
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
  server_->pump_editor_events();
  EXPECT_EQ(table_row_count(), 1u);
}

// ── External (non-widget-triggered) selection changes ───────────────────────

// Mirrors the Viewport's click-to-select path (genie_ui_renderer.cpp's
// try_select_object_at()): a selection change made directly through
// editor_manager, not via any Hierarchy window widget event, so nothing
// calls hierarchy_window::on_event()'s own dispatch(). Without
// pump_editor_events() (run by genie::server's own event-pump thread
// in production), this change would sit undelivered until the user
// separately interacted with the Hierarchy window.
TEST_F(HierarchyWindowTest, ExternalSelectionChangeIsSyncedByPumpEditorEvents) {
  click_create(); // row 1, selected via its own on_event()-driven dispatch
  ASSERT_EQ(table_row_count(), 2u);

  auto it = ctx_->ui_objects.find(root_ + ".vbox.tree.rows.1");
  ASSERT_NE(it, ctx_->ui_objects.end());
  EXPECT_TRUE((*it->second)["selected"_key].as<bool>());

  // Clear the selection directly through editor_manager -- enqueues
  // "on_editor_select_object" but dispatches nothing.
  ctx_->editor_manager->clear_selection();
  it = ctx_->ui_objects.find(root_ + ".vbox.tree.rows.1");
  ASSERT_NE(it, ctx_->ui_objects.end());
  EXPECT_TRUE((*it->second)["selected"_key].as<bool>()); // stale -- not yet delivered

  server_->pump_editor_events();
  it = ctx_->ui_objects.find(root_ + ".vbox.tree.rows.1");
  ASSERT_NE(it, ctx_->ui_objects.end());
  EXPECT_FALSE((*it->second)["selected"_key].as<bool>()); // now synced
}

// thumbnail_generator only enqueues this from the render thread; the Assets
// panel shows a freshly rendered preview only once the pump delivers it.
TEST_F(HierarchyWindowTest, PumpEditorEventsDeliversThumbnailsReady) {
  int fired = 0;
  auto sub = ctx_->event_manager->subscribe("on_asset_thumbnails_ready"_key, [&](const genie::event&) { ++fired; });
  ctx_->event_manager->send("on_asset_thumbnails_ready"_key, bison::key_t{0U}, nullptr);
  server_->pump_editor_events();
  EXPECT_EQ(fired, 1);
  ctx_->event_manager->unsubscribe(sub);
}

// ── Multi-selection ───────────────────────────────────────────────────────────

TEST_F(HierarchyWindowTest, PlainClickKeepsAMultiSelectionAndDoubleClickNarrowsIt) {
  click_create();
  deselect(); // "Create" leaves what it just made selected; start clean
  click_create();
  deselect();
  ASSERT_EQ(table_row_count(), 3u); // layer + two top-level siblings

  select_row_with_mods(1, /*ctrl=*/true, /*shift=*/false);
  select_row_with_mods(2, /*ctrl=*/true, /*shift=*/false);
  ASSERT_EQ(ctx_->editor_manager->selected_objects().size(), 2u);

  // A press on a selected row keeps both, so they can be dragged together.
  select_row_with_mods(1, /*ctrl=*/false, /*shift=*/false);
  EXPECT_EQ(ctx_->editor_manager->selected_objects().size(), 2u);
  fire("vbox.tree.rows.1", "activated"_key, dynamic{});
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
  // row 2, a child TreeNode of A's node at row 1.
  auto a_node = row_node(1);
  auto b_node = row_node(2);
  ASSERT_TRUE(a_node && b_node);
  bool nested = false;
  a_node->for_each_child_ordered([&](bison::key_t, wish::ui_element& e) { nested = nested || &e == b_node.get(); });
  EXPECT_TRUE(nested);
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

  row_menu(1, "delete");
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

  row_menu(1, "delete");
  EXPECT_EQ(table_row_count(), 1u); // back to just the layer row, no crash
}

// ── Create-by-class picker ───────────────────────────────────────────────────

TEST_F(HierarchyWindowTest, CreateMenuListsObjectByDefault) {
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.toolbar.btn_create.cat0"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.toolbar.btn_create.cat0.item0"));
}

// The JSON templates come first; the registered Object subclass lands in its
// own trailing "ZZZ Test" category (found by label, not by index).
std::string HierarchyWindowTest_category_path(const genie::context& ctx, const std::string& root, const char* label) {
  for (int i = 0; i < 32; ++i) {
    const std::string path = root + ".vbox.toolbar.btn_create.cat" + std::to_string(i);
    auto it = ctx.ui_objects.find(path);
    if (it == ctx.ui_objects.end())
      return {};
    if (it->second->get_as<std::string>("label"_key, std::string{}) == label)
      return path;
  }
  return {};
}

TEST_F(HierarchyWindowWithSubclassTest, CreateMenuGroupsARegisteredSubclassIntoItsOwnCategory) {
  auto cat = HierarchyWindowTest_category_path(*ctx_, root_, "ZZZ Test");
  ASSERT_FALSE(cat.empty());
  EXPECT_TRUE(ctx_->ui_objects.count(cat + ".item0"));
  EXPECT_FALSE(ctx_->ui_objects.count(cat + ".item1"));
}

TEST_F(HierarchyWindowWithSubclassTest, PickingARegisteredSubclassCreatesThatConcreteType) {
  auto cat = HierarchyWindowTest_category_path(*ctx_, root_, "ZZZ Test");
  ASSERT_FALSE(cat.empty());
  fire(cat.substr(root_.size() + 1) + ".item0", "clicked"_key); // the TestNpcObject entry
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
  EXPECT_EQ(obj->get_as<std::string>("name"_key, std::string{}), "Empty");
}

// ── Sibling reordering (drop on a row's top/bottom edge) ─────────────────────

namespace {
// Names of the rows' objects in tree order (layers skipped).
std::vector<std::string> row_names(genie::context& ctx, const std::string& root, size_t rows) {
  std::vector<std::string> out;
  for (size_t i = 0; i < rows; ++i) {
    auto it = ctx.ui_objects.find(root + ".vbox.tree.rows." + std::to_string(i));
    if (it != ctx.ui_objects.end() && it->second)
      out.push_back(it->second->get_as<std::string>("label"_key, std::string{}));
  }
  if (!out.empty())
    out.erase(out.begin()); // row 0 is the layer
  return out;
}
} // namespace

TEST_F(HierarchyWindowTest, DroppingOnATopEdgeReordersAsAPrecedingSibling) {
  std::vector<bison::key_t> ids;
  for (int i = 0; i < 3; ++i) {
    deselect();
    click_create();
    ids.push_back(ctx_->editor_manager->current_selection()->object_id);
    auto* obj = genie::resolve_object(*ctx_, *ctx_->editor_manager->current_selection());
    (*obj)["name"_key] = std::string(1, char('A' + i));
    (*obj)["sibling_order"_key] = i;
  }
  refresh_tree();
  ASSERT_EQ(table_row_count(), 4u);

  // Drag C (row 3) onto A's (row 1) top edge: order becomes C A B.
  drop_onto_row(1, ids[2], 0.1f);
  auto* c = genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, ids[2]});
  auto* a = genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, ids[0]});
  auto* b = genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, ids[1]});
  ASSERT_TRUE(a && b && c);
  EXPECT_LT(c->get_as<int32_t>("sibling_order"_key, -1), a->get_as<int32_t>("sibling_order"_key, -1));
  EXPECT_LT(a->get_as<int32_t>("sibling_order"_key, -1), b->get_as<int32_t>("sibling_order"_key, -1));

  // The Hierarchy shows them in that order, still all top-level.
  EXPECT_EQ(row_names(*ctx_, root_, 4), (std::vector<std::string>{"C", "A", "B"}));

  // Undo restores the old order.
  ctx_->editor_manager->undo(*ctx_);
  refresh_tree(); // undo does not rebuild the tree by itself here
  EXPECT_EQ(row_names(*ctx_, root_, 4), (std::vector<std::string>{"A", "B", "C"}));
}

TEST_F(HierarchyWindowTest, DroppingOnABottomEdgeReordersAsAFollowingSibling) {
  std::vector<bison::key_t> ids;
  for (int i = 0; i < 3; ++i) {
    deselect();
    click_create();
    ids.push_back(ctx_->editor_manager->current_selection()->object_id);
    auto* obj = genie::resolve_object(*ctx_, *ctx_->editor_manager->current_selection());
    (*obj)["name"_key] = std::string(1, char('A' + i));
    (*obj)["sibling_order"_key] = i;
  }
  refresh_tree();
  ASSERT_EQ(table_row_count(), 4u);

  // Drag A onto C's bottom edge: B C A.
  drop_onto_row(3, ids[0], 0.9f);
  EXPECT_EQ(row_names(*ctx_, root_, 4), (std::vector<std::string>{"B", "C", "A"}));
}

// ImGui identifies a widget by "__path__"; rows (and their ancestors) must keep
// the same one across tree rebuilds or a mouse press/drag in progress is lost
// when its own click rebuilds the tree.
TEST_F(HierarchyWindowTest, RowIdentityIsStableAcrossRebuilds) {
  click_create();
  auto path_of = [&](const std::string& rel) {
    auto it = ctx_->ui_objects.find(root_ + "." + rel);
    return it == ctx_->ui_objects.end() ? std::string{} : it->second->get_as<std::string>("__path__"_key, std::string{});
  };
  const std::string row = path_of("vbox.tree.rows.1");
  const std::string root_node = path_of("vbox.tree.scene");
  ASSERT_FALSE(row.empty());
  ASSERT_FALSE(root_node.empty());
  refresh_tree();
  EXPECT_EQ(path_of("vbox.tree.rows.1"), row);
  EXPECT_EQ(path_of("vbox.tree.scene"), root_node);
}


// ── Layers: selection and active layer (spec/25_camera_parallax/PLAN.md) ────

namespace {
bool ends_with(const std::string& s, const std::string& suffix) {
  return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}
} // namespace

TEST_F(HierarchyWindowTest, LayerRowClickSelectsAndActivatesLayer) {
  click_create();
  ASSERT_TRUE(ctx_->editor_manager->current_selection().has_value());

  select_row(0); // the layer row
  auto selected = ctx_->editor_manager->selected_layer();
  ASSERT_TRUE(selected.has_value());
  EXPECT_EQ(selected->second.id, "L"_key.id);
  EXPECT_FALSE(ctx_->editor_manager->current_selection().has_value());
  EXPECT_EQ(ctx_->editor_manager->active_layer(*ctx_, "Demo"_key)->id, "L"_key.id);

  refresh_tree();
  EXPECT_TRUE(row_node(0)->get_as<bool>("selected"_key, false));
}

TEST_F(HierarchyWindowTest, TheActiveLayerAndItsObjectsAreColored) {
  click_create();
  refresh_tree();
  const auto color = [&](size_t row) { return row_node(row)->get_as<std::string>("text_color"_key, ""); };
  EXPECT_EQ(color(0), "#50D2F0") << "the active layer";
  EXPECT_EQ(color(1), "#50D2F0") << "an object in it";
  EXPECT_EQ(row_label(0).find("active"), std::string::npos) << row_label(0);
}

TEST_F(HierarchyWindowTest, LayerRowLabelShowsParallax) {
  refresh_tree();

  genie::layer* lyr = genie::resolve_layer(*ctx_, "Demo"_key, "L"_key);
  ASSERT_NE(lyr, nullptr);
  (*lyr)["camera_distance"_key] = 2.0f;
  refresh_tree();
  EXPECT_TRUE(ends_with(row_label(0), "  [x0.5]")) << row_label(0);

  (*lyr)["screen_space"_key] = true;
  refresh_tree();
  EXPECT_TRUE(ends_with(row_label(0), "  [screen]")) << row_label(0);
}

TEST_F(HierarchyWindowTest, CreateWithNoSelectionUsesActiveLayer) {
  auto sc = ctx_->scene_manager->find("Demo"_key);
  auto back = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  (*back)["order"_key] = int32_t{5};
  sc->add_layer("Back"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(back)});
  refresh_tree();
  ASSERT_EQ(table_row_count(), 2u);

  select_row(1); // "Back": selected and active, no object selected
  click_create();
  auto* objects = (*back)["objects"_key].as<dynamic_ptr>().get();
  ASSERT_NE(objects, nullptr);
  size_t count = 0;
  objects->forEachChild<genie::object>([&](bison::key_t, genie::object&) { ++count; });
  EXPECT_EQ(count, 1u);
}

// ── Layer visibility and lock buttons ────────────────────────────────────────

TEST_F(HierarchyWindowTest, LayerRowsCarryVisibilityAndLockRowButtons) {
  auto node = row_node(0);
  ASSERT_TRUE(node);
  EXPECT_TRUE(node->get_as<bool>("row_buttons"_key, false));
  for (const char* key : {"visible", "lock"}) {
    auto it = ctx_->ui_objects.find(root_ + ".vbox.tree.rows.0." + key);
    ASSERT_NE(it, ctx_->ui_objects.end()) << key;
    EXPECT_NE(dynamic_cast<wish::ui_button*>(it->second.get()), nullptr) << key;
    EXPECT_FALSE(it->second->get_as<bool>("checked"_key, true)) << key;
  }
  EXPECT_EQ(ctx_->ui_objects[root_ + ".vbox.tree.rows.0.visible"]->get_as<std::string>("icon"_key, std::string{}),
            genie::wish_icon("visibility"));
  EXPECT_EQ(ctx_->ui_objects[root_ + ".vbox.tree.rows.0.lock"]->get_as<std::string>("icon"_key, std::string{}),
            genie::wish_icon("lock_open"));

  click_create(); // object rows get an eye (spec/37), no padlock
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.tree.rows.1.visible"));
  EXPECT_FALSE(ctx_->ui_objects.count(root_ + ".vbox.tree.rows.1.lock"));

  fire("vbox.tree.rows.1.visible", "clicked"_key);
  EXPECT_EQ(ctx_->ui_objects[root_ + ".vbox.tree.rows.1.visible"]->get_as<std::string>("icon"_key, std::string{}),
            genie::wish_icon("visibility_off"));
  ctx_->editor_manager->undo(*ctx_);
}

TEST_F(HierarchyWindowTest, VisibilityButtonTogglesTheLayerUndoably) {
  genie::layer* lyr = genie::resolve_layer(*ctx_, "Demo"_key, "L"_key);
  ASSERT_NE(lyr, nullptr);
  fire("vbox.tree.rows.0.visible", "clicked"_key);
  EXPECT_FALSE(lyr->visible());
  auto eye = ctx_->ui_objects[root_ + ".vbox.tree.rows.0.visible"];
  EXPECT_EQ(eye->get_as<std::string>("icon"_key, std::string{}), genie::wish_icon("visibility_off"));
  EXPECT_TRUE(eye->get_as<bool>("checked"_key, false));
  EXPECT_EQ(eye->get_as<std::string>("tooltip"_key, std::string{}), "Show layer");

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_TRUE(lyr->visible());
}

TEST_F(HierarchyWindowTest, LockedLayerRowsTakeNoDragDropOrEditingActions) {
  click_create();
  auto obj_id = ctx_->editor_manager->current_selection()->object_id;
  ASSERT_EQ(table_row_count(), 2u);

  fire("vbox.tree.rows.0.lock", "clicked"_key);
  genie::layer* lyr = genie::resolve_layer(*ctx_, "Demo"_key, "L"_key);
  ASSERT_NE(lyr, nullptr);
  ASSERT_TRUE(lyr->locked());
  auto lock = ctx_->ui_objects[root_ + ".vbox.tree.rows.0.lock"];
  EXPECT_EQ(lock->get_as<std::string>("icon"_key, std::string{}), genie::wish_icon("lock"));
  EXPECT_TRUE(lock->get_as<bool>("checked"_key, false));

  EXPECT_TRUE(row_node(0)->get_as<std::string>("drop_type"_key, std::string{}).empty());
  EXPECT_TRUE(row_node(1)->get_as<std::string>("drop_type"_key, std::string{}).empty());
  EXPECT_TRUE(row_node(1)->get_as<std::string>("drag_type"_key, std::string{}).empty());
  EXPECT_FALSE(ctx_->ui_objects.count(root_ + ".vbox.tree.rows.0.menu.create")) << "no Create Child";
  EXPECT_FALSE(ctx_->ui_objects.count(root_ + ".vbox.tree.rows.1.menu.delete"));
  EXPECT_FALSE(ctx_->ui_objects.count(root_ + ".vbox.tree.rows.1.menu.duplicate"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.tree.rows.1.menu.frame"));

  // Create (the + menu) into the locked active layer is refused.
  deselect();
  click_create();
  EXPECT_EQ(table_row_count(), 2u);
  // So is a drop that would move the object (sent anyway, e.g. by a stale UI).
  drop_onto_row(0, obj_id);
  EXPECT_NE(genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, obj_id}), nullptr);

  // The lock button still works on a locked layer: unlocking restores editing.
  fire("vbox.tree.rows.0.lock", "clicked"_key);
  EXPECT_FALSE(lyr->locked());
  EXPECT_EQ(row_node(1)->get_as<std::string>("drag_type"_key, std::string{}), "HierarchyObject");
  click_create();
  EXPECT_EQ(table_row_count(), 3u);
}

// ── Layers: root selection, reorder, delete, rename, sketch rows ─────────────

TEST_F(HierarchyWindowTest, ClickingTheSceneRootSelectsTheScene) {
  fire("vbox.tree.scene", "clicked"_key);
  auto sel = ctx_->editor_manager->selected_scene();
  ASSERT_TRUE(sel.has_value());
  EXPECT_EQ(sel->id, "Demo"_key.id);
  EXPECT_FALSE(ctx_->editor_manager->selected_layer().has_value());
  EXPECT_TRUE(ctx_->editor_manager->selected_objects().empty());
  // Selecting a layer (or an object) leaves the scene selection.
  select_row(0);
  EXPECT_FALSE(ctx_->editor_manager->selected_scene().has_value());
  EXPECT_TRUE(ctx_->editor_manager->selected_layer().has_value());
}

TEST_F(HierarchyWindowTest, SketchLayersAreListedWithAPencilAndTheirElementCount) {
  add_layers();
  ASSERT_EQ(table_row_count(), 3u);
  EXPECT_EQ(label_name(0), "L");
  EXPECT_EQ(label_name(1), "M");
  EXPECT_EQ(label_name(2), "Plan  (0)");
  EXPECT_EQ(row_node(2)->get_as<std::string>("icon"_key, std::string{}), genie::wish_icon("edit"));
}

TEST_F(HierarchyWindowTest, DraggingALayerRowReordersLayersUndoably) {
  add_layers();
  auto scene = ctx_->scene_manager->find("Demo"_key);
  auto names = [&] {
    std::vector<std::string> out;
    scene->for_each_layer_ordered([&](bison::key_t, genie::layer& l) { out.push_back(l.get_as<std::string>("name"_key, "?")); });
    return out;
  };
  drop_layer_onto_row(0, "M"_key, 0.1f); // M above L
  EXPECT_EQ(label_name(0), "M");
  EXPECT_EQ(label_name(1), "L");
  EXPECT_EQ(label_name(2), "Plan  (0)");
  drop_layer_onto_row(2, "M"_key, 0.9f); // M below the sketch
  EXPECT_EQ(label_name(2), "M");
  EXPECT_EQ(ctx_->editor_manager->undo_description(), "Reorder Layer \"M\"");
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  refresh_tree();
  EXPECT_EQ(label_name(0), "M");
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  refresh_tree();
  EXPECT_EQ(label_name(0), "L");
  EXPECT_EQ(label_name(1), "M");
  (void)names;
}

TEST_F(HierarchyWindowTest, DroppingALayerOnItselfDoesNothing) {
  add_layers();
  const size_t depth = ctx_->editor_manager->undo_depth();
  drop_layer_onto_row(1, "M"_key);
  EXPECT_EQ(ctx_->editor_manager->undo_depth(), depth);
}

TEST_F(HierarchyWindowTest, DeleteLayerFromTheContextMenuIsUndoableAndTakesItsObjectsAlong) {
  add_layers();
  select_row(1); // M
  click_create();  // an object in the selected layer? (creates under the active layer)
  deselect();
  refresh_tree();
  const size_t rows_before = table_row_count();
  row_menu(1, "delete_layer");
  EXPECT_LT(table_row_count(), rows_before);
  EXPECT_EQ(genie::resolve_layer(*ctx_, "Demo"_key, "M"_key), nullptr);
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  refresh_tree();
  EXPECT_EQ(table_row_count(), rows_before);
  EXPECT_NE(genie::resolve_layer(*ctx_, "Demo"_key, "M"_key), nullptr);
}

TEST_F(HierarchyWindowTest, SketchLayerRowsOfferNoCreateChildAndObjectsNeverLandInThem) {
  add_layers();
  // The context menu of the sketch row has Rename/Delete, no "create" sub menu.
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.tree.rows.2.menu.delete_layer"));
  EXPECT_FALSE(ctx_->ui_objects.count(root_ + ".vbox.tree.rows.2.menu.create"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.tree.rows.0.menu.create"));
  // Create with the sketch layer selected lands in a game layer instead.
  select_row(2);
  click_create();
  auto scene = ctx_->scene_manager->find("Demo"_key);
  size_t in_sketch = 0, in_game = 0;
  scene->for_each_layer_ordered([&](bison::key_t, genie::layer& l) {
    l.for_each_descendant([&](genie::object&) { (dynamic_cast<genie::sketch_layer*>(&l) ? in_sketch : in_game)++; });
  });
  EXPECT_EQ(in_sketch, 0u);
  EXPECT_EQ(in_game, 1u);
}

TEST_F(HierarchyWindowTest, DroppingAnObjectOnASketchRowIsRefused) {
  click_create();
  const auto selected = ctx_->editor_manager->selected_objects();
  ASSERT_EQ(selected.size(), 1u);
  add_layers();
  const size_t depth = ctx_->editor_manager->undo_depth();
  drop_onto_row(3, selected[0].object_id); // rows: L, the object, M, the sketch layer
  EXPECT_EQ(ctx_->editor_manager->undo_depth(), depth);
  size_t in_sketch = 0;
  ctx_->scene_manager->find("Demo"_key)->for_each_layer_ordered([&](bison::key_t, genie::layer& l) {
    if (dynamic_cast<genie::sketch_layer*>(&l))
      l.for_each_descendant([&](genie::object&) { ++in_sketch; });
  });
  EXPECT_EQ(in_sketch, 0u);
}

// ── Agent info (spec/31) ─────────────────────────────────────────────────────

TEST_F(HierarchyWindowTest, ObjectsWithAgentInfoShowADescriptionTooltipAndAReadOnlyMarker) {
  click_create();
  auto sel = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(sel);
  auto* obj = genie::resolve_object(*ctx_, *sel);
  ASSERT_NE(obj, nullptr);
  auto info = dynamic::instantiate<genie::agent_info_component>("genie"_key, "AgentInfoComponent"_key);
  (*info)["description"_key] = std::string{"The pirate spawn"};
  obj->set_component("AgentInfoComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(info)});
  refresh_tree();
  EXPECT_EQ(row_label(1).find("AI: read-only"), std::string::npos);
  EXPECT_EQ(row_node(1)->get_as<std::string>("tooltip"_key, ""), "The pirate spawn");
  (*info)["agent_access"_key] = "ReadOnly"_key;
  refresh_tree();
  EXPECT_NE(row_label(1).find("[AI: read-only]"), std::string::npos);
  EXPECT_NE(row_node(1)->get_as<std::string>("tooltip"_key, "").find("AI agents cannot change"), std::string::npos);
}

TEST_F(HierarchyWindowTest, DraggingASelectedRowMovesTheWholeSelectionAsOneUndoStep) {
  std::vector<bison::key_t> ids;
  for (int i = 0; i < 3; ++i) {
    click_create();
    ids.push_back(ctx_->editor_manager->current_selection()->object_id);
    deselect();
  }
  ASSERT_EQ(table_row_count(), 4u);
  const genie::object_ref a{"Demo"_key, ids[0]}, b{"Demo"_key, ids[1]}, target{"Demo"_key, ids[2]};
  ctx_->editor_manager->set_selection({a, b});
  const size_t depth = ctx_->editor_manager->undo_depth();

  // Rows are listed by sibling order: find the target's row and nest onto it.
  int32_t target_row = -1;
  for (int32_t i = 1; i < 4; ++i) {
    select_row_with_mods(i, false, false);
    if (*ctx_->editor_manager->current_selection() == target)
      target_row = i;
    ctx_->editor_manager->set_selection({a, b});
  }
  ASSERT_GE(target_row, 0);
  drop_onto_row(target_row, ids[0]);

  auto* parent = genie::resolve_object(*ctx_, target);
  ASSERT_NE(parent, nullptr);
  for (const auto& ref : {a, b}) {
    auto* child = genie::resolve_object(*ctx_, ref);
    ASSERT_NE(child, nullptr);
    auto ud = std::dynamic_pointer_cast<genie::object_parent>(child->getUserdata());
    ASSERT_NE(ud, nullptr);
    EXPECT_EQ(ud->parent, parent);
  }
  EXPECT_EQ(ctx_->editor_manager->undo_depth(), depth + 1);
}

// spec/43_persistence section 8: in play mode the global tree shows as a
// second, read-only root that can still be selected for the Inspector.
TEST_F(HierarchyWindowTest, PlayModeShowsTheGlobalTreeAsAGlobalsRoot) {
  auto global = ctx_->scene_manager->global_scene();
  ASSERT_TRUE(global);
  genie::layer* globals = nullptr;
  global->for_each_layer_ordered(
      [&](bison::key_t, genie::layer& l) { globals = &l; });
  ASSERT_NE(globals, nullptr);
  auto inv = genie::object::create("Inventory");
  globals->add_object(
      "Inventory"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(inv)});
  global->reindex_objects();
  ctx_->editor_manager->mark_ui_attached();
  ctx_->editor_manager->enter_edit_mode(*ctx_);

  refresh_tree();
  for (size_t i = 0; i < table_row_count(); ++i)
    EXPECT_NE(label_name(i), "Globals") << "edit mode hides the global tree";

  ctx_->editor_manager->play(*ctx_);
  refresh_tree();
  int globals_row = -1, inv_row = -1;
  for (size_t i = 0; i < table_row_count(); ++i) {
    if (label_name(i) == "Globals")
      globals_row = static_cast<int>(i);
    if (label_name(i) == "Inventory")
      inv_row = static_cast<int>(i);
  }
  ASSERT_GE(globals_row, 0);
  ASSERT_GT(inv_row, globals_row);
  EXPECT_TRUE(row_node(static_cast<size_t>(inv_row))
                  ->get_as<std::string>("drag_type"_key, std::string{})
                  .empty())
      << "no structural edits on global rows";
  select_row(inv_row);
  auto sel = ctx_->editor_manager->selected_objects();
  ASSERT_EQ(sel.size(), 1u);
  EXPECT_EQ(sel[0].scene_name, genie::scene_manager::global_key());
  EXPECT_EQ(sel[0].object_id, inv->id());

  ctx_->editor_manager->stop(*ctx_);
  refresh_tree();
  for (size_t i = 0; i < table_row_count(); ++i)
    EXPECT_NE(label_name(i), "Globals");
}

// Rebuilding every row is slow, so a change that leaves the tree's shape
// alone (typing in an Inspector field) keeps the widgets.
TEST_F(HierarchyWindowTest, RefreshKeepsTheRowsUnlessTheTreeChanged) {
  click_create();
  auto node = row_node(1);
  ASSERT_TRUE(node);
  refresh_tree();
  EXPECT_EQ(row_node(1), node);

  select_row(1);
  auto* created = genie::resolve_object(*ctx_, *ctx_->editor_manager->current_selection());
  refresh_tree();
  node = row_node(1); // selecting marks the row, which rebuilds once
  ASSERT_TRUE(created);
  (*created)["name"_key] = std::string{"Renamed"};
  refresh_tree();
  EXPECT_EQ(row_node(1), node);
  EXPECT_EQ(label_name(1), "Renamed");

  click_create();
  EXPECT_EQ(table_row_count(), 3u);
}
