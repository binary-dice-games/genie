// MIT License © 2026 Binary Dice Games
// Sketch tools: every gesture is one undo step with the expected geometry
// (spec/32_sketch_layer DESIGN 6.2, 6.4).
#include <gtest/gtest.h>

#include "src/editor/editor_manager.hpp"
#include "src/editor/editor_command.hpp"
#include "src/editor/layer_commands.hpp"
#include "src/editor/sketch_tool.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sketch_layer.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace test = bdg::genie::test;
using genie::sketch_tool_kind;
using genie::vec2;

namespace {

struct SketchToolTest : public test::GenieSessionTest {
  void SetUp() override {
    test::GenieSessionTest::SetUp();
    auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    genie::create_sketch_layer(*s, "Map design");
    s->save("scene.bin", ctx_->resource_dir);
    ctx_->scene_manager->load("scene.bin", "Demo"_key);
    em().set_active_scene("Demo"_key);
    sk_key_ = *genie::sketch_layer_key(*scene(), genie::find_sketch_layer(*scene(), "Map design"));
  }

  genie::editor_manager& em() { return *ctx_->editor_manager; }
  genie::sketch_tool& tool() { return em().sketch(); }
  genie::scene_ptr scene() { return ctx_->scene_manager->find("Demo"_key); }
  /// The sketch made in SetUp, found by key so it survives a rename.
  genie::sketch_layer* sketch() { return genie::find_sketch_layer_by_key(*scene(), sk_key_); }
  size_t depth() { return em().undo_depth(); }
  bdg::bison::key_t key() { return sk_key_; }
  bdg::bison::key_t sk_key_{0U};

  void drag(vec2 a, vec2 b, genie::sketch_modifiers m = {}, float zoom = 1.0f) {
    tool().pointer_down(*ctx_, em(), a, zoom, m);
    tool().pointer_move(*ctx_, em(), (a + b) * 0.5f, zoom, m);
    tool().pointer_move(*ctx_, em(), b, zoom, m);
    tool().pointer_up(*ctx_, em(), b, zoom, m);
  }
  void click(vec2 p, genie::sketch_modifiers m = {}, float zoom = 1.0f) { drag(p, p, m, zoom); }

  genie::sketch_element* last() {
    auto all = sketch()->elements();
    return all.empty() ? nullptr : all.back();
  }
  std::vector<int32_t> selection() { return em().sketch_selection().ids; }
};

} // namespace

TEST_F(SketchToolTest, RectangleDragMakesOneElementOneUndoStepThenReturnsToSelect) {
  tool().set_tool(sketch_tool_kind::rectangle);
  drag({10, 20}, {110, 70});
  ASSERT_EQ(sketch()->element_count(), 1u);
  auto* e = last();
  EXPECT_EQ(e->kind(), genie::sketch_kind::Rectangle);
  EXPECT_FLOAT_EQ(e->origin().x, 10);
  EXPECT_FLOAT_EQ(e->size().x, 100);
  EXPECT_FLOAT_EQ(e->size().y, 50);
  EXPECT_EQ(depth(), 1u);
  EXPECT_EQ(em().undo_description(), "Sketch: draw rectangle");
  EXPECT_EQ(tool().tool(), sketch_tool_kind::rectangle); // stays armed: draw several shapes in a row
  EXPECT_EQ(selection(), std::vector<int32_t>{e->id()});
  ASSERT_TRUE(em().undo(*ctx_));
  EXPECT_EQ(sketch()->element_count(), 0u);
}

TEST_F(SketchToolTest, DragBackwardsAndShiftSquare) {
  tool().set_tool(sketch_tool_kind::rectangle);
  drag({100, 100}, {40, 70}, {.shift = true});
  auto* e = last();
  EXPECT_FLOAT_EQ(e->size().x, e->size().y);
  EXPECT_FLOAT_EQ(e->origin().x, 40);
  EXPECT_FLOAT_EQ(e->origin().y, 40);
}

TEST_F(SketchToolTest, CtrlSnapsToTheGrid) {
  tool().set_tool(sketch_tool_kind::ellipse);
  drag({12, 8}, {97, 104}, {.ctrl = true});
  auto* e = last();
  EXPECT_EQ(e->kind(), genie::sketch_kind::Ellipse);
  // The scene grid's cell, 32 unless the scene says otherwise.
  EXPECT_FLOAT_EQ(e->origin().x, 0);
  EXPECT_FLOAT_EQ(e->size().x, 96);
  EXPECT_FLOAT_EQ(e->size().y, 96);
}

TEST_F(SketchToolTest, TinyDragCreatesNothing) {
  tool().set_tool(sketch_tool_kind::rectangle);
  drag({10, 10}, {11, 11});
  EXPECT_EQ(sketch()->element_count(), 0u);
  EXPECT_EQ(depth(), 0u);
}

TEST_F(SketchToolTest, ColorsAndStyleDefaultsApplyToNewElements) {
  genie::sketch_style_change c;
  c.stroke_color = genie::color4{1, 0, 0, 1};
  c.fill_color = genie::color4{0, 0, 1, 0.5f};
  c.fill_style = genie::sketch_fill_style::Hachure;
  c.roughness = 2;
  c.stroke_width = 4.0f;
  ASSERT_TRUE(tool().apply_style(*ctx_, em(), c));
  EXPECT_EQ(depth(), 0u); // nothing selected: only the defaults changed
  tool().set_tool(sketch_tool_kind::rectangle);
  drag({0, 0}, {50, 50});
  auto* e = last();
  EXPECT_FLOAT_EQ(e->stroke_color().r, 1.0f);
  EXPECT_FLOAT_EQ(e->fill_color().b, 1.0f);
  EXPECT_EQ(e->fill_style(), genie::sketch_fill_style::Hachure);
  EXPECT_EQ(e->roughness(), 2);
  EXPECT_FLOAT_EQ(e->get_as<float>("stroke_width"_key, 0), 4.0f);
}

TEST_F(SketchToolTest, RecolorSelectionIsOneStepKeepsSeedAndFillsAnUnfilledArea) {
  tool().set_tool(sketch_tool_kind::rectangle);
  drag({0, 0}, {50, 50});
  auto* e = last();
  const int32_t id = e->id();
  int32_t seed = e->get_as<int32_t>("seed"_key, 0);
  ASSERT_EQ(e->fill_style(), genie::sketch_fill_style::None);
  size_t before = depth();
  genie::sketch_style_change c;
  c.fill_color = genie::color4{0.1f, 0.44f, 0.76f, 0.6f};
  ASSERT_TRUE(tool().apply_style(*ctx_, em(), c));
  EXPECT_EQ(depth(), before + 1);
  EXPECT_EQ(em().undo_description(), "Sketch: recolor");
  e = sketch()->find_element(id);
  EXPECT_EQ(e->fill_style(), genie::sketch_fill_style::Solid); // "paint the lake blue"
  EXPECT_EQ(e->get_as<int32_t>("seed"_key, 0), seed);
  ASSERT_TRUE(em().undo(*ctx_));
  EXPECT_EQ(sketch()->find_element(id)->fill_style(), genie::sketch_fill_style::None);
}

TEST_F(SketchToolTest, RedTextByChangingTheStrokeColor) {
  tool().set_tool(sketch_tool_kind::text);
  click({30, 40});
  auto* t = last();
  ASSERT_EQ(t->kind(), genie::sketch_kind::Text);
  const int32_t tid = t->id();
  genie::sketch_style_change c;
  c.stroke_color = genie::color4{0.88f, 0.19f, 0.19f, 1};
  ASSERT_TRUE(tool().apply_style(*ctx_, em(), c));
  EXPECT_FLOAT_EQ(sketch()->find_element(tid)->stroke_color().r, 0.88f);
  ASSERT_TRUE(tool().set_text_field(*ctx_, em(), "text", "Boss arena"));
  t = sketch()->find_element(tid);
  EXPECT_EQ(t->get_as<std::string>("text"_key, ""), "Boss arena");
  EXPECT_GT(t->size().x, 100.0f); // the box follows the text
}

TEST_F(SketchToolTest, PenStrokeIsSimplifiedAndClosesIntoAnArea) {
  tool().set_tool(sketch_tool_kind::pen);
  tool().pointer_down(*ctx_, em(), {0, 0}, 1.0f, {});
  for (int i = 1; i <= 40; ++i)
    tool().pointer_move(*ctx_, em(), {static_cast<float>(i * 5), 0}, 1.0f, {}); // a straight run
  for (int i = 1; i <= 20; ++i)
    tool().pointer_move(*ctx_, em(), {200, static_cast<float>(i * 5)}, 1.0f, {});
  for (int i = 1; i <= 40; ++i)
    tool().pointer_move(*ctx_, em(), {200 - static_cast<float>(i * 5), 100}, 1.0f, {});
  for (int i = 1; i <= 20; ++i)
    tool().pointer_move(*ctx_, em(), {0, 100 - static_cast<float>(i * 5)}, 1.0f, {});
  tool().pointer_up(*ctx_, em(), {2, 3}, 1.0f, {});
  auto* e = last();
  ASSERT_NE(e, nullptr);
  EXPECT_EQ(e->kind(), genie::sketch_kind::Freehand);
  EXPECT_TRUE(e->get_as<bool>("closed"_key, false));
  EXPECT_LT(e->points().size(), 12u); // ~4 corners, not 120 samples
  EXPECT_TRUE(genie::is_area(e->to_shape()));
}

TEST_F(SketchToolTest, LineDragIsTwoPointsAndShiftConstrainsAngle) {
  tool().set_tool(sketch_tool_kind::line);
  drag({0, 0}, {100, 9}, {.shift = true});
  auto* e = last();
  ASSERT_EQ(e->points().size(), 2u);
  EXPECT_NEAR(e->points()[1].y, 0.0f, 0.01f);
  EXPECT_NEAR(e->points()[1].x, std::sqrt(100.0f * 100.0f + 81.0f), 0.1f);
}

TEST_F(SketchToolTest, ClickingBuildsAPolylineFinishedByDoubleClick) {
  tool().set_tool(sketch_tool_kind::arrow);
  click({0, 0});
  EXPECT_TRUE(tool().gesture_active());
  click({100, 0});
  click({100, 80});
  click({160, 80}); // the double-click's second press adds a near-duplicate vertex
  tool().double_click(*ctx_, em(), {160, 80}, 1.0f);
  EXPECT_FALSE(tool().gesture_active());
  auto* e = last();
  ASSERT_NE(e, nullptr);
  EXPECT_EQ(e->kind(), genie::sketch_kind::Arrow);
  EXPECT_EQ(e->points().size(), 4u);
  EXPECT_EQ(depth(), 1u);
}

TEST_F(SketchToolTest, PolygonClosesOnTheFirstVertex) {
  tool().set_tool(sketch_tool_kind::polygon);
  click({0, 0});
  click({100, 0});
  click({100, 100});
  click({2, 3}); // within 10 px of the first vertex
  auto* e = last();
  ASSERT_NE(e, nullptr);
  EXPECT_EQ(e->kind(), genie::sketch_kind::Polygon);
  EXPECT_EQ(e->points().size(), 3u);
  EXPECT_NEAR(genie::shape_area(e->to_shape()), 5000.0f, 1.0f);
}

TEST_F(SketchToolTest, EscCancelsAPolygonInProgress) {
  tool().set_tool(sketch_tool_kind::polygon);
  click({0, 0});
  click({100, 0});
  tool().cancel(*ctx_, em());
  EXPECT_FALSE(tool().gesture_active());
  EXPECT_EQ(sketch()->element_count(), 0u);
  EXPECT_EQ(depth(), 0u);
}

TEST_F(SketchToolTest, SelectClickShiftToggleAndRubberBand) {
  tool().set_tool(sketch_tool_kind::rectangle);
  drag({0, 0}, {50, 50});
  tool().set_tool(sketch_tool_kind::rectangle);
  drag({200, 0}, {250, 50});
  int32_t a = sketch()->elements()[0]->id(), b = sketch()->elements()[1]->id();
  tool().set_tool(sketch_tool_kind::select);

  click({0, 25}); // on the outline of the first (hollow: the interior would miss)
  EXPECT_EQ(selection(), std::vector<int32_t>{a});
  click({25, 25}); // inside a hollow rectangle selects nothing
  EXPECT_TRUE(selection().empty());
  click({200, 25});
  click({0, 25}, {.shift = true});
  EXPECT_EQ(selection().size(), 2u);
  click({0, 25}, {.shift = true}); // shift-click a selected one deselects it
  EXPECT_EQ(selection(), std::vector<int32_t>{b});

  drag({-20, -20}, {270, 70}); // rubber band over both
  EXPECT_EQ(selection().size(), 2u);
  EXPECT_EQ(depth(), 2u); // selecting never adds history
}

TEST_F(SketchToolTest, MoveDragIsOneStepAndUndoRestores) {
  tool().set_tool(sketch_tool_kind::rectangle);
  drag({0, 0}, {50, 50});
  int32_t id = last()->id();
  tool().set_tool(sketch_tool_kind::select);
  size_t d = depth();
  drag({0, 25}, {30, 45}); // grab the outline, move by (30, 20)
  EXPECT_FLOAT_EQ(sketch()->find_element(id)->origin().x, 30);
  EXPECT_FLOAT_EQ(sketch()->find_element(id)->origin().y, 20);
  EXPECT_EQ(depth(), d + 1);
  EXPECT_EQ(em().undo_description(), "Sketch: move element");
  ASSERT_TRUE(em().undo(*ctx_));
  EXPECT_FLOAT_EQ(sketch()->find_element(id)->origin().x, 0);
  ASSERT_TRUE(em().redo(*ctx_));
  EXPECT_FLOAT_EQ(sketch()->find_element(id)->origin().x, 30);
}

TEST_F(SketchToolTest, ClickWithoutMovingAddsNoHistory) {
  tool().set_tool(sketch_tool_kind::rectangle);
  drag({0, 0}, {50, 50});
  size_t d = depth();
  click({0, 25});
  EXPECT_EQ(depth(), d);
}

TEST_F(SketchToolTest, EraserRemovesEveryElementTheStrokeTouchesInOneStep) {
  for (float x : {0.0f, 100.0f, 200.0f}) {
    tool().set_tool(sketch_tool_kind::rectangle);
    drag({x, 0}, {x + 50, 50});
  }
  size_t d = depth();
  tool().set_tool(sketch_tool_kind::eraser);
  tool().pointer_down(*ctx_, em(), {0, 25}, 1.0f, {});
  tool().pointer_move(*ctx_, em(), {100, 25}, 1.0f, {});
  tool().pointer_up(*ctx_, em(), {100, 25}, 1.0f, {});
  EXPECT_EQ(sketch()->element_count(), 1u);
  EXPECT_EQ(depth(), d + 1);
  EXPECT_EQ(em().undo_description(), "Sketch: erase 2 elements");
  ASSERT_TRUE(em().undo(*ctx_));
  EXPECT_EQ(sketch()->element_count(), 3u);
}

TEST_F(SketchToolTest, DeleteDuplicateReorderGroup) {
  for (float x : {0.0f, 100.0f}) {
    tool().set_tool(sketch_tool_kind::rectangle);
    drag({x, 0}, {x + 50, 50});
  }
  auto ids = std::vector<int32_t>{sketch()->elements()[0]->id(), sketch()->elements()[1]->id()};
  ASSERT_TRUE(tool().select_all(*ctx_, em()));
  EXPECT_EQ(selection().size(), 2u);

  ASSERT_TRUE(tool().group_selection(*ctx_, em(), true));
  EXPECT_NE(sketch()->find_element(ids[0])->group(), 0);
  EXPECT_EQ(sketch()->find_element(ids[0])->group(), sketch()->find_element(ids[1])->group());
  // Selecting one selects its whole group.
  tool().set_tool(sketch_tool_kind::select);
  click({0, 25});
  EXPECT_EQ(selection().size(), 2u);
  ASSERT_TRUE(tool().group_selection(*ctx_, em(), false));
  EXPECT_EQ(sketch()->find_element(ids[0])->group(), 0);

  click({500, 500}); // empty space clears the selection
  click({0, 25});
  ASSERT_EQ(selection().size(), 1u);
  ASSERT_TRUE(tool().reorder_selection(*ctx_, em(), genie::sketch_tool::reorder::to_front));
  EXPECT_EQ(sketch()->elements().back()->id(), ids[0]);
  ASSERT_TRUE(tool().reorder_selection(*ctx_, em(), genie::sketch_tool::reorder::to_back));
  EXPECT_EQ(sketch()->elements().front()->id(), ids[0]);

  ASSERT_TRUE(tool().duplicate_selection(*ctx_, em()));
  EXPECT_EQ(sketch()->element_count(), 3u);
  EXPECT_EQ(selection().size(), 1u);
  EXPECT_NE(selection()[0], ids[0]);
  EXPECT_FLOAT_EQ(sketch()->find_element(selection()[0])->origin().x, 20.0f);

  ASSERT_TRUE(tool().delete_selection(*ctx_, em()));
  EXPECT_EQ(sketch()->element_count(), 2u);
  EXPECT_TRUE(selection().empty());
  ASSERT_TRUE(em().undo(*ctx_));
  EXPECT_EQ(sketch()->element_count(), 3u);
}

TEST_F(SketchToolTest, DescribeNormalizesTagsAndLabelsTheStep) {
  tool().set_tool(sketch_tool_kind::ellipse);
  drag({0, 0}, {80, 50});
  ASSERT_TRUE(tool().set_text_field(*ctx_, em(), "name", "Enchanted Forest"));
  ASSERT_TRUE(tool().set_text_field(*ctx_, em(), "tags", " Biome:Forest, magic forest ,biome:forest,Bad!Char"));
  ASSERT_TRUE(tool().set_text_field(*ctx_, em(), "role", "zone"));
  auto* e = last();
  EXPECT_EQ(e->name(), "Enchanted Forest");
  EXPECT_EQ(e->get_as<std::string>("tags"_key, ""), "biome:forest, magic-forest, badchar");
  EXPECT_EQ(e->role(), "zone");
  EXPECT_EQ(em().undo_description(), "Sketch: describe \"Enchanted Forest\"");
  EXPECT_FALSE(tool().set_text_field(*ctx_, em(), "id", "7")); // not an editable field
}

TEST_F(SketchToolTest, SymbolToolPlacesWithLibraryDefaultsAndDragSetsSize) {
  tool().symbol() = {"lib:player_spawn", {40, 56}, "Player spawn", "spawn_point", "kind:marker, player", "Where the player starts."};
  tool().set_tool(sketch_tool_kind::symbol);
  click({100, 100});
  auto* e = last();
  ASSERT_EQ(e->kind(), genie::sketch_kind::Symbol);
  EXPECT_FLOAT_EQ(e->origin().x, 80);
  EXPECT_FLOAT_EQ(e->origin().y, 72);
  EXPECT_EQ(e->name(), "Player spawn");
  EXPECT_EQ(e->role(), "spawn_point");
  EXPECT_EQ(e->get_as<std::string>("symbol"_key, ""), "lib:player_spawn");
  tool().set_tool(sketch_tool_kind::symbol);
  drag({0, 0}, {200, 100});
  EXPECT_FLOAT_EQ(last()->size().x, 200);
}

// ── cells ────────────────────────────────────────────────────────────────────

TEST_F(SketchToolTest, CellBrushPaintsOneStrokeAsOneStepAndMakesAnArea) {
  tool().set_tool(sketch_tool_kind::cells);
  tool().set_cell_size(10.0f);
  tool().pointer_down(*ctx_, em(), {5, 5}, 1.0f, {});
  for (int i = 1; i <= 5; ++i)
    tool().pointer_move(*ctx_, em(), {5.0f + i * 10, 5}, 1.0f, {});
  tool().pointer_up(*ctx_, em(), {55, 5}, 1.0f, {});
  ASSERT_EQ(sketch()->element_count(), 1u);
  auto* e = last();
  const int32_t eid = e->id();
  EXPECT_EQ(e->kind(), genie::sketch_kind::CellShape);
  EXPECT_EQ(e->cells().count(), 6u);
  EXPECT_FLOAT_EQ(e->to_shape().cell_size, 10.0f);
  EXPECT_EQ(depth(), 1u);
  EXPECT_EQ(em().undo_description(), "Sketch: paint 6 cells");
  EXPECT_EQ(selection(), std::vector<int32_t>{eid});
  EXPECT_GT(e->fill_color().a, 0.0f); // a see-through fill by default
  EXPECT_EQ(tool().tool(), sketch_tool_kind::cells); // the cells tool stays active
  ASSERT_TRUE(em().undo(*ctx_));
  EXPECT_EQ(sketch()->element_count(), 0u);
  ASSERT_TRUE(em().redo(*ctx_));
  EXPECT_EQ(sketch()->find_element(eid)->cells().count(), 6u);
}

TEST_F(SketchToolTest, NextStrokeEditsTheSelectedShapeAndFastStrokesLeaveNoGaps) {
  tool().set_tool(sketch_tool_kind::cells);
  tool().set_cell_size(10.0f);
  click({5, 5});
  int32_t id = last()->id();
  tool().pointer_down(*ctx_, em(), {5, 15}, 1.0f, {});
  tool().pointer_move(*ctx_, em(), {95, 15}, 1.0f, {}); // a jump of nine cells
  tool().pointer_up(*ctx_, em(), {95, 15}, 1.0f, {});
  EXPECT_EQ(sketch()->element_count(), 1u);
  auto cells = sketch()->find_element(id)->cells();
  EXPECT_EQ(cells.count(), 1u + 10u);
  for (int x = 0; x < 10; ++x)
    EXPECT_TRUE(cells.get(x, 1)) << x;
}

TEST_F(SketchToolTest, BrushSizeAndEraseModes) {
  tool().set_tool(sketch_tool_kind::cells);
  tool().set_cell_size(10.0f);
  tool().set_brush_size(3);
  click({15, 15});
  const int32_t eid = last()->id();
  EXPECT_EQ(last()->cells().count(), 9u);
  // Alt erases while painting: a 3x3 erase over the same spot empties it,
  // which removes the shape.
  click({15, 15}, {.alt = true});
  EXPECT_EQ(sketch()->find_element(eid), nullptr);
}

TEST_F(SketchToolTest, ErasingTheLastCellRemovesTheShapeAndUndoRestoresIt) {
  tool().set_tool(sketch_tool_kind::cells);
  tool().set_cell_size(10.0f);
  click({5, 5});
  int32_t id = last()->id();
  tool().set_cell_mode(genie::sketch_cell_mode::erase);
  click({5, 5});
  EXPECT_EQ(sketch()->find_element(id), nullptr);
  EXPECT_TRUE(selection().empty());
  ASSERT_TRUE(em().undo(*ctx_));
  ASSERT_NE(sketch()->find_element(id), nullptr);
  EXPECT_EQ(sketch()->find_element(id)->cells().count(), 1u);
}

TEST_F(SketchToolTest, BucketFillsAnEnclosedAreaAndRefusesAnOpenOne) {
  tool().set_tool(sketch_tool_kind::cells);
  tool().set_cell_size(10.0f);
  // Paint a 5x5 ring.
  tool().set_cell_mode(genie::sketch_cell_mode::rect);
  tool().pointer_down(*ctx_, em(), {5, 5}, 1.0f, {});
  tool().pointer_up(*ctx_, em(), {45, 45}, 1.0f, {});
  int32_t id = last()->id();
  EXPECT_EQ(sketch()->find_element(id)->cells().count(), 25u);
  // Erase the middle 3x3 to leave a ring.
  tool().set_cell_mode(genie::sketch_cell_mode::erase);
  tool().pointer_down(*ctx_, em(), {15, 15}, 1.0f, {});
  tool().pointer_up(*ctx_, em(), {35, 35}, 1.0f, {});
  // (single-cell erase strokes only here; rebuild the ring explicitly instead)
  auto cells = sketch()->find_element(id)->cells();
  for (int y = 1; y <= 3; ++y)
    for (int x = 1; x <= 3; ++x)
      cells.set(x, y, false);
  auto fresh = genie::snapshot_sketch_element(sketch()->find_element(id));
  fresh->set_cells(cells);
  sketch()->put_element(fresh);
  ASSERT_EQ(cells.count(), 16u);

  tool().set_cell_mode(genie::sketch_cell_mode::bucket);
  click({25, 25});
  EXPECT_TRUE(tool().status().empty());
  EXPECT_EQ(sketch()->find_element(id)->cells().count(), 25u);

  // An open "C": bucket refuses.
  genie::cell_set open;
  for (int i = 0; i < 5; ++i) {
    open.set(i, 0, true);
    open.set(0, i, true);
    open.set(i, 4, true);
  }
  auto c = genie::snapshot_sketch_element(sketch()->find_element(id));
  c->set_cells(open);
  sketch()->put_element(c);
  click({25, 25});
  EXPECT_EQ(tool().status(), "area is not enclosed");
  EXPECT_EQ(sketch()->find_element(id)->cells().count(), open.count());
}

// ── guards ───────────────────────────────────────────────────────────────────

TEST_F(SketchToolTest, LockedHiddenOrMissingSketchRefusesWithAReason) {
  tool().set_tool(sketch_tool_kind::rectangle);
  (*sketch())["locked"_key] = true;
  drag({0, 0}, {50, 50});
  EXPECT_EQ(sketch()->element_count(), 0u);
  EXPECT_EQ(tool().status(), "the active sketch is locked");
  (*sketch())["locked"_key] = false;
  (*sketch())["visible"_key] = false;
  drag({0, 0}, {50, 50});
  EXPECT_EQ(tool().status(), "the active sketch is hidden");
  (*scene())["active_sketch"_key] = std::string{};
  drag({0, 0}, {50, 50});
  EXPECT_EQ(tool().status(), "there is no active sketch");
  EXPECT_EQ(depth(), 0u);
}

TEST_F(SketchToolTest, DrawsIntoTheActiveSketchOnly) {
  genie::create_sketch_layer(*scene(), "Art notes");
  (*scene())["active_sketch"_key] = std::string{"Art notes"};
  tool().set_tool(sketch_tool_kind::rectangle);
  drag({0, 0}, {50, 50});
  EXPECT_EQ(sketch()->element_count(), 0u);
  EXPECT_EQ(genie::find_sketch_layer(*scene(), "Art notes")->element_count(), 1u);
  // Clicks reach only the active sketch: the other one's element is inert.
  (*scene())["active_sketch"_key] = std::string{"Map design"};
  tool().set_tool(sketch_tool_kind::select);
  click({0, 25});
  EXPECT_TRUE(selection().empty());
}

TEST_F(SketchToolTest, PreviewShowsTheShapeBeingDragged) {
  tool().set_tool(sketch_tool_kind::rectangle);
  tool().pointer_down(*ctx_, em(), {0, 0}, 1.0f, {});
  tool().pointer_move(*ctx_, em(), {60, 40}, 1.0f, {});
  EXPECT_FALSE(tool().preview().empty());
  tool().cancel(*ctx_, em());
  EXPECT_TRUE(tool().preview().empty());
  EXPECT_EQ(sketch()->element_count(), 0u);
}

TEST_F(SketchToolTest, CreateLayerCommandAddsAnObjectLayerAndUndoRemovesIt) {
  size_t before = 0;
  scene()->for_each_layer_ordered([&](bdg::bison::key_t, genie::layer&) { ++before; });
  em().execute(*ctx_, std::make_unique<genie::create_layer_command>("Demo"_key, "Actors"));
  em().execute(*ctx_, std::make_unique<genie::create_layer_command>("Demo"_key, "actors"));
  size_t count = 0;
  std::vector<std::string> names;
  scene()->for_each_layer_ordered([&](bdg::bison::key_t, genie::layer& l) {
    ++count;
    names.push_back(l.get_as<std::string>("name"_key, ""));
  });
  EXPECT_EQ(count, before + 2);
  EXPECT_NE(std::find(names.begin(), names.end(), "actors 2"), names.end()); // names stay unique
  EXPECT_EQ(em().undo_description(), "Create Layer \"actors 2\"");
  ASSERT_TRUE(em().undo(*ctx_));
  ASSERT_TRUE(em().undo(*ctx_));
  count = 0;
  scene()->for_each_layer_ordered([&](bdg::bison::key_t, genie::layer&) { ++count; });
  EXPECT_EQ(count, before);
  ASSERT_TRUE(em().redo(*ctx_));
  count = 0;
  scene()->for_each_layer_ordered([&](bdg::bison::key_t, genie::layer&) { ++count; });
  EXPECT_EQ(count, before + 1);
}

// ── layer commands (rename, delete, reorder) and the scene field ─────────────

namespace {

std::vector<std::string> layer_names(const genie::scene& sc) {
  std::vector<std::string> out;
  sc.for_each_layer_ordered([&](bdg::bison::key_t, genie::layer& l) { out.push_back(l.get_as<std::string>("name"_key, "?")); });
  return out;
}

} // namespace

TEST_F(SketchToolTest, RenameKeepsTheLayerKeyRefusesTakenNamesAndMergesTyping) {
  em().execute(*ctx_, std::make_unique<genie::create_layer_command>("Demo"_key, "Actors"));
  auto* actors = [&] {
    genie::layer* found = nullptr;
    scene()->for_each_layer_ordered([&](bdg::bison::key_t, genie::layer& l) {
      if (l.get_as<std::string>("name"_key, "") == "Actors")
        found = &l;
    });
    return found;
  }();
  ASSERT_NE(actors, nullptr);
  bdg::bison::key_t key;
  scene()->for_each_layer_ordered([&](bdg::bison::key_t k, genie::layer& l) {
    if (&l == actors)
      key = k;
  });
  const size_t before = depth();
  // "Typing" a name: three renames merged into one history entry.
  for (const char* name : {"A", "Ac", "Actors & NPCs"})
    em().execute(*ctx_, std::make_unique<genie::rename_layer_command>("Demo"_key, key, name), 0xabcdULL);
  EXPECT_EQ(depth(), before + 1);
  EXPECT_EQ(actors->get_as<std::string>("name"_key, ""), "Actors & NPCs");
  EXPECT_EQ(genie::layer_display_name(*actors, key), "Actors & NPCs");
  EXPECT_EQ(genie::resolve_layer(*ctx_, "Demo"_key, key), actors); // same key, same layer
  ASSERT_TRUE(em().undo(*ctx_));
  EXPECT_EQ(actors->get_as<std::string>("name"_key, ""), "Actors");

  // A name used by another layer (any kind, any case) is refused.
  EXPECT_TRUE(genie::layer_name_taken(*scene(), " map DESIGN "));
  EXPECT_TRUE(genie::layer_name_taken(*scene(), ""));
  EXPECT_FALSE(genie::layer_name_taken(*scene(), "Actors", &key)); // renaming to itself is fine
  auto cmd = std::make_unique<genie::rename_layer_command>("Demo"_key, key, "map design");
  auto* raw = cmd.get();
  em().execute(*ctx_, std::move(cmd));
  EXPECT_FALSE(raw->applied());
  EXPECT_EQ(actors->get_as<std::string>("name"_key, ""), "Actors");
}

TEST_F(SketchToolTest, RenamingTheActiveSketchKeepsItActiveAndSelectionValid) {
  tool().set_tool(sketch_tool_kind::rectangle);
  drag({0, 0}, {50, 50});
  ASSERT_EQ(selection().size(), 1u);
  em().execute(*ctx_, std::make_unique<genie::rename_layer_command>("Demo"_key, key(), "Level plan"));
  EXPECT_EQ(scene()->get_as<std::string>("active_sketch"_key, ""), "Level plan");
  EXPECT_NE(genie::find_sketch_layer(*scene(), "Level plan"), nullptr);
  EXPECT_EQ(selection().size(), 1u); // the selection follows the key, not the name
  tool().set_tool(sketch_tool_kind::rectangle);
  drag({100, 0}, {150, 50}); // drawing still goes to the renamed active sketch
  EXPECT_EQ(sketch()->element_count(), 2u);
  ASSERT_TRUE(em().undo(*ctx_));
  ASSERT_TRUE(em().undo(*ctx_));
  EXPECT_EQ(scene()->get_as<std::string>("active_sketch"_key, ""), "Map design");
}

TEST_F(SketchToolTest, DeleteLayerRemovesItsObjectsAndUndoRestoresEverything) {
  em().execute(*ctx_, std::make_unique<genie::create_layer_command>("Demo"_key, "Actors"));
  bdg::bison::key_t key;
  scene()->for_each_layer_ordered([&](bdg::bison::key_t k, genie::layer& l) {
    if (l.get_as<std::string>("name"_key, "") == "Actors")
      key = k;
  });
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  (*obj)["name"_key] = std::string{"Orc"};
  genie::resolve_layer(*ctx_, "Demo"_key, key)->add_object("orc"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  em().execute(*ctx_, std::make_unique<genie::remove_layer_command>("Demo"_key, key));
  EXPECT_EQ(genie::resolve_layer(*ctx_, "Demo"_key, key), nullptr);
  EXPECT_EQ(em().undo_description(), "Delete Layer \"Actors\"");
  ASSERT_TRUE(em().undo(*ctx_));
  auto* back = genie::resolve_layer(*ctx_, "Demo"_key, key);
  ASSERT_NE(back, nullptr);
  size_t objects = 0;
  back->for_each_descendant([&](genie::object&) { ++objects; });
  EXPECT_EQ(objects, 1u);
  ASSERT_TRUE(em().redo(*ctx_));
  EXPECT_EQ(genie::resolve_layer(*ctx_, "Demo"_key, key), nullptr);
}

TEST_F(SketchToolTest, DeletingAnotherSketchFallsBackToTheRemainingOneAndIsProtectedFromAgents) {
  em().execute(*ctx_, std::make_unique<genie::create_sketch_layer_command>("Demo"_key, "Art notes"));
  bdg::bison::key_t art = *genie::sketch_layer_key(*scene(), genie::find_sketch_layer(*scene(), "Art notes"));
  auto cmd = std::make_unique<genie::remove_layer_command>("Demo"_key, art);
  EXPECT_FALSE(cmd->is_sketch()); // not known before it runs...
  em().execute(*ctx_, std::move(cmd));
  EXPECT_EQ(genie::find_sketch_layer(*scene(), "Art notes"), nullptr);
  // ...but the executed command on the stack is marked, so MCP undo refuses it.
  EXPECT_TRUE(em().history_crosses_sketch(depth(), depth() - 1));
}

TEST_F(SketchToolTest, ReorderLayersIsOneUndoableStepOverEveryLayersOrder) {
  em().execute(*ctx_, std::make_unique<genie::create_layer_command>("Demo"_key, "A"));
  em().execute(*ctx_, std::make_unique<genie::create_layer_command>("Demo"_key, "B"));
  auto names = layer_names(*scene());
  ASSERT_EQ(names.size(), 3u); // Map design, A, B
  EXPECT_EQ(names, (std::vector<std::string>{"Map design", "A", "B"}));
  bdg::bison::key_t b;
  scene()->for_each_layer_ordered([&](bdg::bison::key_t k, genie::layer& l) {
    if (l.get_as<std::string>("name"_key, "") == "B")
      b = k;
  });
  const size_t d = depth();
  em().execute(*ctx_, std::make_unique<genie::reorder_layer_command>("Demo"_key, b, 0));
  EXPECT_EQ(depth(), d + 1);
  EXPECT_EQ(layer_names(*scene()), (std::vector<std::string>{"B", "Map design", "A"}));
  ASSERT_TRUE(em().undo(*ctx_));
  EXPECT_EQ(layer_names(*scene()), names);
  ASSERT_TRUE(em().redo(*ctx_));
  EXPECT_EQ(layer_names(*scene()), (std::vector<std::string>{"B", "Map design", "A"}));
}

TEST_F(SketchToolTest, SketchLayersRefuseObjectCommands) {
  auto cmd = std::make_unique<genie::create_object_command>(
      "Demo"_key, *genie::sketch_layer_key(*scene(), sketch()), std::nullopt, bdg::bison::key_t{"o"}, "Orc");
  const size_t d = depth();
  EXPECT_FALSE(em().execute(*ctx_, std::move(cmd)));
  EXPECT_EQ(depth(), d);
}

TEST_F(SketchToolTest, SceneFieldEditsAreUndoableAndMerge) {
  const size_t d = depth();
  for (const char* v : {"F", "Fo", "Forest"}) {
    dynamic value;
    value["name"_key] = std::string{v};
    em().execute(*ctx_, std::make_unique<genie::set_scene_field_command>("Demo"_key, "name"_key, std::move(value)), 0x77ULL);
  }
  EXPECT_EQ(depth(), d + 1);
  EXPECT_EQ(scene()->get_as<std::string>("name"_key, ""), "Forest");
  ASSERT_TRUE(em().undo(*ctx_));
  EXPECT_EQ(scene()->get_as<std::string>("name"_key, "x"), "");
}

TEST_F(SketchToolTest, SelectingTheSceneClearsOtherSelectionsAndBack) {
  tool().set_tool(sketch_tool_kind::rectangle);
  drag({0, 0}, {50, 50});
  ASSERT_EQ(selection().size(), 1u);
  em().select_scene("Demo"_key);
  EXPECT_EQ(em().selected_scene().value().id, "Demo"_key.id);
  EXPECT_TRUE(selection().empty());
  em().select_layer("Demo"_key, key());
  EXPECT_FALSE(em().selected_scene().has_value());
  EXPECT_TRUE(em().selected_layer().has_value());
}

TEST_F(SketchToolTest, DraggingAStyleSliderIsOneUndoStep) {
  tool().set_tool(sketch_tool_kind::rectangle);
  drag({0, 0}, {50, 50});
  const int32_t id = last()->id();
  const size_t d = depth();
  for (float w : {3.0f, 4.0f, 5.0f, 6.0f}) {
    genie::sketch_style_change c;
    c.stroke_width = w;
    tool().apply_style(*ctx_, em(), c, 0x99ULL);
  }
  EXPECT_EQ(depth(), d + 1);
  EXPECT_FLOAT_EQ(sketch()->find_element(id)->get_as<float>("stroke_width"_key, 0), 6.0f);
  ASSERT_TRUE(em().undo(*ctx_));
  EXPECT_FLOAT_EQ(sketch()->find_element(id)->get_as<float>("stroke_width"_key, 0), 2.0f);
  ASSERT_TRUE(em().redo(*ctx_));
  EXPECT_FLOAT_EQ(sketch()->find_element(id)->get_as<float>("stroke_width"_key, 0), 6.0f);
}

TEST_F(SketchToolTest, TheDrawingToolStaysArmedForSeveralShapes) {
  tool().set_tool(sketch_tool_kind::ellipse);
  drag({0, 0}, {40, 40});
  drag({100, 0}, {140, 40});
  drag({200, 0}, {240, 40});
  EXPECT_EQ(sketch()->element_count(), 3u);
  EXPECT_EQ(tool().tool(), sketch_tool_kind::ellipse);
}
