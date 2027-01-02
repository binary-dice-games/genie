// MIT License © 2026 Binary Dice Games
/// @file test_scene_preview.cpp
/// @brief What a scene's preview shows and how it is recorded (docs/worlds.md).
#include <gtest/gtest.h>

#include "src/assets/tileset_asset.hpp"
#include "src/editor/scene_preview.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/server/genie_registry.hpp"

#include <filesystem>
#include <fstream>

using namespace bdg::bison;
namespace genie = bdg::genie;

namespace {

void add_quad(genie::layer& lyr, const std::string& name, float x, float y, float size) {
  auto obj = genie::object::create(name);
  auto pose = dynamic::instantiate<genie::pose_component>("genie"_key, "PoseComponent"_key);
  pose->set_position(x, y);
  obj->set_component("PoseComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(pose)});
  auto sprite = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  (*sprite)["width"_key] = size;
  (*sprite)["height"_key] = size;
  obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(sprite)});
  lyr.add_object(bdg::bison::key_t{name}, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  lyr.mark_dirty(*obj);
}

} // namespace

TEST(ScenePreview, ContentBoundsCoverVisibleWorldLayersOnly) {
  genie::register_engine_classes();
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  EXPECT_FALSE(genie::scene_content_bounds(*sc, genie::world_plane::floor));
  auto ground = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto hidden = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  (*hidden)["visible"_key] = false;
  sc->add_layer("Ground"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(ground)});
  sc->add_layer("Hidden"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(hidden)});
  add_quad(*ground, "a", 0.0f, 0.0f, 10.0f);
  const auto one = genie::scene_content_bounds(*sc, genie::world_plane::floor);
  ASSERT_TRUE(one);
  EXPECT_FLOAT_EQ(one->max.x - one->min.x, 10.0f);
  add_quad(*ground, "b", 100.0f, 50.0f, 10.0f);
  add_quad(*hidden, "c", 900.0f, 900.0f, 10.0f);
  const auto both = genie::scene_content_bounds(*sc, genie::world_plane::floor);
  ASSERT_TRUE(both);
  EXPECT_FLOAT_EQ(both->min.x, one->min.x);
  EXPECT_FLOAT_EQ(both->max.x, one->max.x + 100.0f);
}

TEST(ScenePreview, ContentBoundsCoverAMapOfBlocksAlone) {
  genie::register_engine_classes();
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  auto ground = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  sc->add_layer("Ground"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(ground)});
  auto obj = genie::object::create("Map");
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  ground->add_object("Map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  map->set_blocks({{0, 0}, {3, 1}}, 0, genie::block_ref{*genie::parse_block_shape("cube")});
  ground->mark_dirty(*obj);
  const genie::vec2 cell = map->grid(nullptr).cell_size();
  const auto r = genie::scene_content_bounds(*sc, genie::world_plane::floor);
  ASSERT_TRUE(r);
  EXPECT_NEAR(r->max.x - r->min.x, 4.0f * cell.x, 0.01f);
  EXPECT_GE(r->max.y - r->min.y, 2.0f * cell.y);
}

TEST(ScenePreview, ContentBoundsIncludeBuildings) {
  genie::register_engine_classes();
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  auto ground = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  sc->add_layer("Ground"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(ground)});
  genie::tileset_definition def;
  def.atlas = "a.atlas";
  genie::tile_group house;
  house.id = 1;
  house.name = "house";
  house.kind = genie::tile_group_kind::Building;
  house.box = {3, 2, 4};
  house.variants = {{1}};
  def.groups.push_back(house);
  genie::tile_def tile;
  tile.id = tile.group = 1;
  def.tiles.push_back(tile);
  def.next_group_id = def.next_tile_id = 2;
  auto ts = dynamic::instantiate<genie::tileset_asset>("genie"_key, "TilesetAsset"_key);
  ts->set_definition(def);
  auto obj = genie::object::create("Map");
  auto map = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
  map->use_assets(ts, nullptr);
  obj->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map)});
  ground->add_object("Map"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  map->set_tiles({{1, 1}}, {1}, std::nullopt, {genie::tile_face::building_west, 0});
  ground->mark_dirty(*obj);
  const genie::vec2 cell = map->grid(ts.get()).cell_size();
  const auto r = genie::scene_content_bounds(*sc, genie::world_plane::floor);
  ASSERT_TRUE(r);
  EXPECT_NEAR(r->max.x - r->min.x, 2.0f * cell.x, 0.01f) << "turned west";
  EXPECT_NEAR(r->max.y, 4.0f * cell.y, 0.01f);
  EXPECT_LE(r->min.y, -3.0f * cell.y + 0.01f) << "four levels up";
}

TEST(ScenePreview, ContentBoundsTurnWithTheView) {
  using genie::view_heading;
  genie::register_engine_classes();
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  auto ground = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  sc->add_layer("Ground"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(ground)});
  add_quad(*ground, "a", 0.0f, 0.0f, 10.0f);
  add_quad(*ground, "b", 100.0f, 40.0f, 10.0f);
  const auto size = [&](genie::world_plane plane, view_heading heading) {
    const auto r = genie::scene_content_bounds(*sc, plane, heading);
    return r ? r->max - r->min : genie::vec2{};
  };
  const auto floor = genie::world_plane::floor;
  EXPECT_EQ(size(floor, view_heading::north), (genie::vec2{110.0f, 50.0f}));
  EXPECT_EQ(size(floor, view_heading::east), (genie::vec2{50.0f, 110.0f})) << "the cards still face the viewer";
  EXPECT_EQ(size(floor, view_heading::south), (genie::vec2{110.0f, 50.0f}));
  const genie::vec2 iso = size(floor, view_heading::north_west); // +x runs down right, +y down left
  EXPECT_NEAR(iso.x, 60.0f * 0.70711f + 10.0f, 0.01f);
  EXPECT_NEAR(iso.y, 140.0f * 0.70711f * 0.5f + 10.0f, 0.01f);
  const auto south = genie::scene_content_bounds(*sc, genie::world_plane::side, view_heading::south);
  ASSERT_TRUE(south);
  EXPECT_FLOAT_EQ(south->min.x, -105.0f);
  EXPECT_FLOAT_EQ(south->max.x, 5.0f);
}

TEST(ScenePreview, ASquareCopyIsCenteredOnTransparency) {
  int width = 3, height = 1;
  const std::vector<uint8_t> rgba(3 * 4, 200);
  const auto square = genie::square_scene_preview(rgba, width, height);
  EXPECT_EQ(width, 3);
  EXPECT_EQ(height, 3);
  ASSERT_EQ(square.size(), 3u * 3u * 4u);
  for (size_t i = 0; i < square.size(); ++i)
    EXPECT_EQ(square[i], i / 12 == 1 ? 200 : 0) << i;
}

TEST(ScenePreview, EveryDirectionHasItsFileAndPlane) {
  using genie::view_heading;
  EXPECT_EQ(genie::scene_preview_file("a.scene"), "a.scene.preview.png");
  EXPECT_EQ(genie::scene_preview_file("a.scene", view_heading::east), "a.scene.preview.east.png");
  EXPECT_EQ(genie::scene_preview_file("a.scene", view_heading::north_west), "a.scene.preview.iso_north.png");
  for (int i = 0; i < 8; ++i) {
    const auto heading = static_cast<view_heading>(i);
    const std::string file = genie::scene_preview_file("scenes/a.scene", heading);
    EXPECT_TRUE(genie::is_scene_preview_file(genie::scene_preview_level_file(file, 1)));
    const auto parsed = genie::parse_scene_preview_file(file);
    ASSERT_TRUE(parsed) << file;
    EXPECT_EQ(parsed->first, "scenes/a.scene");
    EXPECT_EQ(parsed->second, heading);
    const genie::vec2 p{30.0f, -70.0f};
    const auto back = genie::from_scene_preview(
        genie::to_scene_preview(p, genie::world_plane::floor, heading), genie::world_plane::floor, heading);
    EXPECT_NEAR(back.x, p.x, 1e-3f);
    EXPECT_NEAR(back.y, p.y, 1e-3f);
  }
  EXPECT_FALSE(genie::parse_scene_preview_file("scenes/a.scene.preview.2.png"));
  EXPECT_FALSE(genie::parse_scene_preview_file("scenes/a.scene"));
}

TEST(ScenePreview, TheAreaIsStoredInThePng) {
  // Signature, a header chunk's 25 bytes, then whatever follows.
  std::vector<uint8_t> png{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A, 0, 0, 0, 13, 'I', 'H', 'D', 'R'};
  png.resize(33 + 12);
  const genie::scene_preview_info info{{{-12.5f, 3.0f}, {640.0f, 363.25f}}, genie::world_plane::side};
  const auto tagged = genie::tag_scene_preview(png, info);
  ASSERT_GT(tagged.size(), png.size());
  const auto file = std::filesystem::temp_directory_path() / "genie_scene_preview_test.png";
  auto write = [&](const std::vector<uint8_t>& bytes) {
    std::ofstream(file, std::ios::binary | std::ios::trunc)
        .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  };
  write(tagged);
  const auto read = genie::read_scene_preview_info(file);
  ASSERT_TRUE(read);
  EXPECT_EQ(read->area.min, info.area.min);
  EXPECT_EQ(read->area.max, info.area.max);
  EXPECT_EQ(read->plane, genie::world_plane::side);
  write(png);
  EXPECT_FALSE(genie::read_scene_preview_info(file)) << "untagged";
  std::filesystem::remove(file);
  EXPECT_FALSE(genie::read_scene_preview_info(file));
  EXPECT_TRUE(genie::tag_scene_preview({1, 2, 3}, info).empty());
}

TEST(ScenePreviewTest, SmallerVersionsHaveTheirOwnFiles) {
  const std::string file = "scenes/cave.scene.preview.png";
  EXPECT_EQ(genie::scene_preview_level_file(file, 0), file);
  EXPECT_EQ(genie::scene_preview_level_file(file, 2), "scenes/cave.scene.preview.4.png");
  for (int level = 0; level < genie::kScenePreviewLevels; ++level)
    EXPECT_TRUE(genie::is_scene_preview_file(genie::scene_preview_level_file(file, level)));
  EXPECT_FALSE(genie::is_scene_preview_file("scenes/cave.scene"));
  EXPECT_FALSE(genie::is_scene_preview_file("textures/box.preview.2.png"));
  EXPECT_EQ(genie::scene_preview_max_level(2048, 100), 3);
  EXPECT_EQ(genie::scene_preview_max_level(256, 256), 0);
}

TEST(ScenePreviewTest, HalvingRoundsUpAndIgnoresTransparentColours) {
  int w = 3, h = 1;
  const std::vector<uint8_t> rgba{200, 0, 0, 255, 0, 200, 0, 0, 0, 0, 80, 255};
  const auto half = genie::halve_scene_preview(rgba, w, h);
  EXPECT_EQ(w, 2);
  EXPECT_EQ(h, 1);
  EXPECT_EQ(half, (std::vector<uint8_t>{200, 0, 0, 128, 0, 0, 80, 255}));
}
