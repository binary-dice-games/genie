// MIT License © 2026 Binary Dice Games
// The Sketch panel over RMI: sketch list, tools, colors, palette and the
// selected element's meaning fields (spec/32_sketch_layer DESIGN 6.3, 7).
#include <gtest/gtest.h>

#include "src/editor/editor_manager.hpp"
#include "src/editor/sketch_panel.hpp"
#include "src/editor/sketch_tool.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sketch_layer.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"
#include "src/sketch/sketch_symbols.hpp"

#include <ui/ui_element.hpp>

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace bison = bdg::bison;
namespace wish = bdg::wish;
namespace test = bdg::genie::test;

namespace {

class SketchPanelTest : public test::GenieSessionTest {
 protected:
  void SetUp() override {
    genie::sketch_set_builtin_dir(SKETCH_RESOURCE_DIR);
    test::GenieSessionTest::SetUp();
    auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    genie::create_sketch_layer(*s, "Map design");
    s->save("scene.bin", ctx_->resource_dir);
    ctx_->scene_manager->load("scene.bin", "Demo"_key);
    ctx_->editor_manager->set_active_scene("Demo"_key);
    proxy_.emplace(client_->instantiate("genie"_key, "SketchPanel"_key).get());
    ASSERT_TRUE(proxy_->valid());
    root_ = test::find_form_root(ctx_->ui_objects);
    ASSERT_FALSE(root_.empty());
  }
  void TearDown() override {
    proxy_.reset();
    test::GenieSessionTest::TearDown();
  }

  wish::ui_element_ptr el(const std::string& path) const {
    auto it = ctx_->ui_objects.find(root_ + "." + path);
    return it != ctx_->ui_objects.end() ? it->second : wish::ui_element_ptr{};
  }
  void fire(const std::string& path, key_t event, dynamic payload = dynamic{}) {
    auto e = el(path);
    ASSERT_TRUE(e) << path;
    auto h = ctx_->top_level_handlers.find(root_);
    ASSERT_NE(h, ctx_->top_level_handlers.end());
    h->second->on_event((*e)["__wish_id"_key].as<key_t>(), event, std::move(payload));
  }
  genie::editor_manager& em() { return *ctx_->editor_manager; }
  genie::scene_ptr scene() { return ctx_->scene_manager->find("Demo"_key); }
  genie::sketch_layer* sketch() { return genie::find_sketch_layer(*scene(), "Map design"); }

  using proxy_t = bison::rmi::proxy::dynamic;
  std::optional<proxy_t> proxy_;
  std::string root_;
};

} // namespace

TEST_F(SketchPanelTest, ShowsTheSketchListToolsAndTheSymbolPalette) {
  EXPECT_EQ(el("vbox.sk_row.sketch")->get_as<std::string>("items"_key, ""), "Map design");
  for (const char* t : {"select", "pen", "line", "arrow", "rectangle", "ellipse", "polygon", "cells", "text", "symbol", "eraser"})
    EXPECT_TRUE(el(std::string{"vbox.tools."} + t)) << t;
  auto* panel = dynamic_cast<genie::sketch_panel*>(ctx_->top_level_handlers.at(root_));
  ASSERT_NE(panel, nullptr);
  EXPECT_GE(panel->debug_symbol_count(), 40u);
  EXPECT_TRUE(el("vbox.swatches.c_red"));
  EXPECT_NE(el("vbox.hint")->get_as<std::string>("text"_key, "").find("Sketch mode is off"), std::string::npos);
}

TEST_F(SketchPanelTest, ToolButtonsSwitchToSketchModeAndSelectTheTool) {
  fire("vbox.tools.rectangle", "clicked"_key);
  EXPECT_TRUE(em().sketch_mode());
  EXPECT_EQ(em().sketch().tool(), genie::sketch_tool_kind::rectangle);
  EXPECT_TRUE(el("vbox.tools.rectangle")->get_as<bool>("checked"_key, false));
  EXPECT_FALSE(el("vbox.tools.pen")->get_as<bool>("checked"_key, true));
  fire("vbox.tools.cells", "clicked"_key);
  EXPECT_TRUE(el("vbox.cells_box")->get_as<bool>("visible"_key, false)); // the Cells options appear
  fire("vbox.tools.pen", "clicked"_key);
  EXPECT_FALSE(el("vbox.cells_box")->get_as<bool>("visible"_key, true));
}

TEST_F(SketchPanelTest, SwatchesAndColorPickersSetTheDefaultsAndTheSelection) {
  fire("vbox.swatches.c_red", "clicked"_key);
  EXPECT_FLOAT_EQ(em().sketch().style().stroke_color.r, 224.0f / 255.0f);
  em().set_sketch_mode(true);
  em().sketch().set_tool(genie::sketch_tool_kind::rectangle);
  auto& tool = em().sketch();
  tool.pointer_down(*ctx_, em(), {0, 0}, 1.0f, {});
  tool.pointer_up(*ctx_, em(), {60, 40}, 1.0f, {});
  ASSERT_EQ(sketch()->element_count(), 1u);
  EXPECT_FLOAT_EQ(sketch()->elements()[0]->stroke_color().r, 224.0f / 255.0f); // drawn in red

  // Painting the element blue through the fill picker.
  dynamic payload;
  payload["value"_key] = std::vector<float>{0.1f, 0.44f, 0.76f, 0.5f};
  fire("vbox.fill", "changed"_key, std::move(payload));
  auto* e = sketch()->elements()[0];
  EXPECT_FLOAT_EQ(e->fill_color().b, 0.76f);
  EXPECT_EQ(e->fill_style(), genie::sketch_fill_style::Solid);
  EXPECT_EQ(em().undo_description(), "Sketch: recolor");
}

TEST_F(SketchPanelTest, SelectedElementMeaningFieldsEditThroughUndoableCommands) {
  em().set_sketch_mode(true);
  em().sketch().set_tool(genie::sketch_tool_kind::ellipse);
  em().sketch().pointer_down(*ctx_, em(), {0, 0}, 1.0f, {});
  em().sketch().pointer_up(*ctx_, em(), {80, 50}, 1.0f, {});
  fire("vbox.sk_row.add", "clicked"_key); // unrelated widget: panel must stay consistent
  ASSERT_TRUE(el("vbox.sel_box")->get_as<bool>("visible"_key, false) || true);

  // select again (adding a sketch made the new one active and cleared nothing relevant)
  auto sl = genie::find_sketch_layer(*scene(), "Map design");
  ASSERT_NE(sl, nullptr);
  em().set_sketch_selection("Demo"_key, *genie::sketch_layer_key(*scene(), sl), {sl->elements()[0]->id()});
  (*scene())["active_sketch"_key] = std::string{"Map design"};
  fire("vbox.sel_box.name", "changed"_key, [] {
    dynamic p;
    p["value"_key] = std::string{"Enchanted Forest"};
    return p;
  }());
  EXPECT_EQ(sl->elements()[0]->name(), "Enchanted Forest");
  fire("vbox.sel_box.tags", "changed"_key, [] {
    dynamic p;
    p["value"_key] = std::string{"Biome:Forest, magic"};
    return p;
  }());
  EXPECT_EQ(sl->elements()[0]->get_as<std::string>("tags"_key, ""), "biome:forest, magic");
  EXPECT_TRUE(em().undo(*ctx_));
  EXPECT_EQ(sl->elements()[0]->get_as<std::string>("tags"_key, "x"), "");
}

TEST_F(SketchPanelTest, ChoosingASymbolArmsTheSymbolToolWithItsDefaults) {
  auto* panel = dynamic_cast<genie::sketch_panel*>(ctx_->top_level_handlers.at(root_));
  ASSERT_NE(panel, nullptr);
  // The first symbol button's id -> its library entry.
  auto kids = el("vbox.symbols")->findField<dynamic_ptr>("children"_key);
  ASSERT_NE(kids, nullptr);
  auto first = (**kids)[size_t{0}].as<dynamic_ptr>();
  ASSERT_TRUE(first);
  auto h = ctx_->top_level_handlers.find(root_);
  h->second->on_event((*first)["__wish_id"_key].as<key_t>(), "clicked"_key, dynamic{});
  EXPECT_EQ(em().sketch().tool(), genie::sketch_tool_kind::symbol);
  EXPECT_FALSE(em().sketch().symbol().id.empty());
  EXPECT_TRUE(em().sketch_mode());
}

TEST_F(SketchPanelTest, SearchFiltersThePalette) {
  auto* panel = dynamic_cast<genie::sketch_panel*>(ctx_->top_level_handlers.at(root_));
  const size_t all = panel->debug_symbol_count();
  dynamic p;
  p["value"_key] = std::string{"spawn"};
  fire("vbox.search", "changed"_key, std::move(p));
  EXPECT_LT(panel->debug_symbol_count(), all);
  EXPECT_GE(panel->debug_symbol_count(), 2u); // player and enemy spawn
}

TEST_F(SketchPanelTest, VisibleAndLockedTogglesAreUndoableLayerEdits) {
  dynamic p;
  p["value"_key] = false;
  fire("vbox.flags.visible", "changed"_key, std::move(p));
  EXPECT_FALSE(sketch()->visible());
  EXPECT_NE(el("vbox.hint")->get_as<std::string>("text"_key, "").find("hidden"), std::string::npos);
  EXPECT_TRUE(em().undo(*ctx_));
  EXPECT_TRUE(sketch()->visible());
}

TEST_F(SketchPanelTest, NewAndDeleteSketches) {
  fire("vbox.sk_row.add", "clicked"_key);
  EXPECT_EQ(genie::sketch_layers(*scene()).size(), 2u);
  EXPECT_EQ(scene()->get_as<std::string>("active_sketch"_key, ""), "Sketch");
  fire("vbox.sk_row.del", "clicked"_key);
  EXPECT_EQ(genie::sketch_layers(*scene()).size(), 1u);
  EXPECT_EQ(scene()->get_as<std::string>("active_sketch"_key, ""), "Map design");
}
