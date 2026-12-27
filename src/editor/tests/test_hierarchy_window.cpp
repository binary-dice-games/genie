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

  // One TreeNode per object of the active layer at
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

  // A right click on a row: its menu asks for its items.
  void open_menu(int32_t idx) {
    fire("vbox.tree.rows." + std::to_string(idx) + ".menu", "opening"_key);
  }

  /// Menu items in the tree, whatever row they belong to.
  size_t menu_item_count() const {
    size_t n = 0;
    for (const auto& [path, elem] : ctx_->ui_objects)
      n += path.rfind(root_ + ".vbox.tree.rows.", 0) == 0 && elem && elem->class_key() == "MenuItem"_key;
    return n;
  }

  // Context-menu action on a row ("rename", "duplicate", "delete", "frame").
  void row_menu(int32_t idx, const std::string& item) {
    open_menu(idx);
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

  /// An Assets-panel tile dropped on the widget at @p path.
  void drop_asset(const std::string& path, const std::string& tile, float rel_y = 0.5f) {
    dynamic payload;
    payload["rel_y"_key] = rel_y;
    payload["type"_key] = std::string{"GenieAsset"};
    payload["payload"_key] = tile;
    auto h = ctx_->top_level_handlers.find(root_);
    ASSERT_NE(h, ctx_->top_level_handlers.end());
    h->second->on_event(widget_id(path), "dropped"_key, std::move(payload));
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

  /// Makes @p key the active layer, as a click in the Layers panel does.
  void activate_layer(bison::key_t key) {
    ctx_->editor_manager->select_layer("Demo"_key, key);
    server_->pump_editor_events();
  }

  /// The text shown in place of rows, or "".
  std::string hint() const {
    auto it = ctx_->ui_objects.find(root_ + ".vbox.tree.hint");
    return it != ctx_->ui_objects.end() ? it->second->get_as<std::string>("text"_key, std::string{}) : std::string{};
  }
  std::string search_hint() const {
    return ctx_->ui_objects.at(root_ + ".vbox.toolbar.search")->get_as<std::string>("hint"_key, std::string{});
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
  EXPECT_EQ(table_row_count(), 0u);
  EXPECT_EQ(hint(), "No objects in this layer");
}

// A dynamically stamped node must be a real wish::ui_tree_node, not a
// type-sliced plain ui_element: wish's render_tree_node() static_casts the
// node to that subclass and reads members off it.
TEST_F(HierarchyWindowTest, StampedRowsAreTheirRealConcreteTypes) {
  click_create();
  auto node = row_node(0);
  ASSERT_TRUE(node);
  EXPECT_NE(dynamic_cast<wish::ui_tree_node*>(node.get()), nullptr);
}

TEST_F(HierarchyWindowTest, ObjectNodesShowTheirClassOrComponentIcon) {
  click_create();
  auto node = row_node(0);
  ASSERT_TRUE(node);
  EXPECT_EQ(node->get_as<std::string>("icon"_key, std::string{}), genie::genie_icon("object"));
  EXPECT_TRUE(node->get_as<bool>("open_on_arrow"_key, false));
  EXPECT_EQ(node->get_as<std::string>("drag_type"_key, std::string{}), "HierarchyObject");
}

// ── Create ────────────────────────────────────────────────────────────────────

TEST_F(HierarchyWindowTest, CreateWithNoSelectionAddsATopLevelObjectUnderTheFirstLayer) {
  click_create();
  EXPECT_EQ(table_row_count(), 1u);
}

TEST_F(HierarchyWindowTest, CreateUnderASelectedObjectNestsTheNewObject) {
  click_create();
  ASSERT_EQ(table_row_count(), 1u);

  select_row(0);
  click_create();
  ASSERT_EQ(table_row_count(), 2u);

  // Row 1 (the nested child) is a child TreeNode of row 0's node.
  auto parent = row_node(0);
  auto child = row_node(1);
  ASSERT_TRUE(parent && child);
  bool nested = false;
  parent->for_each_child_ordered([&](bison::key_t, wish::ui_element& e) { nested = nested || &e == child.get(); });
  EXPECT_TRUE(nested);
  EXPECT_FALSE(parent->get_as<bool>("leaf"_key, true));
}

// ── Remove ────────────────────────────────────────────────────────────────────

TEST_F(HierarchyWindowTest, RemoveDeletesTheSelectedObjectAndItsSubtree) {
  click_create();
  select_row(0);
  click_create(); // nested child
  ASSERT_EQ(table_row_count(), 2u);

  select_row(0); // re-select the top-level object (owns the nested child)
  row_menu(0, "delete");
  EXPECT_EQ(table_row_count(), 0u);
}

TEST_F(HierarchyWindowTest, ContextMenuOnAnUnselectedRowSelectsItFirst) {
  click_create();
  deselect();
  click_create();
  deselect();
  select_row(0);
  row_menu(1, "delete"); // acts on row 1 (selected first), not on row 0
  EXPECT_EQ(table_row_count(), 1u);
  EXPECT_EQ(row_label(0), "Empty");
}

TEST_F(HierarchyWindowTest, ContextMenuDuplicateAndCreateChild) {
  click_create();
  row_menu(0, "duplicate");
  ASSERT_EQ(table_row_count(), 2u);
  EXPECT_TRUE(row_label(0) == "Empty (1)" || row_label(1) == "Empty (1)");
  select_row(0); // whichever: create a child under row 0
  row_menu(0, "create.c0.i0");
  ASSERT_EQ(table_row_count(), 3u);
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
  select_row(0);
  row_menu(0, "add_occluder");
  ASSERT_NE(obj->find_component("OccluderComponent"_key), nullptr);
  EXPECT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_EQ(obj->find_component("OccluderComponent"_key), nullptr);
}

TEST_F(HierarchyWindowTest, DoubleClickRequestsFrameAndRenameRequestsFocus) {
  click_create();
  auto frames = ctx_->editor_manager->frame_requests();
  fire("vbox.tree.rows.0", "activated"_key);
  EXPECT_EQ(ctx_->editor_manager->frame_requests(), frames + 1);
  auto renames = ctx_->editor_manager->rename_requests();
  row_menu(0, "rename");
  EXPECT_EQ(ctx_->editor_manager->rename_requests(), renames + 1);
}

TEST_F(HierarchyWindowTest, SearchShowsMatchesWithTheirAncestors) {
  click_create();
  select_row(0);
  click_create(); // nested under row 0
  deselect();
  click_create(); // top-level sibling
  ASSERT_EQ(table_row_count(), 3u);
  // Rename the nested one so it alone matches.
  auto nested = genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, ctx_->editor_manager->current_selection()->object_id});
  ASSERT_NE(nested, nullptr);
  (*nested)["name"_key] = std::string{"Needle"};
  dynamic payload;
  payload["value"_key] = std::string{"needle"};
  fire("vbox.toolbar.search", "changed"_key, std::move(payload));
  // The matching object (the top-level one created last).
  EXPECT_EQ(table_row_count(), 1u);
  fire("vbox.toolbar.search", "changed"_key, [] {
    dynamic p;
    p["value"_key] = std::string{};
    return p;
  }());
  EXPECT_EQ(table_row_count(), 3u);
}

// ── Expand/collapse via the arrow ("toggled") ───────────────────────────────

TEST_F(HierarchyWindowTest, ToggledCollapseSurvivesRebuildsUntilTheChildIsSelected) {
  click_create();
  select_row(0);
  click_create();
  ASSERT_EQ(table_row_count(), 2u);
  deselect();

  toggle_row(0, false); // collapse the parent object
  server_->pump_editor_events(); // any rebuild keeps it collapsed
  ASSERT_TRUE(row_node(0));
  EXPECT_FALSE(row_node(0)->get_as<bool>("open"_key, true));

  select_row(1); // selecting the hidden child reveals it
  EXPECT_TRUE(row_node(0)->get_as<bool>("open"_key, false));
}

// ── Undo/redo integration (through editor_manager, driven by the UI) ────────

TEST_F(HierarchyWindowTest, CreateGoesThroughEditorManagersUndoStack) {
  EXPECT_FALSE(ctx_->editor_manager->can_undo());
  click_create();
  EXPECT_TRUE(ctx_->editor_manager->can_undo());
}

TEST_F(HierarchyWindowTest, UndoingACreateAndThenPumpingDispatchRefreshesTheRowList) {
  click_create();
  ASSERT_EQ(table_row_count(), 1u);

  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  // undo() only enqueues "on_editor_scene_changed" (editor_manager never
  // dispatches synchronously) -- this window's row list only refreshes once
  // its own on_event() next runs and drains it (a documented limitation:
  // nothing else currently triggers a dispatch() -- see hierarchy_window's
  // class doc comment). An out-of-range row_selected is a clean way to
  // reach the end of on_event() with no side effect of its own.
  server_->pump_editor_events();
  EXPECT_EQ(table_row_count(), 0u);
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
  click_create(); // row 0, selected via its own on_event()-driven dispatch
  ASSERT_EQ(table_row_count(), 1u);

  auto it = ctx_->ui_objects.find(root_ + ".vbox.tree.rows.0");
  ASSERT_NE(it, ctx_->ui_objects.end());
  EXPECT_TRUE((*it->second)["selected"_key].as<bool>());

  // Clear the selection directly through editor_manager -- enqueues
  // "on_editor_select_object" but dispatches nothing.
  ctx_->editor_manager->clear_selection();
  it = ctx_->ui_objects.find(root_ + ".vbox.tree.rows.0");
  ASSERT_NE(it, ctx_->ui_objects.end());
  EXPECT_TRUE((*it->second)["selected"_key].as<bool>()); // stale -- not yet delivered

  server_->pump_editor_events();
  it = ctx_->ui_objects.find(root_ + ".vbox.tree.rows.0");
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
  ASSERT_EQ(table_row_count(), 2u); // two top-level siblings

  select_row_with_mods(0, /*ctrl=*/true, /*shift=*/false);
  select_row_with_mods(1, /*ctrl=*/true, /*shift=*/false);
  ASSERT_EQ(ctx_->editor_manager->selected_objects().size(), 2u);

  // A press on a selected row keeps both, so they can be dragged together.
  select_row_with_mods(0, /*ctrl=*/false, /*shift=*/false);
  EXPECT_EQ(ctx_->editor_manager->selected_objects().size(), 2u);
  fire("vbox.tree.rows.0", "activated"_key, dynamic{});
  EXPECT_EQ(ctx_->editor_manager->selected_objects().size(), 1u);
}

TEST_F(HierarchyWindowTest, CtrlClickTogglesARowIntoAndOutOfTheSelection) {
  click_create();
  deselect();
  click_create();
  deselect();
  ASSERT_EQ(table_row_count(), 2u);

  select_row_with_mods(0, /*ctrl=*/false, /*shift=*/false);
  select_row_with_mods(1, /*ctrl=*/true, /*shift=*/false);
  EXPECT_EQ(ctx_->editor_manager->selected_objects().size(), 2u);

  // Ctrl-clicking row 1 again removes it, leaving only row 0.
  select_row_with_mods(1, /*ctrl=*/true, /*shift=*/false);
  auto selected = ctx_->editor_manager->selected_objects();
  ASSERT_EQ(selected.size(), 1u);
}

TEST_F(HierarchyWindowTest, ShiftClickRangeSelectsFromTheAnchorRow) {
  click_create();
  deselect();
  click_create();
  deselect();
  ASSERT_EQ(table_row_count(), 2u); // two top-level objects

  select_row_with_mods(0, /*ctrl=*/false, /*shift=*/false); // anchor = row 0
  select_row_with_mods(1, /*ctrl=*/false, /*shift=*/true); // range-select 0..1
  EXPECT_EQ(ctx_->editor_manager->selected_objects().size(), 2u);
}

// ── Reparenting via drag-and-drop ────────────────────────────────────────────

TEST_F(HierarchyWindowTest, DroppingARowOntoAnotherObjectRowNestsItUnderTarget) {
  click_create(); // A (top-level)
  auto a_id = ctx_->editor_manager->current_selection()->object_id;
  deselect(); // so the next create is also top-level, not nested under A
  click_create(); // B (top-level)
  auto b_id = ctx_->editor_manager->current_selection()->object_id;
  ASSERT_EQ(table_row_count(), 2u);

  // A and B are both top-level siblings of the same layer, so their row
  // order (rows 0 and 1) isn't guaranteed to match creation order -- find
  // out which row is actually A by selecting row 0 and checking what got
  // selected, rather than assuming.
  select_row(0);
  bool row0_is_a = ctx_->editor_manager->current_selection()->object_id.id == a_id.id;
  int32_t a_row = row0_is_a ? 0 : 1;

  // Drag B onto A: B should become a child of A.
  drop_onto_row(a_row, b_id);

  ASSERT_EQ(table_row_count(), 2u); // moved, not removed

  auto* b_obj = genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, b_id});
  ASSERT_NE(b_obj, nullptr);
  auto parent_ud = std::dynamic_pointer_cast<genie::object_parent>(b_obj->getUserdata());
  ASSERT_NE(parent_ud, nullptr);
  auto* a_obj = genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, a_id});
  EXPECT_EQ(parent_ud->parent, a_obj);

  // A is now the layer's only top-level object, so B (its only child) is
  // row 1, a child TreeNode of A's node at row 0.
  auto a_node = row_node(0);
  auto b_node = row_node(1);
  ASSERT_TRUE(a_node && b_node);
  bool nested = false;
  a_node->for_each_child_ordered([&](bison::key_t, wish::ui_element& e) { nested = nested || &e == b_node.get(); });
  EXPECT_TRUE(nested);
}

TEST_F(HierarchyWindowTest, DroppingARowOntoItselfIsANoOp) {
  click_create();
  auto a_id = ctx_->editor_manager->current_selection()->object_id;
  ASSERT_EQ(table_row_count(), 1u);

  bool could_undo_before = ctx_->editor_manager->can_undo();
  drop_onto_row(0, a_id);

  // A self-drop must be rejected before ever constructing a command --
  // no new undo entry, no row-count change.
  EXPECT_EQ(ctx_->editor_manager->can_undo(), could_undo_before);
  EXPECT_EQ(table_row_count(), 1u);
}

TEST_F(HierarchyWindowTest, DroppingARowOntoItsOwnDescendantIsANoOp) {
  click_create(); // row 0: "Parent"
  auto parent_id = ctx_->editor_manager->current_selection()->object_id;
  select_row(0);
  click_create(); // row 1: nested "Child"
  auto child_id = ctx_->editor_manager->current_selection()->object_id;
  ASSERT_EQ(table_row_count(), 2u);

  // Attempt to drop Parent (row 0) onto its own Child (row 1) -- must be
  // rejected; Parent must keep its original (no) parent.
  drop_onto_row(1, parent_id);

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
  ASSERT_EQ(table_row_count(), 2u);

  // A and B are both top-level siblings of the same layer, so their row
  // order (rows 0 and 1) isn't guaranteed to match creation order -- see
  // DroppingARowOntoAnotherObjectRowNestsItUnderTarget's own comment on why.
  select_row(0);
  bool row0_is_a = ctx_->editor_manager->current_selection()->object_id.id == a_id.id;
  int32_t a_row = row0_is_a ? 0 : 1;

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
  click_create(); // row 0
  deselect();
  click_create(); // row 1
  ASSERT_EQ(table_row_count(), 2u);

  select_row_with_mods(0, /*ctrl=*/false, /*shift=*/false);
  select_row_with_mods(1, /*ctrl=*/true, /*shift=*/false);
  ASSERT_EQ(ctx_->editor_manager->selected_objects().size(), 2u);

  row_menu(0, "delete");
  EXPECT_EQ(table_row_count(), 0u);
}

TEST_F(HierarchyWindowTest, RemoveWithAnAncestorAndDescendantBothSelectedRemovesOnce) {
  click_create(); // row 0: Parent
  select_row(0);
  click_create(); // row 1: nested Child
  ASSERT_EQ(table_row_count(), 2u);

  // Select both Parent and its own Child -- removing must not try to
  // resolve Child a second time after Parent's subtree removal already
  // deleted it.
  select_row_with_mods(0, /*ctrl=*/false, /*shift=*/false);
  select_row_with_mods(1, /*ctrl=*/true, /*shift=*/false);
  ASSERT_EQ(ctx_->editor_manager->selected_objects().size(), 2u);

  row_menu(0, "delete");
  EXPECT_EQ(table_row_count(), 0u); // no crash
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
  ASSERT_EQ(table_row_count(), 1u);

  auto selection = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(selection.has_value());
  auto* obj = genie::resolve_object(*ctx_, *selection);
  ASSERT_NE(obj, nullptr);
  EXPECT_NE(dynamic_cast<test_npc_object*>(obj), nullptr);
  EXPECT_EQ(obj->get_as<std::string>("name"_key, std::string{}), "New Test NPC");
}

TEST_F(HierarchyWindowWithSubclassTest, PickingTheBaseObjectEntryStillCreatesAPlainObject) {
  click_create(); // cat0.item0 -- still the plain "Object" entry
  ASSERT_EQ(table_row_count(), 1u);

  auto selection = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(selection.has_value());
  auto* obj = genie::resolve_object(*ctx_, *selection);
  ASSERT_NE(obj, nullptr);
  EXPECT_EQ(dynamic_cast<test_npc_object*>(obj), nullptr);
  EXPECT_EQ(obj->get_as<std::string>("name"_key, std::string{}), "Empty");
}

// ── Sibling reordering (drop on a row's top/bottom edge) ─────────────────────

namespace {
// Names of the rows' objects in tree order.
std::vector<std::string> row_names(genie::context& ctx, const std::string& root, size_t rows) {
  std::vector<std::string> out;
  for (size_t i = 0; i < rows; ++i) {
    auto it = ctx.ui_objects.find(root + ".vbox.tree.rows." + std::to_string(i));
    if (it != ctx.ui_objects.end() && it->second)
      out.push_back(it->second->get_as<std::string>("label"_key, std::string{}));
  }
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
  ASSERT_EQ(table_row_count(), 3u);

  // Drag C (row 2) onto A's (row 0) top edge: order becomes C A B.
  drop_onto_row(0, ids[2], 0.1f);
  auto* c = genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, ids[2]});
  auto* a = genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, ids[0]});
  auto* b = genie::resolve_object(*ctx_, genie::object_ref{"Demo"_key, ids[1]});
  ASSERT_TRUE(a && b && c);
  EXPECT_LT(c->get_as<int32_t>("sibling_order"_key, -1), a->get_as<int32_t>("sibling_order"_key, -1));
  EXPECT_LT(a->get_as<int32_t>("sibling_order"_key, -1), b->get_as<int32_t>("sibling_order"_key, -1));

  // The Hierarchy shows them in that order, still all top-level.
  EXPECT_EQ(row_names(*ctx_, root_, 3), (std::vector<std::string>{"C", "A", "B"}));

  // Undo restores the old order.
  ctx_->editor_manager->undo(*ctx_);
  refresh_tree(); // undo does not rebuild the tree by itself here
  EXPECT_EQ(row_names(*ctx_, root_, 3), (std::vector<std::string>{"A", "B", "C"}));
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
  ASSERT_EQ(table_row_count(), 3u);

  // Drag A onto C's bottom edge: B C A.
  drop_onto_row(2, ids[0], 0.9f);
  EXPECT_EQ(row_names(*ctx_, root_, 3), (std::vector<std::string>{"B", "C", "A"}));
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
  const std::string row = path_of("vbox.tree.rows.0");
  ASSERT_FALSE(row.empty());
  refresh_tree();
  EXPECT_EQ(path_of("vbox.tree.rows.0"), row);
}


// ── The active layer (picked in the Layers panel) ───────────────────────────

TEST_F(HierarchyWindowTest, OnlyTheActiveLayersObjectsAreListed) {
  add_layers();
  click_create(); // in L, the default active layer
  const auto in_l = *ctx_->editor_manager->current_selection();
  EXPECT_EQ(table_row_count(), 1u);
  EXPECT_EQ(search_hint(), "Search L");

  activate_layer("M"_key);
  EXPECT_EQ(table_row_count(), 0u);
  EXPECT_EQ(hint(), "No objects in this layer");
  EXPECT_EQ(search_hint(), "Search M");
  click_create();
  click_create(); // a child of the first
  EXPECT_EQ(table_row_count(), 2u);
  EXPECT_EQ(genie::locate_object(*ctx_, *ctx_->editor_manager->current_selection())->layer_key.id, "M"_key.id);

  // Selecting an object elsewhere (the Scene view) shows its layer.
  ctx_->editor_manager->select(in_l);
  server_->pump_editor_events();
  EXPECT_EQ(table_row_count(), 1u);
  EXPECT_TRUE(row_node(0)->get_as<bool>("selected"_key, false));
}

TEST_F(HierarchyWindowTest, ASketchLayerShowsNoObjectsAndCreateUsesAGameLayer) {
  add_layers();
  activate_layer("Plan"_key);
  EXPECT_EQ(table_row_count(), 0u);
  EXPECT_EQ(hint(), "Sketch layer: no objects");
  click_create();
  const auto created = ctx_->editor_manager->current_selection();
  ASSERT_TRUE(created);
  EXPECT_EQ(genie::locate_object(*ctx_, *created)->layer_key.id, "L"_key.id);
  EXPECT_EQ(table_row_count(), 1u) << "the list follows the new object";
}

TEST_F(HierarchyWindowTest, DeleteReachesSelectedObjectsOfOtherLayers) {
  add_layers();
  click_create();
  const auto in_l = *ctx_->editor_manager->current_selection();
  activate_layer("M"_key);
  click_create();
  const auto in_m = *ctx_->editor_manager->current_selection();
  ctx_->editor_manager->set_selection({in_l, in_m});
  server_->pump_editor_events();
  row_menu(0, "delete");
  EXPECT_EQ(genie::resolve_object(*ctx_, in_l), nullptr);
  EXPECT_EQ(genie::resolve_object(*ctx_, in_m), nullptr);
}

TEST_F(HierarchyWindowTest, ALockedLayersRowsTakeNoDragDropOrEditingActions) {
  click_create();
  deselect();
  genie::layer* lyr = genie::resolve_layer(*ctx_, "Demo"_key, "L"_key);
  ASSERT_NE(lyr, nullptr);
  (*lyr)["locked"_key] = true;
  refresh_tree();
  EXPECT_TRUE(row_node(0)->get_as<std::string>("drop_type"_key, std::string{}).empty());
  EXPECT_TRUE(row_node(0)->get_as<std::string>("drag_type"_key, std::string{}).empty());
  open_menu(0);
  EXPECT_FALSE(ctx_->ui_objects.count(root_ + ".vbox.tree.rows.0.menu.delete"));
  EXPECT_FALSE(ctx_->ui_objects.count(root_ + ".vbox.tree.rows.0.menu.duplicate"));
  EXPECT_TRUE(ctx_->ui_objects.count(root_ + ".vbox.tree.rows.0.menu.frame"));
  click_create(); // refused
  EXPECT_EQ(table_row_count(), 1u);

  (*lyr)["locked"_key] = false;
  refresh_tree();
  EXPECT_EQ(row_node(0)->get_as<std::string>("drag_type"_key, std::string{}), "HierarchyObject");
}

TEST_F(HierarchyWindowTest, TheEyeButtonTogglesAnObjectUndoably) {
  click_create();
  EXPECT_FALSE(ctx_->ui_objects.count(root_ + ".vbox.tree.rows.0.lock"));
  const auto icon = [&] {
    return ctx_->ui_objects[root_ + ".vbox.tree.rows.0.visible"]->get_as<std::string>("icon"_key, std::string{});
  };
  EXPECT_EQ(icon(), genie::wish_icon("visibility"));
  fire("vbox.tree.rows.0.visible", "clicked"_key);
  EXPECT_EQ(icon(), genie::wish_icon("visibility_off"));
  auto* obj = genie::resolve_object(*ctx_, *ctx_->editor_manager->current_selection());
  ASSERT_NE(obj, nullptr);
  EXPECT_FALSE(obj->visible());
  ASSERT_TRUE(ctx_->editor_manager->undo(*ctx_));
  EXPECT_TRUE(obj->visible());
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
  EXPECT_EQ(row_label(0).find("AI: read-only"), std::string::npos);
  EXPECT_EQ(row_node(0)->get_as<std::string>("tooltip"_key, ""), "The pirate spawn");
  (*info)["agent_access"_key] = "ReadOnly"_key;
  refresh_tree();
  EXPECT_NE(row_label(0).find("[AI: read-only]"), std::string::npos);
  EXPECT_NE(row_node(0)->get_as<std::string>("tooltip"_key, "").find("AI agents cannot change"), std::string::npos);
}

TEST_F(HierarchyWindowTest, DraggingASelectedRowMovesTheWholeSelectionAsOneUndoStep) {
  std::vector<bison::key_t> ids;
  for (int i = 0; i < 3; ++i) {
    click_create();
    ids.push_back(ctx_->editor_manager->current_selection()->object_id);
    deselect();
  }
  ASSERT_EQ(table_row_count(), 3u);
  const genie::object_ref a{"Demo"_key, ids[0]}, b{"Demo"_key, ids[1]}, target{"Demo"_key, ids[2]};
  ctx_->editor_manager->set_selection({a, b});
  const size_t depth = ctx_->editor_manager->undo_depth();

  // Rows are listed by sibling order: find the target's row and nest onto it.
  int32_t target_row = -1;
  for (int32_t i = 0; i < 3; ++i) {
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
  auto node = row_node(0);
  ASSERT_TRUE(node);
  refresh_tree();
  EXPECT_EQ(row_node(0), node);

  select_row(0);
  auto* created = genie::resolve_object(*ctx_, *ctx_->editor_manager->current_selection());
  refresh_tree();
  ASSERT_TRUE(created);
  (*created)["name"_key] = std::string{"Renamed"};
  refresh_tree();
  EXPECT_EQ(row_node(0), node);
  EXPECT_EQ(label_name(0), "Renamed");

  click_create();
  EXPECT_EQ(table_row_count(), 2u);
}

// Clicking through the rows of a large scene must not rebuild them.
TEST_F(HierarchyWindowTest, SelectingKeepsTheRowsAndMarksThem) {
  for (int i = 0; i < 3; ++i) {
    deselect();
    click_create();
  }
  server_->pump_editor_events();
  const wish::ui_element_ptr nodes[] = {row_node(0), row_node(1), row_node(2)};
  auto selected = [&](size_t i) { return nodes[i]->get_as<bool>("selected"_key, false); };
  select_row(1);
  server_->pump_editor_events();
  EXPECT_FALSE(selected(0));
  EXPECT_TRUE(selected(1));
  EXPECT_FALSE(selected(2));
  select_row_with_mods(2, true, false);
  server_->pump_editor_events();
  EXPECT_TRUE(selected(1));
  EXPECT_TRUE(selected(2));
  ctx_->editor_manager->clear_selection();
  server_->pump_editor_events();
  EXPECT_FALSE(selected(1) || selected(2));
  for (size_t i = 0; i < 3; ++i)
    EXPECT_EQ(row_node(i), nodes[i]);
}

TEST_F(HierarchyWindowTest, ContextMenusAreFilledOneAtATimeWhenAsked) {
  for (int i = 0; i < 3; ++i) {
    deselect();
    click_create();
  }
  EXPECT_EQ(menu_item_count(), 0u);
  open_menu(0);
  const size_t one = menu_item_count();
  EXPECT_GT(one, 3u);
  open_menu(2);
  EXPECT_EQ(menu_item_count(), one);
  EXPECT_FALSE(ctx_->ui_objects.count(root_ + ".vbox.tree.rows.0.menu.delete"));
  EXPECT_FALSE(ctx_->ui_objects.at(root_ + ".vbox.tree.rows.0.menu")->has_children());
  EXPECT_TRUE(ctx_->ui_objects.at(root_ + ".vbox.tree.rows.2.menu")->has_children());

  // The tree being rebuilt under an open menu does not empty it.
  deselect();
  click_create();
  EXPECT_EQ(table_row_count(), 4u);
  EXPECT_EQ(menu_item_count(), one);
}

// ── Asset drops (asset_drop.hpp) ─────────────────────────────────────────────

TEST_F(HierarchyWindowTest, AnAssetDroppedBelowTheRowsOrOnOneCreatesAnObject) {
  auto* em = ctx_->editor_manager.get();
  drop_asset("vbox.tree", "SoundAsset|sfx/hit.wav");
  const auto top = em->current_selection();
  ASSERT_TRUE(top) << "the new object is selected";
  auto* first = genie::resolve_object(*ctx_, *top);
  ASSERT_NE(first, nullptr);
  EXPECT_NE(first->find_component("AudioSourceComponent"_key), nullptr);

  drop_asset("vbox.tree.rows.0", "AtlasImage|art.atlas#hero"); // nests under the row
  const auto nested = em->current_selection();
  ASSERT_TRUE(nested);
  const auto location = genie::locate_object(*ctx_, *nested);
  ASSERT_TRUE(location);
  EXPECT_TRUE(location->parent_object);

  EXPECT_TRUE(em->undo(*ctx_));
  EXPECT_EQ(genie::resolve_object(*ctx_, *nested), nullptr);
  EXPECT_NE(genie::resolve_object(*ctx_, *top), nullptr) << "one drop, one undo step";
}

