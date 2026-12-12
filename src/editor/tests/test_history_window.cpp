// MIT License © 2026 Binary Dice Games
// The editor's History panel (spec/29_undo_history/DESIGN.md section 4).

#include <gtest/gtest.h>

#include "src/editor/editor_command.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/history_window.hpp"
#include "src/editor/scene_path.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <ui/ui_element.hpp>

#include "src/rmi/rmi.hpp"

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace bdg::bison;
using namespace bdg::bison::rmi;

namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace bison = bdg::bison;
namespace test = bdg::genie::test;

namespace {

// A HistoryWindow instantiated over RMI against a headless genie::server,
// over a "Demo" scene with one layer "L".
class HistoryWindowTest : public test::GenieSessionTest {
  using proxy_t = bison::rmi::proxy::dynamic;

 protected:
  void SetUp() override {
    test::GenieSessionTest::SetUp();
    auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    s->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    s->save("scene.bin", ctx_->resource_dir);
    ctx_->scene_manager->load("scene.bin", "Demo"_key);
    proxy_.emplace(client_->instantiate("genie"_key, "HistoryWindow"_key).get());
    ASSERT_TRUE(proxy_->valid());
    root_ = test::find_form_root(ctx_->ui_objects);
    ASSERT_FALSE(root_.empty());
  }
  void TearDown() override {
    proxy_.reset();
    test::GenieSessionTest::TearDown();
  }

  genie::editor_manager& em() {
    return *ctx_->editor_manager;
  }

  genie::object_ref create(const std::string& name) {
    auto cmd = std::make_unique<genie::create_object_command>("Demo"_key, "L"_key, std::nullopt,
                                                              bison::key_t{("k_" + name).c_str()}, name);
    auto* raw = cmd.get();
    em().execute(*ctx_, std::move(cmd));
    return genie::object_ref{"Demo"_key, raw->created_id()};
  }

  void rename(const genie::object_ref& ref, const std::string& name) {
    dynamic v;
    v["name"_key] = name;
    em().execute(*ctx_, std::make_unique<genie::set_field_command>(ref, "name"_key, std::move(v)));
  }

  /// Runs the server's editor event pump, which delivers the history
  /// channel in the real app.
  void pump() {
    server_->pump_editor_events();
  }

  wish::ui_element_ptr element(const std::string& path) const {
    auto it = ctx_->ui_objects.find(root_ + "." + path);
    return it == ctx_->ui_objects.end() ? wish::ui_element_ptr{} : it->second;
  }

  bison::key_t widget_id(const std::string& path) const {
    auto e = element(path);
    return e ? (*e)["__wish_id"_key].as<bison::key_t>() : bison::key_t{};
  }

  void fire_id(bison::key_t id, bison::key_t event_name, dynamic payload = dynamic{}) {
    auto h = ctx_->top_level_handlers.find(root_);
    ASSERT_NE(h, ctx_->top_level_handlers.end());
    h->second->on_event(id, event_name, std::move(payload));
  }

  void fire(const std::string& path, bison::key_t event_name, dynamic payload = dynamic{}) {
    fire_id(widget_id(path), event_name, std::move(payload));
  }

  void click_row(size_t index) {
    dynamic payload;
    payload["index"_key] = static_cast<int32_t>(index);
    fire("vbox.table", "row_selected"_key, std::move(payload));
  }

  struct shown_row {
    std::string text;
    bool selected;
    std::string text_color;
    std::string background;
  };

  /// The rows shown, top to bottom.
  std::vector<shown_row> rows() const {
    std::vector<shown_row> out;
    for (size_t i = 0;; ++i) {
      auto row = element("vbox.table.r" + std::to_string(i));
      auto text = element("vbox.table.r" + std::to_string(i) + ".text");
      if (!row || !text)
        break;
      out.push_back(shown_row{text->get_as<std::string>("text"_key, ""), row->get_as<bool>("current"_key, false),
                              text->get_as<std::string>("text_color"_key, ""),
                              row->get_as<std::string>("background_color"_key, "")});
    }
    return out;
  }

  std::vector<std::string> texts() const {
    std::vector<std::string> out;
    for (auto& r : rows())
      out.push_back(r.text);
    return out;
  }

  std::optional<proxy_t> proxy_;
  std::string root_;
};

} // namespace

// ── Rows ─────────────────────────────────────────────────────────────────────

TEST_F(HistoryWindowTest, EmptyShowsOnlyInitialStateSelected) {
  auto r = rows();
  ASSERT_EQ(r.size(), 1u);
  EXPECT_EQ(r[0].text, "Initial state");
  EXPECT_TRUE(r[0].selected);
}

TEST_F(HistoryWindowTest, RowsNewestFirstWithOneSelectedAndRedoGrayed) {
  create("A");
  create("B");
  create("C");
  em().undo(*ctx_);
  pump();
  auto r = rows();
  ASSERT_EQ(r.size(), 4u);
  EXPECT_EQ(texts(), (std::vector<std::string>{"Create \"C\"", "Create \"B\"", "Create \"A\"", "Initial state"}));
  EXPECT_EQ(std::count_if(r.begin(), r.end(), [](const shown_row& x) { return x.selected; }), 1);
  EXPECT_TRUE(r[1].selected); // last applied
  EXPECT_EQ(r[1].background, genie::history_window::kCurrentRowColor);
  EXPECT_TRUE(r[0].background.empty());
  EXPECT_EQ(r[0].text_color, genie::history_window::kRedoTextColor);
  EXPECT_TRUE(r[1].text_color.empty());
  EXPECT_TRUE(r[2].text_color.empty());
}

TEST_F(HistoryWindowTest, RebuildsOnlyWhenSerialChanged) {
  create("A");
  pump();
  auto before = element("vbox.table.r0");
  pump(); // nothing changed: same row elements
  EXPECT_EQ(element("vbox.table.r0").get(), before.get());
}

// ── Clicking ─────────────────────────────────────────────────────────────────

TEST_F(HistoryWindowTest, ClickRowJumpsAndInitialStateUndoesAll) {
  auto ref = create("A");
  rename(ref, "B");
  rename(ref, "C");
  pump();
  click_row(1); // "Rename A to B": state after it
  EXPECT_EQ(em().undo_depth(), 2u);
  pump();
  click_row(0); // the redo row on top
  EXPECT_EQ(em().undo_depth(), 3u);
  pump();
  click_row(3); // "Initial state"
  EXPECT_EQ(em().undo_depth(), 0u);
}

TEST_F(HistoryWindowTest, StaleClickIsIgnoredAndRebuilds) {
  create("A");
  pump();
  create("B"); // the panel has not seen this yet
  click_row(1); // was "Initial state" in the stale rows
  EXPECT_EQ(em().undo_depth(), 2u);
  EXPECT_EQ(texts().front(), "Create \"B\"");
}

TEST_F(HistoryWindowTest, GroupTooltipListsChildren) {
  ASSERT_TRUE(em().begin_group("AI: two objects"));
  create("A");
  create("B");
  em().end_group();
  pump();
  auto row = element("vbox.table.r0");
  ASSERT_TRUE(row);
  const std::string tip = row->get_as<std::string>("tooltip"_key, "");
  EXPECT_NE(tip.find("Create \"A\""), std::string::npos);
  EXPECT_NE(tip.find("Create \"B\""), std::string::npos);
}

TEST_F(HistoryWindowTest, ToolbarUndoRedo) {
  create("A");
  pump();
  fire("vbox.toolbar.undo", "clicked"_key);
  EXPECT_EQ(em().undo_depth(), 0u);
  fire("vbox.toolbar.redo", "clicked"_key);
  EXPECT_EQ(em().undo_depth(), 1u);
}

// ── Save rows ────────────────────────────────────────────────────────────────

TEST_F(HistoryWindowTest, SaveRowSitsAboveItsCommandWithABackgroundBand) {
  auto ref = create("A");
  em().mark_saved("Demo"_key, "scenes/level1.scene");
  rename(ref, "B");
  pump();
  auto r = rows();
  ASSERT_EQ(r.size(), 4u);
  EXPECT_EQ(r[0].text, "Rename \"A\" to \"B\"");
  EXPECT_EQ(r[1].text, "Saved \"level1.scene\"");
  EXPECT_EQ(r[2].text, "Create \"A\"");
  EXPECT_EQ(r[1].background, genie::history_window::kSaveRowTint);
  EXPECT_EQ(r[1].text_color, genie::history_window::kSaveTextColor);
  EXPECT_EQ(r[0].background, genie::history_window::kCurrentRowColor); // current
  EXPECT_TRUE(r[2].background.empty());
}

TEST_F(HistoryWindowTest, SaveRowAboveCurrentIsFainter) {
  auto ref = create("A");
  rename(ref, "B");
  em().mark_saved("Demo"_key, "scenes/b.scene");
  em().undo(*ctx_);
  pump();
  auto r = rows();
  ASSERT_GE(r.size(), 2u);
  EXPECT_EQ(r[0].text, "Saved \"b.scene\"");
  EXPECT_EQ(r[0].background, genie::history_window::kSaveRowTintRedo);
  EXPECT_EQ(r[0].text_color, genie::history_window::kRedoTextColor);
}

TEST_F(HistoryWindowTest, ClickSaveRowJumpsToThePoint) {
  auto ref = create("A");
  rename(ref, "Saved");
  em().mark_saved("Demo"_key, "scenes/a.scene");
  rename(ref, "Later");
  rename(ref, "Latest");
  pump();
  ASSERT_EQ(texts()[2], "Saved \"a.scene\"");
  click_row(2);
  EXPECT_EQ(em().undo_depth(), 2u);
  EXPECT_EQ(genie::resolve_object(*ctx_, ref)->get_as<std::string>("name"_key, ""), "Saved");
}

TEST_F(HistoryWindowTest, OpenedFileIsTheBottomRow) {
  em().mark_saved("Demo"_key, "scenes/level1.scene", /*opened=*/true);
  pump();
  auto r = rows();
  ASSERT_EQ(r.size(), 1u);
  EXPECT_EQ(r[0].text, "Opened \"level1.scene\"");
  EXPECT_TRUE(r[0].selected);
  EXPECT_EQ(r[0].background, genie::history_window::kSaveRowTint);
}

TEST_F(HistoryWindowTest, StatusShowsSavedAndUnsaved) {
  auto ref = create("A");
  em().mark_saved("Demo"_key, "scenes/a.scene");
  pump();
  EXPECT_NE(element("vbox.toolbar.status")->get_as<std::string>("text"_key, "").find("saved"), std::string::npos);
  EXPECT_EQ(element("vbox.toolbar.status")->get_as<std::string>("text"_key, "").find("unsaved"), std::string::npos);
  rename(ref, "B");
  pump();
  EXPECT_NE(element("vbox.toolbar.status")->get_as<std::string>("text"_key, "").find("unsaved"), std::string::npos);
}

// ── Collapse and clear ───────────────────────────────────────────────────────

TEST_F(HistoryWindowTest, ContextCollapseAsksThenCutsHistoryWithoutMovingTheScene) {
  auto ref = create("A");
  rename(ref, "B");
  rename(ref, "C");
  pump();
  // Row 1 is "Rename A to B" (index 1): discard index 0.
  auto item = widget_id("vbox.table.r1.menu.collapse");
  ASSERT_NE(item.id, 0u);
  fire_id(item, "clicked"_key);
  EXPECT_TRUE(element("vbox.confirm")->get_as<bool>("visible"_key, false));
  EXPECT_EQ(em().history(10).total, 3u); // nothing happens before confirming
  fire("vbox.confirm.ok", "clicked"_key);
  EXPECT_EQ(em().history(10).total, 2u);
  EXPECT_EQ(em().undo_depth(), 2u);
  EXPECT_EQ(genie::resolve_object(*ctx_, ref)->get_as<std::string>("name"_key, ""), "C");
}

TEST_F(HistoryWindowTest, ToolbarCollapseKeepsTheCurrentCommand) {
  auto ref = create("A");
  rename(ref, "B");
  rename(ref, "C");
  pump();
  fire("vbox.toolbar.collapse", "clicked"_key);
  fire("vbox.confirm.ok", "clicked"_key);
  EXPECT_EQ(em().history(10).total, 1u);
  EXPECT_EQ(em().undo_description(), "Rename \"B\" to \"C\"");
}

TEST_F(HistoryWindowTest, CancelKeepsTheHistory) {
  auto ref = create("A");
  rename(ref, "B");
  pump();
  fire("vbox.toolbar.clear", "clicked"_key);
  fire("vbox.confirm.cancel", "clicked"_key);
  EXPECT_FALSE(element("vbox.confirm")->get_as<bool>("visible"_key, true));
  EXPECT_EQ(em().history(10).total, 2u);
  fire("vbox.toolbar.clear", "clicked"_key);
  fire("vbox.confirm.ok", "clicked"_key);
  EXPECT_EQ(em().history(10).total, 0u);
}

TEST_F(HistoryWindowTest, NoCollapseOnRedoRowsOrTheBottomRow) {
  auto ref = create("A");
  rename(ref, "B");
  em().undo(*ctx_);
  pump();
  EXPECT_EQ(widget_id("vbox.table.r0.menu.collapse").id, 0u); // redo row
  EXPECT_EQ(widget_id("vbox.table.r2.menu.collapse").id, 0u); // initial state
}
