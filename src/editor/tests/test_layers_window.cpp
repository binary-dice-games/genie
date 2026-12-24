// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/editor/editor_icons.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/layers_window.hpp"
#include "src/editor/scene_edits.hpp"
#include "src/editor/scene_path.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sketch_layer.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include "src/rmi/rmi.hpp"

#include <ui/ui_element.hpp>

#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace bison = bdg::bison;
namespace test = bdg::genie::test;

namespace {

// A "Demo" scene with game layers "L" (objects A > Child, and B) and "M"
// (empty) and a sketch layer "Plan", shown by a LayersWindow.
class LayersWindowTest : public test::GenieSessionTest {
 protected:
  void SetUp() override {
    test::GenieSessionTest::SetUp();
    for (const char* name : {"Demo", "L", "M"})
      bison::register_key_name(bison::hash(name), name);
    auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    int32_t order = 0;
    for (const char* name : {"L", "M"}) {
      auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
      (*lyr)["order"_key] = order++;
      s->add_layer(bison::key_t{name}, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    }
    s->save("scene.bin", ctx_->resource_dir);
    ctx_->scene_manager->load("scene.bin", "Demo"_key);
    (*genie::create_sketch_layer(scene(), "Plan"))["order"_key] = order;
    scene().refresh_layers_order();

    auto a = genie::object::create("A");
    auto child = genie::object::create("Child");
    auto b = genie::object::create("B");
    a_ = {"Demo"_key, a->id()};
    child_ = {"Demo"_key, child->id()};
    b_ = {"Demo"_key, b->id()};
    a->add_child("Child"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(child)});
    layer("L"_key).add_object("A"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(a)});
    layer("L"_key).add_object("B"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(b)});
    scene().reindex_objects();

    proxy_.emplace(client_->instantiate("genie"_key, "LayersWindow"_key).get());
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

  genie::scene& scene() { return *ctx_->scene_manager->find("Demo"_key); }
  genie::layer& layer(bison::key_t key) { return *genie::resolve_layer(*ctx_, "Demo"_key, key); }
  genie::editor_manager& em() { return *ctx_->editor_manager; }

  wish::ui_element_ptr element(const std::string& path) const {
    auto it = ctx_->ui_objects.find(root_ + "." + path);
    return it != ctx_->ui_objects.end() ? it->second : wish::ui_element_ptr{};
  }
  static std::string row(size_t i) { return "vbox.list.rows." + std::to_string(i); }
  std::string text(const std::string& path, bison::key_t field) const {
    auto e = element(path);
    return e ? e->get_as<std::string>(field, std::string{}) : std::string{};
  }
  bool flag(const std::string& path, bison::key_t field) const {
    auto e = element(path);
    return e && e->get_as<bool>(field, false);
  }
  std::vector<std::string> labels() const {
    std::vector<std::string> out;
    for (size_t i = 0; element(row(i)); ++i)
      out.push_back(text(row(i), "label"_key));
    return out;
  }

  void fire(const std::string& path, bison::key_t event_name = "clicked"_key, dynamic payload = dynamic{}) {
    auto e = element(path);
    ASSERT_TRUE(e) << path;
    auto h = ctx_->top_level_handlers.find(root_);
    ASSERT_NE(h, ctx_->top_level_handlers.end());
    h->second->on_event((*e)["__wish_id"_key].as<bison::key_t>(), event_name, std::move(payload));
  }
  void drop(size_t target_row, const std::string& what, float rel_y = 0.5f) {
    dynamic payload;
    payload["type"_key] = std::string{genie::kSceneRowDragType};
    payload["payload"_key] = what;
    payload["rel_y"_key] = rel_y;
    fire(row(target_row), "dropped"_key, std::move(payload));
  }
  static std::string id_text(const genie::object_ref& ref) { return std::to_string(ref.object_id.id); }

  std::optional<bison::rmi::proxy::dynamic> proxy_;
  std::string root_;
  genie::object_ref a_, child_, b_;
};

} // namespace

// ── List ─────────────────────────────────────────────────────────────────────

TEST_F(LayersWindowTest, ListsTheSceneAndItsLayersInDrawOrder) {
  EXPECT_EQ(text("vbox.scene", "label"_key), "Demo");
  EXPECT_EQ(labels(), (std::vector<std::string>{"L", "M", "Plan  (0)"}));
  EXPECT_EQ(text(row(0), "icon"_key), genie::genie_icon("layers"));
  EXPECT_EQ(text(row(2), "icon"_key), genie::wish_icon("edit")) << "a sketch";
  EXPECT_NE(dynamic_cast<wish::ui_tree_node*>(element(row(0)).get()), nullptr);
}

TEST_F(LayersWindowTest, LabelsShowParallax) {
  layer("L"_key)["camera_distance"_key] = 2.0f;
  layer("M"_key)["screen_space"_key] = true;
  fire("vbox.scene"); // any action refreshes
  EXPECT_EQ(labels()[0], "L  [x0.5]");
  EXPECT_EQ(labels()[1], "M  [screen]");
}

// ── Selection ────────────────────────────────────────────────────────────────

TEST_F(LayersWindowTest, ClickingTheSceneRowSelectsTheScene) {
  fire("vbox.scene");
  ASSERT_TRUE(em().selected_scene().has_value());
  EXPECT_EQ(em().selected_scene()->id, "Demo"_key.id);
  EXPECT_TRUE(flag("vbox.scene", "selected"_key));

  fire(row(1));
  EXPECT_FALSE(em().selected_scene().has_value());
  EXPECT_FALSE(flag("vbox.scene", "selected"_key));
}

TEST_F(LayersWindowTest, ClickingALayerSelectsAndActivatesIt) {
  em().select(a_);
  fire(row(1));
  ASSERT_TRUE(em().selected_layer().has_value());
  EXPECT_EQ(em().selected_layer()->second.id, "M"_key.id);
  EXPECT_FALSE(em().current_selection().has_value());
  EXPECT_EQ(em().active_layer(*ctx_, "Demo"_key)->id, "M"_key.id);
  EXPECT_TRUE(flag(row(1), "selected"_key));
  EXPECT_EQ(text(row(1), "text_color"_key), "#50D2F0") << "the active layer";
  EXPECT_EQ(text(row(0), "text_color"_key), "");

  // Selecting an object activates its layer, without selecting that.
  em().select(b_);
  server_->pump_editor_events();
  EXPECT_EQ(text(row(0), "text_color"_key), "#50D2F0");
  EXPECT_FALSE(flag(row(0), "selected"_key));
}

// ── Visibility and lock ──────────────────────────────────────────────────────

TEST_F(LayersWindowTest, EyeAndPadlockToggleTheLayerUndoably) {
  EXPECT_TRUE(flag(row(0), "row_buttons"_key));
  EXPECT_FALSE(flag(row(0) + ".visible", "checked"_key));
  fire(row(0) + ".visible");
  EXPECT_FALSE(layer("L"_key).visible());
  EXPECT_EQ(text(row(0) + ".visible", "icon"_key), genie::wish_icon("visibility_off"));
  EXPECT_EQ(text(row(0) + ".visible", "tooltip"_key), "Show layer");
  EXPECT_TRUE(flag(row(0) + ".visible", "checked"_key));
  ASSERT_TRUE(em().undo(*ctx_));
  EXPECT_TRUE(layer("L"_key).visible());

  fire(row(0) + ".lock");
  EXPECT_TRUE(layer("L"_key).locked());
  EXPECT_EQ(text(row(0) + ".lock", "icon"_key), genie::wish_icon("lock"));
  EXPECT_EQ(text(row(0), "drag_type"_key), "");
  EXPECT_EQ(text(row(0), "drop_type"_key), "");
  EXPECT_FALSE(element(row(0) + ".menu.delete"));
  EXPECT_TRUE(element(row(0) + ".menu.frame"));
  fire(row(0) + ".lock"); // still works on a locked layer
  EXPECT_FALSE(layer("L"_key).locked());
  EXPECT_TRUE(element(row(0) + ".menu.delete"));
}

// ── Add, delete, frame, reorder ──────────────────────────────────────────────

TEST_F(LayersWindowTest, TheSceneRowsButtonsAddLayers) {
  fire("vbox.scene.add_layer");
  EXPECT_EQ(labels().back(), "Layer");
  EXPECT_TRUE(flag(row(3), "selected"_key));
  fire("vbox.scene.add_sketch");
  EXPECT_EQ(labels().back(), "Sketch  (0)");
  ASSERT_TRUE(em().undo(*ctx_));
  ASSERT_TRUE(em().undo(*ctx_));
  server_->pump_editor_events();
  EXPECT_EQ(labels().size(), 3u);
}

TEST_F(LayersWindowTest, DeleteLayerIsUndoableAndTakesItsObjectsAlong) {
  em().select(b_); // the menu acts on its own row, not on the selection
  fire(row(0) + ".menu.delete");
  EXPECT_EQ(labels(), (std::vector<std::string>{"M", "Plan  (0)"}));
  EXPECT_FALSE(genie::locate_object(*ctx_, a_));
  ASSERT_TRUE(em().undo(*ctx_));
  server_->pump_editor_events();
  EXPECT_EQ(labels().size(), 3u);
  EXPECT_TRUE(genie::locate_object(*ctx_, a_));
}

TEST_F(LayersWindowTest, FrameLayerAsksTheSceneViewForItsObjects) {
  const auto before = em().scene_view_request().first;
  fire(row(0) + ".menu.frame");
  EXPECT_EQ(em().scene_view_request().first, before + 1);
  EXPECT_EQ(em().scene_view_request().second.frame.size(), 2u);
  fire(row(1) + ".menu.frame"); // empty: nothing to frame
  EXPECT_EQ(em().scene_view_request().first, before + 1);
}

TEST_F(LayersWindowTest, DraggingALayerReordersUndoably) {
  const std::string m = "layer:" + std::to_string("M"_key.id);
  EXPECT_EQ(text(row(1), "drag_payload"_key), m);
  drop(0, m, 0.1f);
  EXPECT_EQ(labels(), (std::vector<std::string>{"M", "L", "Plan  (0)"}));
  drop(2, m, 0.9f);
  EXPECT_EQ(labels(), (std::vector<std::string>{"L", "Plan  (0)", "M"}));
  ASSERT_TRUE(em().undo(*ctx_));
  ASSERT_TRUE(em().undo(*ctx_));
  server_->pump_editor_events();
  EXPECT_EQ(labels(), (std::vector<std::string>{"L", "M", "Plan  (0)"}));

  const size_t depth = em().undo_depth();
  drop(1, m); // onto itself
  EXPECT_EQ(em().undo_depth(), depth);
}

// ── Objects dragged from the Hierarchy ───────────────────────────────────────

TEST_F(LayersWindowTest, DroppingAnObjectMovesItToTheLayersTopLevel) {
  drop(1, id_text(child_));
  auto loc = genie::locate_object(*ctx_, child_);
  ASSERT_TRUE(loc);
  EXPECT_EQ(loc->layer_key.id, "M"_key.id);
  EXPECT_FALSE(loc->parent_object);
  // Its own layer un-nests it.
  ASSERT_TRUE(em().undo(*ctx_));
  drop(0, id_text(child_));
  loc = genie::locate_object(*ctx_, child_);
  ASSERT_TRUE(loc);
  EXPECT_EQ(loc->layer_key.id, "L"_key.id);
  EXPECT_FALSE(loc->parent_object);
}

TEST_F(LayersWindowTest, DroppingASelectedObjectMovesTheSelectionAsOneStep) {
  em().set_selection({child_, a_, b_});
  const size_t depth = em().undo_depth();
  drop(1, id_text(b_));
  EXPECT_EQ(em().undo_depth(), depth + 1);
  for (const auto& ref : {a_, b_})
    EXPECT_EQ(genie::locate_object(*ctx_, ref)->layer_key.id, "M"_key.id);
  EXPECT_TRUE(genie::locate_object(*ctx_, child_)->parent_object) << "it travels with its parent";
}

TEST_F(LayersWindowTest, SketchAndLockedLayersTakeNoObjects) {
  const size_t depth = em().undo_depth();
  drop(2, id_text(b_));
  layer("M"_key)["locked"_key] = true;
  drop(1, id_text(b_));
  EXPECT_EQ(em().undo_depth(), depth);
  EXPECT_EQ(genie::locate_object(*ctx_, b_)->layer_key.id, "L"_key.id);
}
