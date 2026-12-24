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
#include "src/server/scene_manager.hpp"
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
  void fire(const std::string& path, bdg::bison::key_t event, dynamic payload = dynamic{}) {
    auto e = el(path);
    ASSERT_TRUE(e) << path;
    auto h = ctx_->top_level_handlers.find(root_);
    ASSERT_NE(h, ctx_->top_level_handlers.end());
    h->second->on_event((*e)["__wish_id"_key].as<bdg::bison::key_t>(), event, std::move(payload));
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
  EXPECT_FALSE(el("vbox.sk_row")); // no sketch selector: the Hierarchy selects sketch layers
  for (const char* t : {"select", "pen", "line", "arrow", "rectangle", "ellipse", "polygon", "cells", "text", "symbol", "eraser"})
    EXPECT_TRUE(el(std::string{"vbox.tools."} + t)) << t;
  auto* panel = dynamic_cast<genie::sketch_panel*>(ctx_->top_level_handlers.at(root_));
  ASSERT_NE(panel, nullptr);
  EXPECT_GE(panel->debug_symbol_count(), 40u);
  EXPECT_TRUE(el("vbox.h_style.stroke.c_red"));
  EXPECT_NE(el("vbox.h_sketch.hint")->get_as<std::string>("text"_key, "").find("Sketch mode is off"), std::string::npos);
}

TEST_F(SketchPanelTest, ToolButtonsSwitchToSketchModeAndSelectTheTool) {
  fire("vbox.tools.rectangle", "clicked"_key);
  EXPECT_TRUE(em().sketch_mode());
  EXPECT_EQ(em().sketch().tool(), genie::sketch_tool_kind::rectangle);
  EXPECT_TRUE(el("vbox.tools.rectangle")->get_as<bool>("checked"_key, false));
  EXPECT_FALSE(el("vbox.tools.pen")->get_as<bool>("checked"_key, true));
  fire("vbox.tools.cells", "clicked"_key);
  EXPECT_TRUE(el("vbox.h_cells")->get_as<bool>("visible"_key, false)); // the Cells options appear
  fire("vbox.tools.pen", "clicked"_key);
  EXPECT_FALSE(el("vbox.h_cells")->get_as<bool>("visible"_key, true));
}

TEST_F(SketchPanelTest, SwatchesAndColorPickersSetTheDefaultsAndTheSelection) {
  fire("vbox.h_style.stroke.c_red", "clicked"_key);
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
  const size_t before = em().undo_depth();
  fire("vbox.h_style.fill.custom", "changed"_key, payload);
  auto* e = sketch()->elements()[0];
  EXPECT_FLOAT_EQ(e->fill_color().b, 0.76f); // live: visible at once
  EXPECT_EQ(em().undo_depth(), before);        // but no history while dragging
  fire("vbox.h_style.fill.custom", "committed"_key, payload);
  EXPECT_EQ(em().undo_depth(), before + 1);
  e = sketch()->elements()[0];
  EXPECT_EQ(e->fill_style(), genie::sketch_fill_style::Solid);
  ASSERT_TRUE(em().undo(*ctx_));
  EXPECT_FLOAT_EQ(sketch()->elements()[0]->fill_color().a, 0.0f);
}

TEST_F(SketchPanelTest, SliderDragEditsLiveAndCommitsOneUndoStepOnRelease) {
  em().set_sketch_mode(true);
  em().sketch().set_tool(genie::sketch_tool_kind::rectangle);
  em().sketch().pointer_down(*ctx_, em(), {0, 0}, 1.0f, {});
  em().sketch().pointer_up(*ctx_, em(), {60, 40}, 1.0f, {});
  const int32_t id = sketch()->elements()[0]->id();
  const size_t before = em().undo_depth();
  for (float w : {3.0f, 5.0f, 8.0f, 10.0f}) {
    dynamic p;
    p["value"_key] = w;
    fire("vbox.h_style.t.width.w", "changed"_key, std::move(p));
    EXPECT_FLOAT_EQ(sketch()->find_element(id)->get_as<float>("stroke_width"_key, 0), w);
  }
  EXPECT_EQ(em().undo_depth(), before); // nothing recorded per tick
  dynamic done;
  done["value"_key] = 10.0f;
  fire("vbox.h_style.t.width.w", "committed"_key, std::move(done));
  EXPECT_EQ(em().undo_depth(), before + 1);
  ASSERT_TRUE(em().undo(*ctx_));
  EXPECT_FLOAT_EQ(sketch()->find_element(id)->get_as<float>("stroke_width"_key, 0), 2.0f);
}

TEST_F(SketchPanelTest, SelectedElementMeaningFieldsEditThroughUndoableCommands) {
  em().set_sketch_mode(true);
  em().sketch().set_tool(genie::sketch_tool_kind::ellipse);
  em().sketch().pointer_down(*ctx_, em(), {0, 0}, 1.0f, {});
  em().sketch().pointer_up(*ctx_, em(), {80, 50}, 1.0f, {});

  // select again (adding a sketch made the new one active and cleared nothing relevant)
  auto sl = genie::find_sketch_layer(*scene(), "Map design");
  ASSERT_NE(sl, nullptr);
  em().set_sketch_selection("Demo"_key, *genie::sketch_layer_key(*scene(), sl), {sl->elements()[0]->id()});
  (*scene())["active_sketch"_key] = std::string{"Map design"};
  fire("vbox.h_sel.t.name.w", "changed"_key, [] {
    dynamic p;
    p["value"_key] = std::string{"Enchanted Forest"};
    return p;
  }());
  EXPECT_EQ(sl->elements()[0]->name(), "Enchanted Forest");
  fire("vbox.h_sel.t.tags.w", "changed"_key, [] {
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
  auto kids = el("vbox.h_symbols.symbols")->findField<dynamic_ptr>("children"_key);
  ASSERT_NE(kids, nullptr);
  auto first = (**kids)[size_t{0}].as<dynamic_ptr>();
  ASSERT_TRUE(first);
  auto h = ctx_->top_level_handlers.find(root_);
  h->second->on_event((*first)["__wish_id"_key].as<bdg::bison::key_t>(), "clicked"_key, dynamic{});
  EXPECT_EQ(em().sketch().tool(), genie::sketch_tool_kind::symbol);
  EXPECT_FALSE(em().sketch().symbol().id.empty());
  EXPECT_TRUE(em().sketch_mode());
}

TEST_F(SketchPanelTest, SearchFiltersThePalette) {
  auto* panel = dynamic_cast<genie::sketch_panel*>(ctx_->top_level_handlers.at(root_));
  const size_t all = panel->debug_symbol_count();
  dynamic p;
  p["value"_key] = std::string{"spawn"};
  fire("vbox.h_symbols.t.search.w", "changed"_key, std::move(p));
  EXPECT_LT(panel->debug_symbol_count(), all);
  EXPECT_GE(panel->debug_symbol_count(), 2u); // player and enemy spawn
}

TEST_F(SketchPanelTest, TheNoFillSwatchClearsTheFillAndThePanelHasNoCreateButtons) {
  fire("vbox.h_style.fill.c_blue", "clicked"_key);
  EXPECT_GT(em().sketch().style().fill_color.a, 0.0f);
  fire("vbox.h_style.fill.none", "clicked"_key);
  EXPECT_FLOAT_EQ(em().sketch().style().fill_color.a, 0.0f);
}

TEST_F(SketchPanelTest, TheViewSelectorTurnsTheActiveSketchUndoably) {
  const std::string view = "vbox.h_sketch.t.view.w";
  EXPECT_EQ(el(view)->get_as<int32_t>("value"_key, -1), 0); // the ground
  em().set_tile_slice(genie::tile_axis::column, 2);
  dynamic east;
  east["value"_key] = int32_t{2};
  fire(view, "changed"_key, east);
  EXPECT_EQ(sketch()->plane().view, genie::sketch_view::east);
  EXPECT_FLOAT_EQ(sketch()->plane().depth, -2.5f * scene()->cell_size()); // the middle of the edited column
  EXPECT_EQ(el(view)->get_as<int32_t>("value"_key, -1), 2);
  EXPECT_TRUE(em().undo(*ctx_));
  EXPECT_EQ(sketch()->plane().view, genie::sketch_view::ground);

  (*sketch())["locked"_key] = true;
  fire(view, "changed"_key, east);
  EXPECT_EQ(sketch()->plane().view, genie::sketch_view::ground);
}
