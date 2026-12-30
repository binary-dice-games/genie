// MIT License © 2026 Binary Dice Games
/// @file test_block_tools.cpp
/// @brief The Blocks mode's edits and exported reference tiles
///        (spec/71_block_shapes/DESIGN.md section 7).
#include "src/editor/block_tools.hpp"
#include "src/server/genie_registry.hpp"

#include <gtest/gtest.h>
#include <stb_image.h>

#include <filesystem>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace fs = std::filesystem;

namespace {

std::shared_ptr<genie::tilemap_component> make_map() {
  genie::register_engine_classes();
  return dynamic::instantiate<genie::tilemap_component>("genie"_key, "TilemapComponent"_key);
}

} // namespace

TEST(BlockToolsTest, SlopesRiseTheWayTheViewLooksUntilTurned) {
  genie::block_brush brush;
  brush.block.shape = *genie::parse_block_shape("wedge");
  EXPECT_EQ(genie::ramp_face_of(genie::oriented_block(brush, genie::view_heading::north).turns),
      genie::tile_face::ramp_north);
  EXPECT_EQ(genie::ramp_face_of(genie::oriented_block(brush, genie::view_heading::west).turns),
      genie::tile_face::ramp_west);
  brush.turned = true;
  brush.block.turns = 1;
  EXPECT_EQ(genie::oriented_block(brush, genie::view_heading::west).turns, 1);
  brush.turned = false;
  brush.block.shape = *genie::parse_block_shape("half");
  EXPECT_EQ(genie::oriented_block(brush, genie::view_heading::west).turns, 0);
}

TEST(BlockToolsTest, OnlyShapesATurnChangesAreTurnedByRepainting) {
  for (const char* name : {"thin_wall", "cube", "slab", "cylinder", "column", "pole", "cone", "dome", "pyramid", "card"})
    EXPECT_FALSE(genie::shape_turns(*genie::parse_block_shape(name))) << name;
  for (const char* name : {"ramp", "wedge", "stairs", "half", "diagonal", "quarter", "barrel", "sheet"})
    EXPECT_TRUE(genie::shape_turns(*genie::parse_block_shape(name))) << name;
  auto map = make_map();
  const genie::block_ref stairs{*genie::parse_block_shape("stairs"), 3, false, {}, 4};
  EXPECT_FALSE(genie::repainted_turns(*map, {0, 0}, 0, stairs));
  genie::apply_block_write(*map, {{0, 0}, 0, stairs});
  EXPECT_EQ(genie::repainted_turns(*map, {0, 0}, 0, stairs), uint8_t{0});
  genie::block_ref flipped = stairs;
  flipped.flipped = true;
  EXPECT_FALSE(genie::repainted_turns(*map, {0, 0}, 0, flipped));
}

TEST(BlockToolsTest, ThinWallsAddUpAndOtherShapesReplace) {
  using genie::block_side_bit;
  using genie::tile_face;
  auto map = make_map();
  const genie::block_ref wall{0, 0, false, {}, 4}, cube{*genie::parse_block_shape("cube"), 0, false, {}, 4};
  for (const tile_face side : {tile_face::south, tile_face::east})
    genie::apply_block_write(*map, {{0, 0}, 0, genie::placed_block(*map, {0, 0}, 0, wall, side)});
  EXPECT_EQ(map->thin_wall_sides({0, 0}, 0), block_side_bit(tile_face::south) | block_side_bit(tile_face::east));
  genie::apply_block_write(*map, {{0, 0}, 0, genie::placed_block(*map, {0, 0}, 0, cube, tile_face::south)});
  EXPECT_EQ(map->block_at({0, 0}, 0), cube);
  EXPECT_EQ(genie::placed_block(*map, {0, 0}, 0, wall, tile_face::west).shape, block_side_bit(tile_face::west));
  genie::apply_block_write(*map, {{0, 0}, 0, {}, /*erase=*/true});
  EXPECT_FALSE(genie::has_block(*map, {0, 0}, 0));
}

TEST(BlockToolsTest, SlotsAreTheSidesAShapeShowsAndWhetherTheyAreSeen) {
  using genie::tile_face;
  auto map = make_map();
  const auto put = [&](genie::tile_coord c, int32_t level, const char* shape, uint8_t color) {
    genie::apply_block_write(*map, {c, level, {*genie::parse_block_shape(shape), 0, false, {}, color}});
  };
  // "south east*": the slots' sides, * for a covered one.
  const auto slots = [&](genie::tile_coord c, int32_t level) {
    std::string out;
    for (const genie::block_slot& s : genie::block_slots(*map, c, level))
      out += std::string{out.empty() ? "" : " "} + genie::tile_face_name(s.side) + (s.covered ? "*" : "");
    return out;
  };
  EXPECT_EQ(slots({0, 0}, 0), "");
  put({0, 0}, 0, "cube", 1);
  put({1, 0}, 0, "cube", 1);
  put({0, 0}, 1, "cube", 1);
  EXPECT_EQ(slots({0, 0}, 0), "floor* south west north east*");
  put({1, 0}, 0, "cube", 0); // drawn by its tiles only
  EXPECT_EQ(slots({0, 0}, 0), "floor* south west north east");
  put({1, 0}, 0, "cylinder", 1);
  EXPECT_EQ(slots({1, 0}, 0), "floor south west north east") << "its round side is not on the cube's";
  put({0, 0}, 1, "ramp", 1);
  EXPECT_EQ(slots({0, 0}, 0), "floor* south west north east") << "a tile on top would replace the ramp";
  const auto top = genie::block_slots(*map, {0, 0}, 1).front();
  EXPECT_EQ(top.at, (genie::face_ref{tile_face::ramp_north, 1}));
  EXPECT_EQ(top.tile, 0);
  map->set_tiles({{5, 5}}, {7}, std::nullopt, {tile_face::south, 0});
  ASSERT_EQ(slots({5, 5}, 0), "south");
  EXPECT_EQ(genie::block_slots(*map, {5, 5}, 0).front().tile, 7);
}

TEST(BlockToolsTest, ReferenceTilesMatchThoseOfTheDesign) {
  const fs::path dir = fs::temp_directory_path() / "genie_block_guides";
  fs::remove_all(dir);
  const auto files = genie::export_block_guides(dir, 256);
  const fs::path expected = GENIE_BLOCK_GUIDES_DIR;
  size_t compared = 0;
  for (const auto& file : fs::recursive_directory_iterator(expected)) {
    if (file.path().parent_path() == expected || file.path().extension() != ".png")
      continue;
    const fs::path name = fs::relative(file.path(), expected);
    ASSERT_TRUE(fs::exists(dir / name)) << name;
    int w = 0, h = 0, n = 0, w2 = 0, h2 = 0;
    unsigned char* a = stbi_load(file.path().string().c_str(), &w, &h, &n, 4);
    unsigned char* b = stbi_load((dir / name).string().c_str(), &w2, &h2, &n, 4);
    ASSERT_TRUE(a && b && w == w2 && h == h2) << name;
    // The same lines: each inked pixel of one has ink of the other near it.
    const auto inked = [&](const unsigned char* p, int x, int y) {
      return x >= 0 && y >= 0 && x < w && y < h && p[(y * w + x) * 4 + 3] > 128;
    };
    const auto covered = [&](const unsigned char* p, const unsigned char* q) {
      int missing = 0;
      for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
          bool near = !inked(p, x, y);
          for (int dy = -3; dy <= 3 && !near; ++dy)
            for (int dx = -3; dx <= 3 && !near; ++dx)
              near = inked(q, x + dx, y + dy);
          missing += !near;
        }
      return missing;
    };
    EXPECT_EQ(covered(a, b), 0) << name;
    EXPECT_EQ(covered(b, a), 0) << name;
    stbi_image_free(a);
    stbi_image_free(b);
    ++compared;
  }
  EXPECT_EQ(compared, files.size());
  fs::remove_all(dir);
}
