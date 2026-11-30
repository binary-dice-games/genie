// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/render/png_encode.hpp"
#include "src/scene/sketch_draw.hpp"
#include "src/server/genie_registry.hpp"
#include "src/sketch/sketch_library.hpp"
#include "src/sketch/sketch_raster.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>

using namespace bdg::bison;
namespace genie = bdg::genie;

namespace {

std::shared_ptr<genie::sketch_element> el(genie::sketch_kind k) {
  auto e = dynamic::instantiate<genie::sketch_element>("genie"_key, "SketchElement"_key);
  e->set_kind(k);
  (*e)["seed"_key] = int32_t{7};
  return e;
}

} // namespace

class SketchDrawTest : public ::testing::Test {
 protected:
  void SetUp() override { genie::register_engine_classes(); }
};

TEST_F(SketchDrawTest, EveryKindProducesPrimitivesAndLabelsAppear) {
  for (auto k : {genie::sketch_kind::Freehand, genie::sketch_kind::Line, genie::sketch_kind::Arrow,
           genie::sketch_kind::Rectangle, genie::sketch_kind::Ellipse, genie::sketch_kind::Polygon,
           genie::sketch_kind::CellShape, genie::sketch_kind::Text, genie::sketch_kind::Symbol}) {
    auto e = el(k);
    e->set_size({40, 30});
    e->set_points({{0, 0}, {30, 5}, {40, 40}, {5, 30}});
    genie::cell_set c;
    c.set(0, 0, true);
    e->set_cells(c);
    (*e)["text"_key] = std::string{"hi"};
    std::vector<genie::sketch_prim> prims;
    genie::build_element_primitives(*e, prims);
    EXPECT_FALSE(prims.empty()) << static_cast<int>(k);
  }
  auto labeled = el(genie::sketch_kind::Rectangle);
  labeled->set_size({10, 10});
  (*labeled)["name"_key] = std::string{"Gate"};
  (*labeled)["show_label"_key] = true;
  std::vector<genie::sketch_prim> prims;
  genie::build_element_primitives(*labeled, prims);
  EXPECT_EQ(prims.back().text, "Gate");
}

TEST_F(SketchDrawTest, ColorChangeKeepsGeometry) {
  auto e = el(genie::sketch_kind::Rectangle);
  e->set_size({50, 20});
  std::vector<genie::sketch_prim> a, b;
  genie::build_element_primitives(*e, a);
  e->set_stroke_color({1, 0, 0, 1});
  genie::build_element_primitives(*e, b);
  ASSERT_EQ(a.size(), b.size());
  for (std::size_t i = 0; i < a.size(); ++i) {
    ASSERT_EQ(a[i].points.size(), b[i].points.size());
    EXPECT_FLOAT_EQ(a[i].points[0].x, b[i].points[0].x);
  }
  EXPECT_FLOAT_EQ(b[0].color.r, 1.0f);
}

// Developer aid: GENIE_SKETCH_PREVIEW_DIR=<dir> writes a showcase PNG.
TEST_F(SketchDrawTest, ShowcaseRendersToPng) {
  std::vector<genie::sketch_prim> prims;
  auto add = [&](std::shared_ptr<genie::sketch_element> e) { genie::build_element_primitives(*e, prims); };

  auto lake = el(genie::sketch_kind::CellShape);
  (*lake)["cell_size"_key] = 20.0f;
  lake->set_origin({40, 160});
  genie::cell_set cells;
  for (int y = 0; y < 6; ++y)
    for (int x = 0; x < 9; ++x)
      if (!(x >= 3 && x <= 4 && y >= 2 && y <= 3) && !(x == 0 && y == 0) && !(x == 8 && y == 5))
        cells.set(x, y, true);
  lake->set_cells(cells);
  lake->set_fill_color({0.1f, 0.44f, 0.76f, 0.35f});
  (*lake)["fill_style"_key] = "Solid"_key;
  lake->set_stroke_color({0.1f, 0.44f, 0.76f, 1});
  (*lake)["corners"_key] = "Rounded"_key;
  add(lake);

  auto forest = el(genie::sketch_kind::Polygon);
  forest->set_points({{260, 40}, {400, 30}, {440, 110}, {380, 170}, {290, 150}, {250, 100}});
  forest->set_fill_color({0.18f, 0.62f, 0.27f, 0.7f});
  (*forest)["fill_style"_key] = "Hachure"_key;
  forest->set_stroke_color({0.18f, 0.62f, 0.27f, 1});
  add(forest);

  auto wall = el(genie::sketch_kind::Rectangle);
  wall->set_origin({40, 40});
  wall->set_size({180, 30});
  (*wall)["roughness"_key] = "Cartoonist"_key;
  add(wall);

  auto pond = el(genie::sketch_kind::Ellipse);
  pond->set_origin({270, 200});
  pond->set_size({100, 50});
  add(pond);

  auto path = el(genie::sketch_kind::Arrow);
  path->set_points({{60, 100}, {150, 120}, {240, 90}});
  path->set_stroke_color({0.88f, 0.19f, 0.19f, 1});
  (*path)["stroke_style"_key] = "Dashed"_key;
  add(path);

  auto text = el(genie::sketch_kind::Text);
  text->set_origin({50, 5});
  (*text)["text"_key] = std::string{"Level plan"};
  (*text)["font_size"_key] = 28.0f;
  text->set_stroke_color({0.88f, 0.19f, 0.19f, 1});
  add(text);

  const char* dir = std::getenv("GENIE_SKETCH_PREVIEW_DIR");
  genie::sketch_raster_load_font(std::filesystem::path(SKETCH_TEST_FONT));
  auto img = genie::rasterize_sketch(prims, genie::rect{{0, 0}, {480, 280}}, 960, {1, 1, 1, 1});
  EXPECT_EQ(img.height, 560);
  if (!dir)
    return;
  auto png = genie::encode_png_rgba(img.rgba.data(), img.width, img.height, img.width * 4);
  ASSERT_FALSE(png.empty());
  std::ofstream(std::filesystem::path(dir) / "sketch_showcase.png", std::ios::binary)
      .write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
}

// Developer aid: a contact sheet of the whole built-in library.
TEST_F(SketchDrawTest, LibraryContactSheet) {
  genie::sketch_library lib;
  ASSERT_GE(lib.load({std::filesystem::path(SKETCH_LIBRARY_DIR)}), 40u);
  std::vector<genie::sketch_prim> prims;
  const int cols = 9;
  const float cell = 110.0f;
  int i = 0;
  for (const auto& entry : lib.entries()) {
    auto e = el(genie::sketch_kind::Symbol);
    (*e)["symbol"_key] = entry.id;
    float w = entry.default_size[0], h = entry.default_size[1];
    float scale = 80.0f / std::max(w, h);
    e->set_size({w * scale, h * scale});
    e->set_origin({(i % cols) * cell + 15, (i / cols) * cell + 12});
    genie::build_element_primitives(*e, prims);
    auto label = el(genie::sketch_kind::Text);
    label->set_origin({(i % cols) * cell + 10, (i / cols) * cell + 92});
    (*label)["text"_key] = entry.name;
    (*label)["font_size"_key] = 13.0f;
    genie::build_element_primitives(*label, prims);
    ++i;
  }
  const char* dir = std::getenv("GENIE_SKETCH_PREVIEW_DIR");
  if (!dir)
    return;
  genie::sketch_raster_load_font(std::filesystem::path(SKETCH_TEST_FONT));
  auto img = genie::rasterize_sketch(prims, genie::rect{{0, 0}, {cols * cell, ((i + cols - 1) / cols) * cell}}, 1400, {1, 1, 1, 1});
  auto png = genie::encode_png_rgba(img.rgba.data(), img.width, img.height, img.width * 4);
  std::ofstream(std::filesystem::path(dir) / "sketch_library.png", std::ios::binary)
      .write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
}

// Developer aid: GENIE_SKETCH_SCENE_OUT=<file> writes a scene with a game layer
// and two sketches holding every element kind, to open in the editor.
TEST_F(SketchDrawTest, WritesADemoSceneWithSketches) {
  const char* out = std::getenv("GENIE_SKETCH_SCENE_OUT"); // a directory
  if (!out)
    return;
  auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  s->add_layer("Game"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key))});
  auto* plan = genie::create_sketch_layer(*s, "Map design");
  auto* notes = genie::create_sketch_layer(*s, "Art notes");
  (*s)["active_sketch"_key] = std::string{"Map design"};
  for (auto k : {genie::sketch_kind::Freehand, genie::sketch_kind::Line, genie::sketch_kind::Arrow, genie::sketch_kind::Rectangle,
           genie::sketch_kind::Ellipse, genie::sketch_kind::Polygon, genie::sketch_kind::CellShape, genie::sketch_kind::Text,
           genie::sketch_kind::Symbol}) {
    auto e = el(k);
    e->set_size({60, 40});
    e->set_origin({static_cast<float>(static_cast<int>(k) * 90), 0});
    e->set_points({{0, 0}, {40, 10}, {50, 50}, {5, 40}});
    genie::cell_set c;
    for (int i = 0; i < 4; ++i)
      c.set(i, i % 2, true);
    e->set_cells(c);
    (*e)["cell_size"_key] = 20.0f;
    (*e)["text"_key] = std::string{"hello"};
    (*e)["symbol"_key] = std::string{"lib:tree"};
    (*e)["show_label"_key] = true;
    (*e)["name"_key] = std::string{"thing"};
    e->set_fill_color({0, 0, 1, 0.4f});
    (*e)["fill_style"_key] = "Solid"_key;
    (k == genie::sketch_kind::Symbol ? notes : plan)->add_element(e);
  }
  s->save("sketch_demo.scene", std::filesystem::path{out});
}
