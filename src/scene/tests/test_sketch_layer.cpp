// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sketch_layer.hpp"
#include "src/server/genie_registry.hpp"

#include <context/context.hpp>

#include <atomic>
#include <filesystem>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace bison = bdg::bison;

namespace {

struct SketchLayerTest : public ::testing::Test {
  wish::sync_context_ptr sync_sess;
  std::filesystem::path resource_dir;

  void SetUp() override {
    genie::register_engine_classes();
    static std::atomic<uint32_t> next_id{9000};
    sync_sess = std::make_shared<wish::sync_context>(
        std::in_place, std::make_unique<wish::context>(bison::key_t{next_id.fetch_add(1)}));
    resource_dir = wish::context_wlock{*sync_sess}->resource_dir;
  }

  genie::scene_ptr make_scene() { return dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key); }

  std::shared_ptr<genie::sketch_element> make_element(genie::sketch_kind kind) {
    auto e = dynamic::instantiate<genie::sketch_element>("genie"_key, "SketchElement"_key);
    e->set_kind(kind);
    return e;
  }

  genie::scene_ptr save_and_load(const genie::scene_ptr& s, const char* file) {
    s->save(file, resource_dir);
    return genie::scene::load(file, resource_dir);
  }
};

} // namespace

TEST_F(SketchLayerTest, AddElementAssignsIncreasingIdsAndNeverReusesThem) {
  auto s = make_scene();
  auto* sk = genie::create_sketch_layer(*s, "Map design");
  auto* a = sk->add_element(make_element(genie::sketch_kind::Rectangle));
  auto* b = sk->add_element(make_element(genie::sketch_kind::Ellipse));
  ASSERT_NE(a, nullptr);
  ASSERT_NE(b, nullptr);
  EXPECT_EQ(a->id(), 1);
  EXPECT_EQ(b->id(), 2);
  EXPECT_LT(a->order(), b->order());
  EXPECT_TRUE(sk->remove_element(2));
  EXPECT_EQ(sk->find_element(2), nullptr);
  auto* c = sk->add_element(make_element(genie::sketch_kind::Line));
  EXPECT_EQ(c->id(), 3);
  EXPECT_EQ(sk->element_count(), 2u);
  EXPECT_FALSE(sk->remove_element(99));
}

TEST_F(SketchLayerTest, ElementsComeBackInDrawOrder) {
  auto s = make_scene();
  auto* sk = genie::create_sketch_layer(*s, "Sketch");
  for (int i = 0; i < 3; ++i)
    sk->add_element(make_element(genie::sketch_kind::Rectangle));
  (*sk->find_element(1))["order"_key] = int32_t{10};
  auto list = sk->elements();
  ASSERT_EQ(list.size(), 3u);
  EXPECT_EQ(list[0]->id(), 2);
  EXPECT_EQ(list[2]->id(), 1);
}

TEST_F(SketchLayerTest, EveryFieldRoundTripsThroughSaveAndLoad) {
  auto s = make_scene();
  auto* sk = genie::create_sketch_layer(*s, "Map design");
  (*sk)["description"_key] = std::string{"Level plan"};

  auto poly = make_element(genie::sketch_kind::Polygon);
  poly->set_points({{0, 0}, {10, 0}, {10, 20}});
  poly->set_origin({5, 6});
  (*poly)["angle"_key] = 0.5f;
  poly->set_stroke_color({1, 0, 0, 1});
  poly->set_fill_color({0, 0, 1, 0.5f});
  (*poly)["name"_key] = std::string{"Enchanted Forest"};
  (*poly)["tags"_key] = std::string{"biome:forest"};
  (*poly)["role"_key] = std::string{"zone"};
  (*poly)["fill_style"_key] = "Hachure"_key;
  sk->add_element(poly);

  auto cellshape = make_element(genie::sketch_kind::CellShape);
  genie::cell_set cells;
  for (int y = -20; y < 20; ++y)
    for (int x = -3; x < 40; ++x)
      cells.set(x, y, (x + y) % 3 != 0);
  cellshape->set_cells(cells);
  (*cellshape)["cell_size"_key] = 24.0f;
  sk->add_element(cellshape);

  auto text = make_element(genie::sketch_kind::Text);
  (*text)["text"_key] = std::string{"Boss arena"};
  sk->add_element(text);

  auto loaded = save_and_load(s, "sketch_roundtrip.scene");
  ASSERT_NE(loaded, nullptr);
  auto* lsk = genie::find_sketch_layer(*loaded, "map DESIGN");
  ASSERT_NE(lsk, nullptr);
  EXPECT_EQ(lsk->get_as<std::string>("description"_key, std::string{}), "Level plan");
  ASSERT_EQ(lsk->element_count(), 3u);

  auto* lp = lsk->find_element(1);
  ASSERT_NE(lp, nullptr);
  EXPECT_EQ(lp->kind(), genie::sketch_kind::Polygon);
  EXPECT_EQ(lp->points().size(), 3u);
  EXPECT_FLOAT_EQ(lp->points()[2].y, 20.0f);
  EXPECT_FLOAT_EQ(lp->origin().x, 5.0f);
  EXPECT_FLOAT_EQ(lp->stroke_color().r, 1.0f);
  EXPECT_FLOAT_EQ(lp->fill_color().a, 0.5f);
  EXPECT_EQ(lp->name(), "Enchanted Forest");
  EXPECT_EQ(lp->role(), "zone");
  EXPECT_EQ(lp->fill_style(), genie::sketch_fill_style::Hachure);

  auto* lc = lsk->find_element(2);
  ASSERT_NE(lc, nullptr);
  EXPECT_EQ(lc->kind(), genie::sketch_kind::CellShape);
  EXPECT_TRUE(lc->cells() == cells);
  EXPECT_FLOAT_EQ(lc->to_shape().cell_size, 24.0f);

  EXPECT_EQ(lsk->find_element(3)->get_as<std::string>("text"_key, std::string{}), "Boss arena");

  // A new element after reload keeps counting from where the layer left off.
  auto* more = lsk->add_element(make_element(genie::sketch_kind::Line));
  EXPECT_EQ(more->id(), 4);
}

TEST_F(SketchLayerTest, TwoSketchesAndActiveSketchRoundTrip) {
  auto s = make_scene();
  genie::create_sketch_layer(*s, "Map design");
  genie::create_sketch_layer(*s, "Art notes");
  (*s)["active_sketch"_key] = std::string{"Art notes"};
  auto loaded = save_and_load(s, "sketch_two.scene");
  auto layers = genie::sketch_layers(*loaded);
  ASSERT_EQ(layers.size(), 2u);
  EXPECT_EQ(layers[0].first, "Map design");
  EXPECT_EQ(layers[1].first, "Art notes");
  EXPECT_EQ(loaded->get_as<std::string>("active_sketch"_key, std::string{}), "Art notes");
}

TEST_F(SketchLayerTest, SceneWithoutSketchLayersLoadsWithNone) {
  auto s = make_scene();
  s->add_layer("game"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(
                              dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key))});
  auto loaded = save_and_load(s, "sketch_none.scene");
  EXPECT_TRUE(genie::sketch_layers(*loaded).empty());
  EXPECT_EQ(loaded->get_as<std::string>("active_sketch"_key, std::string{}), "");
}

TEST_F(SketchLayerTest, NamesAreUniqueIgnoringCase) {
  auto s = make_scene();
  genie::create_sketch_layer(*s, "Map design");
  EXPECT_FALSE(genie::sketch_name_available(*s, "  MAP design "));
  EXPECT_TRUE(genie::sketch_name_available(*s, "Art notes"));
  EXPECT_FALSE(genie::sketch_name_available(*s, "   "));
  auto* second = genie::create_sketch_layer(*s, "map design");
  EXPECT_EQ(genie::sketch_layers(*s).size(), 2u);
  EXPECT_EQ(second->get_as<std::string>("name"_key, std::string{}), "map design 2");
  EXPECT_TRUE(genie::sketch_name_available(*s, "map design 2", second)); // renaming itself is fine
}

TEST_F(SketchLayerTest, CloneKeepsTheDerivedClassAndElements) {
  auto s = make_scene();
  auto* sk = genie::create_sketch_layer(*s, "Sketch");
  sk->add_element(make_element(genie::sketch_kind::Rectangle));
  auto copy = sk->clone_ptr();
  auto* csk = dynamic_cast<genie::sketch_layer*>(copy.get());
  ASSERT_NE(csk, nullptr);
  EXPECT_EQ(csk->element_count(), 1u);
}

TEST_F(SketchLayerTest, SketchLayerRefusesObjects) {
  auto s = make_scene();
  auto* sk = genie::create_sketch_layer(*s, "Sketch");
  EXPECT_FALSE(sk->accepts_objects());
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  EXPECT_THROW(sk->add_object("o"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)}), std::logic_error);
}

TEST_F(SketchLayerTest, OverLimitContentIsClampedOnLoad) {
  auto s = make_scene();
  auto* sk = genie::create_sketch_layer(*s, "Sketch");
  auto e = make_element(genie::sketch_kind::Freehand);
  std::vector<genie::vec2> pts;
  for (int i = 0; i < 2500; ++i)
    pts.push_back({static_cast<float>(i), 0});
  // Bypass set_points' own truncation to model a hand-edited file.
  std::vector<float> flat;
  for (auto& p : pts) {
    flat.push_back(p.x);
    flat.push_back(p.y);
  }
  (*e)["points"_key] = flat;
  (*e)["name"_key] = std::string(200, 'x');
  sk->add_element(e);
  auto loaded = save_and_load(s, "sketch_limits.scene");
  auto* le = genie::find_sketch_layer(*loaded, "Sketch")->find_element(1);
  EXPECT_EQ(le->points().size(), genie::sketch_limits::kMaxPoints);
  EXPECT_EQ(le->name().size(), genie::sketch_limits::kMaxName);
}

TEST_F(SketchLayerTest, ElementToShapeMatchesFields) {
  auto e = make_element(genie::sketch_kind::CellShape);
  genie::cell_set cells;
  cells.set(0, 0, true);
  e->set_cells(cells);
  (*e)["cell_size"_key] = 10.0f;
  e->set_origin({100, 100});
  auto shape = e->to_shape();
  EXPECT_TRUE(genie::shape_contains(shape, {105, 105}));
  EXPECT_FALSE(genie::shape_contains(shape, {115, 105}));
}

TEST_F(SketchLayerTest, CellEncodingRoundTripsNegativeChunks) {
  genie::cell_set cells;
  cells.set(-40, -17, true);
  cells.set(300, 5, true);
  cells.set(-1, -1, true);
  EXPECT_TRUE(genie::decode_cells(genie::encode_cells(cells)) == cells);
}

TEST_F(SketchLayerTest, RemovingTheOnlyElementEmptiesTheLayer) {
  auto s = make_scene();
  auto* sk = genie::create_sketch_layer(*s, "Sketch");
  auto* a = sk->add_element(make_element(genie::sketch_kind::Rectangle));
  ASSERT_NE(a, nullptr);
  EXPECT_TRUE(sk->remove_element(1));
  EXPECT_EQ(sk->find_element(1), nullptr);
  EXPECT_EQ(sk->element_count(), 0u);
}

TEST_F(SketchLayerTest, PutElementKeepsItsIdAndAdvancesNextId) {
  auto s = make_scene();
  auto* sk = genie::create_sketch_layer(*s, "Sketch");
  auto e = make_element(genie::sketch_kind::Rectangle);
  (*e)["id"_key] = int32_t{7};
  ASSERT_NE(sk->put_element(e), nullptr);
  EXPECT_NE(sk->find_element(7), nullptr);
  EXPECT_EQ(sk->add_element(make_element(genie::sketch_kind::Line))->id(), 8);
  EXPECT_TRUE(sk->remove_element(7));
  EXPECT_EQ(sk->find_element(7), nullptr);
}

TEST_F(SketchLayerTest, ASideViewsSheetRoundTripsAndOldSketchesLieOnTheGround) {
  auto s = make_scene();
  EXPECT_EQ(genie::create_sketch_layer(*s, "Plan")->plane().view, genie::sketch_view::ground);
  genie::create_sketch_layer(*s, "Side")->set_plane({genie::sketch_view::east, -48.0f});
  auto loaded = save_and_load(s, "sketch_plane.scene");
  EXPECT_FALSE(genie::find_sketch_layer(*loaded, "Plan")->plane().standing());
  const genie::sketch_plane side = genie::find_sketch_layer(*loaded, "Side")->plane();
  EXPECT_EQ(side.view, genie::sketch_view::east);
  EXPECT_FLOAT_EQ(side.depth, -48.0f);
}

// ── sketch_plane ─────────────────────────────────────────────────────────────

namespace {

genie::view_2d scene_view(genie::view_pitch pitch, genie::view_heading direction, float perspective = 0.0f) {
  genie::view_2d v;
  v.camera = {30.0f, -20.0f};
  v.zoom = 2.0f;
  v.size = {800.0f, 600.0f};
  v.origin = {10.0f, 5.0f};
  v.pitch = pitch;
  v.heading = genie::heading_for(direction, pitch);
  v.perspective = perspective;
  v.lift = -15.0f;
  v.horizon = perspective != 0.0f ? 100.0f : 0.0f;
  return v;
}

constexpr genie::view_heading kHeadings[] = {genie::view_heading::north, genie::view_heading::east,
    genie::view_heading::south, genie::view_heading::west};

} // namespace

TEST(SketchPlaneTest, EverySideViewSeesItsOwnSheetUpright) {
  for (const auto heading : kHeadings) {
    SCOPED_TRACE(genie::view_heading_name(heading));
    const auto view = scene_view(genie::view_pitch::side, heading);
    const genie::sketch_plane sheet{genie::sketch_view_for(view.pitch, view.heading), 25.0f};
    ASSERT_FALSE(sheet.edge_on(view));
    const genie::vec2 o = sheet.to_screen(view, {5.0f, -40.0f});
    const genie::vec2 right = sheet.to_screen(view, {15.0f, -40.0f}) - o, down = sheet.to_screen(view, {5.0f, -30.0f}) - o;
    EXPECT_NEAR(right.x, 20.0f, 1e-3f);
    EXPECT_NEAR(right.y, 0.0f, 1e-3f);
    EXPECT_NEAR(down.x, 0.0f, 1e-3f);
    EXPECT_NEAR(down.y, 20.0f, 1e-3f);
    // The sheet stands `depth` towards the viewer, at the height drawn.
    const genie::vec3 w = sheet.to_world({5.0f, -40.0f});
    EXPECT_FLOAT_EQ(w.z, 40.0f);
    EXPECT_NEAR(view.turn_vector(w.xy()).y, 25.0f, 1e-3f);
    EXPECT_NEAR((sheet.project(w) - genie::vec2{5.0f, -40.0f}).length(), 0.0f, 1e-3f);
  }
}

TEST(SketchPlaneTest, TheSketchPointUnderThePointerIsTheOneDrawnThere) {
  for (const auto pitch : {genie::view_pitch::top, genie::view_pitch::side, genie::view_pitch::isometric})
    for (const float perspective : {0.0f, 0.3f})
      for (const auto heading : kHeadings)
        for (int sheet = 0; sheet <= 4; ++sheet) {
          SCOPED_TRACE(std::string{genie::view_pitch_name(pitch)} + " " + genie::view_heading_name(heading) + " sheet " +
              std::to_string(sheet) + " perspective " + std::to_string(perspective));
          const auto view = scene_view(pitch, heading, perspective);
          const genie::sketch_plane plane{static_cast<genie::sketch_view>(sheet), 0.0f};
          const genie::vec2 screen{380.0f, 340.0f};
          const auto p = plane.from_screen(view, screen);
          // With perspective a sheet may be seen at a grazing angle, and end
          // before the pointer.
          const bool facing = pitch != genie::view_pitch::side ? sheet == 0
                                                               : plane.view == genie::sketch_view_for(pitch, heading);
          if (perspective == 0.0f || facing || plane.edge_on(view)) {
            EXPECT_EQ(p.has_value(), !plane.edge_on(view));
          }
          if (p) {
            EXPECT_NEAR((plane.to_screen(view, *p) - screen).length(), 0.0f, 0.5f);
          }
        }
}

TEST(SketchPlaneTest, OnlySheetsAcrossTheLineOfSightAreEdgeOn) {
  const auto side = scene_view(genie::view_pitch::side, genie::view_heading::north);
  EXPECT_TRUE((genie::sketch_plane{genie::sketch_view::ground}.edge_on(side)));
  EXPECT_TRUE((genie::sketch_plane{genie::sketch_view::east}.edge_on(side)));
  EXPECT_FALSE((genie::sketch_plane{genie::sketch_view::south}.edge_on(side))); // seen from behind
  const auto iso = scene_view(genie::view_pitch::isometric, genie::view_heading::north);
  for (int sheet = 0; sheet <= 4; ++sheet)
    EXPECT_FALSE((genie::sketch_plane{static_cast<genie::sketch_view>(sheet)}.edge_on(iso))) << sheet;
}
