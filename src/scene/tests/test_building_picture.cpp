// MIT License © 2026 Binary Dice Games
/// @file test_building_picture.cpp
/// @brief Which picture a building shows in a view and where it stands
///        (spec/75_buildings/DESIGN.md sections 3.4 and 3.5).
#include "tests/bake_fixture.hpp"

#include "src/assets/atlas_asset.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/math/view_2d.hpp"
#include "src/scene/building_index.hpp"
#include "src/scene/object.hpp"
#include "src/scene/shown_image.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/tilemap_draw.hpp"
#include "src/server/genie_registry.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>

using namespace bdg::bison;

namespace genie = bdg::genie;

using genie::tile_face;
using genie::vec2;
using genie::view_heading;
using genie::view_pitch;
using what = genie::shown_building::what;

namespace {

constexpr float kCell = 32.0f;
const float kDiamond = kCell * std::sqrt(2.0f); ///< World width of a cell's diamond.

struct BuildingPicture : public ::testing::Test {
  void SetUp() override {
    genie::register_engine_classes();
    std::string images;
    const auto add = [&](const char* name, int w, int h, const char* more = "") {
      images += std::string(images.empty() ? "" : ",") + R"({"name": ")" + name + R"(", "page": 0, "x": )" +
          std::to_string(x_) + R"(, "y": 0, "w": )" + std::to_string(w) + R"(, "h": )" + std::to_string(h) + more + "}";
      x_ += w;
    };
    // Isometric art of a 64 pixel diamond; a top view has 16 pixels a cell.
    add("plain", 160, 100);
    add("pivoted", 200, 150, R"(, "pivot": [0.6, 0.9])");
    add("roof", 48, 64);
    add("four-down-left", 160, 90);
    add("four-down-right", 160, 91);
    add("four-up-right", 160, 92);
    add("four-up-left", 160, 93);
    add("walk_go_01", 160, 80, R"(, "anim": "walk_go", "frame": 1)");
    add("walk_go_02", 160, 81, R"(, "anim": "walk_go", "frame": 2)");
    const auto path = std::filesystem::temp_directory_path() /
        ("genie_building_picture_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()) + ".atlas");
    std::ofstream(path, std::ios::binary) << genie::test::baked_atlas(
        R"({"page_size": 2048, "channels": {"albedo": 1}, "directions": [{"image": "four"}], "images": [)" + images + "]}");
    atlas_ = dynamic::instantiate<genie::atlas_asset>("genie"_key, "AtlasAsset"_key);
    ASSERT_TRUE(atlas_->load_contents(path));
    std::filesystem::remove(path);
    (*atlas_)["state"_key] = "loaded"_key;
    obj_ = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  }

  /// A 3 x 2 x 2 building at cell (1, 1) on @p level showing @p art (JSON members of its
  /// tile).
  void place(const std::string& art, int turns = 0, int32_t level = 0, int isometric_width = 64) {
    genie::tileset_definition def;
    std::string error;
    ASSERT_TRUE(genie::parse_tileset(R"({"atlas": "a.atlas", "grid": {"tile_size": [16, 16], "isometric_width": )" +
            std::to_string(isometric_width) + R"(}, "groups": [{"id": 1, "name": "house", "kind": "Building",
            "box": [3, 2, 2], "variants": [[1]]}], "tiles": [{"id": 1, "group": 1, )" + art + "}]}",
        def, error)) << error;
    ts_ = dynamic::instantiate<genie::tileset_asset>("genie"_key, "TilesetAsset"_key);
    ts_->set_definition(def);
    (*ts_)["state"_key] = "loaded"_key;
    map_ = dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
    (*map_)["cell_size"_key] = std::vector<float>{kCell, kCell};
    map_->use_assets(ts_, atlas_);
    obj_->set_component("TilemapComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(map_)});
    map_->set_tiles({{1, 1}}, {1}, std::nullopt, {genie::building_face(static_cast<uint8_t>(turns)), level});
  }

  genie::shown_building shown(view_pitch pitch = view_pitch::isometric, view_heading heading = view_heading::north,
      double time = 0.0) {
    const auto walls = genie::visible_walls(*map_, {{0, 0}}, time);
    EXPECT_EQ(walls.size(), 1u);
    genie::view_2d view;
    view.pitch = pitch;
    view.heading = genie::heading_for(heading, pitch);
    walls_ = walls;
    return walls.empty() ? genie::shown_building{} : genie::building_image(*map_, walls_[0], view);
  }

  int x_ = 0;
  std::shared_ptr<genie::atlas_asset> atlas_;
  std::shared_ptr<genie::tileset_asset> ts_;
  std::shared_ptr<genie::object> obj_;
  std::shared_ptr<genie::tilemap_component> map_;
  std::vector<genie::wall_draw> walls_;
};

void expect_near(const genie::rect& a, const genie::rect& b) {
  EXPECT_NEAR(a.min.x, b.min.x, 1e-2f);
  EXPECT_NEAR(a.min.y, b.min.y, 1e-2f);
  EXPECT_NEAR(a.max.x, b.max.x, 1e-2f);
  EXPECT_NEAR(a.max.y, b.max.y, 1e-2f);
}

} // namespace

TEST_F(BuildingPicture, WithoutAPivotItFillsItsBox) {
  place(R"("image": "plain")", 0, 1);
  const auto p = shown();
  ASSERT_EQ(p.shows, what::picture);
  EXPECT_EQ(p.entry->name, "plain");
  // On the south corner, one level up.
  EXPECT_NEAR(p.foot.x, 4 * kCell, 1e-3f);
  EXPECT_NEAR(p.foot.y, 3 * kCell, 1e-3f);
  EXPECT_FLOAT_EQ(p.height, kCell);
  // 2 cells of depth to its left, 3 of width to its right, and no gap below.
  const float pixel = kDiamond / 64.0f;
  expect_near(p.card, {{-96 * pixel, -100 * pixel}, {64 * pixel, 0}});
}

TEST_F(BuildingPicture, APivotLiesOnTheNearCorner) {
  place(R"("image": "pivoted")");
  const auto p = shown();
  ASSERT_EQ(p.shows, what::picture);
  const float pixel = kDiamond / 64.0f;
  expect_near(p.card, {{-120 * pixel, -135 * pixel}, {80 * pixel, 15 * pixel}});
  // Its reach past the box widens the chunk.
  EXPECT_GT(ts_->building_margin(*atlas_), 0.9f);
}

TEST_F(BuildingPicture, FromTheTopItStandsOnTheNearEdge) {
  place(R"("image": "plain", "image_top": "roof")");
  const auto p = shown(view_pitch::top);
  ASSERT_EQ(p.shows, what::picture);
  EXPECT_EQ(p.entry->name, "roof");
  EXPECT_EQ(p.foot, (vec2{2.5f * kCell, 3 * kCell}));
  expect_near(p.card, {{-1.5f * kCell, -4 * kCell}, {1.5f * kCell, 0}});
}

TEST_F(BuildingPicture, FromTheSideTheLowerPartOfTheTopPictureIsTheFront) {
  place(R"("image": "plain", "image_top": "roof")");
  const auto p = shown(view_pitch::side);
  ASSERT_EQ(p.shows, what::picture);
  expect_near(p.card, {{-1.5f * kCell, -2 * kCell}, {1.5f * kCell, 0}});
  EXPECT_NEAR(p.uv.min.y, p.entry->uv.min.y + 32.0f / 2048.0f, 1e-5f);
  EXPECT_NEAR(p.uv.max.y, p.entry->uv.max.y, 1e-5f);
}

TEST_F(BuildingPicture, WhatNobodyDrewIsBlocks) {
  place(R"("image": "plain")");
  EXPECT_EQ(shown(view_pitch::isometric, view_heading::south).shows, what::blocks) << "the other side";
  EXPECT_EQ(shown(view_pitch::top).shows, what::blocks);
  place(R"("image": "plain")", 1);
  EXPECT_EQ(shown().shows, what::blocks) << "turned away";
  place(R"("image": "gone")");
  EXPECT_EQ(shown().shows, what::blocks);
  place(R"("image": "")");
  EXPECT_EQ(shown().shows, what::blocks);
  place(R"("image": "plain")", 0, 0, 0);
  EXPECT_EQ(shown().shows, what::blocks) << "no isometric art without its scale";
  EXPECT_EQ(shown(view_pitch::top).shows, what::picture);
}

TEST_F(BuildingPicture, AnAtlasThatIsLoadingShowsNothing) {
  place(R"("image": "plain")");
  (*atlas_)["state"_key] = "loading"_key;
  EXPECT_EQ(shown().shows, what::nothing);
  (*atlas_)["state"_key] = "failed"_key;
  EXPECT_EQ(shown().shows, what::blocks);
  (*atlas_)["state"_key] = "loading"_key;
  place(R"("image": "")");
  EXPECT_EQ(shown().shows, what::blocks) << "it waits for none";
}

TEST_F(BuildingPicture, TurningTheViewOrTheBuildingIsTheSame) {
  const char* const seen[] = {"four-down-left", "four-down-right", "four-up-right", "four-up-left"};
  const view_heading headings[] = {view_heading::north, view_heading::east, view_heading::south, view_heading::west};
  for (int turns = 0; turns < 4; ++turns) {
    place(R"("image": "four")", turns);
    for (int h = 0; h < 4; ++h) {
      const auto p = shown(view_pitch::isometric, headings[h]);
      ASSERT_EQ(p.shows, what::picture) << turns << " " << h;
      // A front turned to the right, as seen from above, goes from down-left
      // through up-left; a view turned to the right sees it turn the other way.
      EXPECT_EQ(p.entry->name, seen[(h - turns + 4) % 4]) << turns << " " << h;
      // Centred on the box as it stands.
      const bool across = (turns + h) % 2 == 0;
      const float pixel = kDiamond / 64.0f;
      EXPECT_NEAR(p.card.min.x, (across ? -96 : -64) * pixel, 1e-2f) << turns << " " << h;
    }
  }
}

TEST_F(BuildingPicture, ItsAnimationRunsOnTheMapsClock) {
  place(R"("image": "walk_go", "frame_rate": 4)");
  EXPECT_EQ(shown().entry->name, "walk_go_01");
  EXPECT_EQ(shown(view_pitch::isometric, view_heading::north, 0.3).entry->name, "walk_go_02");
  EXPECT_EQ(shown(view_pitch::isometric, view_heading::north, 0.55).entry->name, "walk_go_01");
}
