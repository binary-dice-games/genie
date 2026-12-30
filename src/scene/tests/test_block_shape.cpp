// MIT License © 2026 Binary Dice Games
/// @file test_block_shape.cpp
/// @brief The block shape catalogue: geometry, projection, packing and
///        reference tiles (spec/71_block_shapes/DESIGN.md section 12).
#include <gtest/gtest.h>

#include "src/scene/block_shape.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace genie = bdg::genie;

using genie::block_face;
using genie::block_ref;
using genie::block_shape;
using genie::tile_face;
using genie::vec2;
using genie::vec3;

namespace {

constexpr tile_face kSides[] = {tile_face::south, tile_face::west, tile_face::north, tile_face::east};

std::string label(const block_ref& b) {
  return std::string(genie::block_shape_name(b.shape)) + " turned " + std::to_string(b.turns) +
      (b.flipped ? " flipped" : "");
}

/// Every shape in every turn, upright and flipped.
std::vector<block_ref> every_block() {
  std::vector<block_ref> out;
  for (const auto& info : genie::block_shape_catalogue())
    for (uint8_t v = 0; v < 8; ++v)
      out.push_back({info.id, static_cast<uint8_t>(v % 4), v >= 4});
  return out;
}

bool on_side(tile_face side, const vec3& p) {
  switch (side) {
  case tile_face::south:
    return p.y > 1.0f - 1e-5f;
  case tile_face::north:
    return p.y < 1e-5f;
  case tile_face::east:
    return p.x > 1.0f - 1e-5f;
  case tile_face::west:
    return p.x < 1e-5f;
  default:
    return p.z > 1.0f - 1e-5f;
  }
}

std::vector<block_face> faces_of(const block_shape& s) {
  std::vector<block_face> out;
  for (const auto& part : s.parts)
    out.insert(out.end(), part.begin(), part.end());
  return out;
}

vec3 middle_of(const std::vector<block_face>& faces) {
  vec3 sum;
  for (const block_face& f : faces)
    for (const vec3& p : f.p)
      sum = sum + p * (1.0f / static_cast<float>(faces.size() * 4));
  return sum;
}

} // namespace

TEST(BlockShape, IdsAndNamesAreStableAndUnique) {
  std::set<uint16_t> ids;
  std::set<std::string> names;
  for (const auto& info : genie::block_shape_catalogue()) {
    EXPECT_TRUE(ids.insert(info.id).second);
    EXPECT_TRUE(names.insert(info.name).second);
    EXPECT_EQ(genie::parse_block_shape(info.name), info.id);
    ASSERT_NE(genie::find_block_shape(info.id), nullptr);
    EXPECT_EQ(genie::find_block_shape(info.id)->name, info.name);
  }
  // Maps store these numbers.
  EXPECT_EQ(genie::parse_block_shape("cube"), 16);
  EXPECT_EQ(genie::parse_block_shape("ramp"), 20);
  EXPECT_EQ(genie::parse_block_shape("stairs"), 26);
  EXPECT_EQ(genie::parse_block_shape("rounded_edge"), 40);
  EXPECT_EQ(genie::parse_block_shape("card"), 41);
  EXPECT_EQ(genie::parse_block_shape("sheet"), 42);
  EXPECT_EQ(genie::parse_block_shape("thin_wall"), 0);
  EXPECT_FALSE(genie::parse_block_shape("teapot"));
}

TEST(BlockShape, PartsAreOrderedByTheDepthOfTheirMiddles) {
  // spec/72 GEO-2: the stored lists against sorting for the cell itself.
  for (const auto& info : genie::block_shape_catalogue())
    for (uint8_t v = 0; v < 8; ++v) {
      const auto& s = genie::shape_of({info.id, static_cast<uint8_t>(v & 3), v >= 4});
      if (s.parts.size() < 2) {
        EXPECT_TRUE(s.part_orders.empty()) << info.name;
        continue;
      }
      for (int h = 0; h < 8; ++h)
        for (const vec2 cell : {vec2{32, 32}, {32, 16}, {16, 32}, {33, 32}, {200, 16}}) {
          genie::view_2d view;
          view.heading = static_cast<genie::view_heading>(h);
          std::vector<std::pair<float, uint8_t>> depths;
          for (const auto& part : s.parts) {
            std::set<std::pair<long, long>> corners;
            vec2 sum;
            for (const block_face& f : part)
              for (const vec3& p : f.p)
                if (corners.emplace(std::lround(p.x * 1e4f), std::lround(p.y * 1e4f)).second)
                  sum = sum + p.xy();
            const vec2 middle = sum / static_cast<float>(corners.size());
            depths.emplace_back(
                view.turn_vector({middle.x * cell.x, middle.y * cell.y}).y, static_cast<uint8_t>(depths.size()));
          }
          std::stable_sort(
              depths.begin(), depths.end(), [](const auto& a, const auto& b) { return a.first < b.first - 1e-3f; });
          std::vector<uint8_t> expected;
          for (const auto& [depth, part] : depths)
            expected.push_back(part);
          EXPECT_EQ(s.parts_order(view.heading, cell), expected)
              << info.name << " turned " << (v & 3) << " heading " << h << " cell " << cell.x << "x" << cell.y;
        }
    }
}

TEST(BlockShape, PacksAndUnpacks) {
  EXPECT_EQ(genie::pack_block({}), 0);
  EXPECT_EQ(genie::unpack_block(0), block_ref{});
  for (const uint16_t shape : {0, 5, 15, 16, 40, 1023})
    for (uint8_t turns = 0; turns < 4; ++turns)
      for (const bool flipped : {false, true})
        for (const auto mode : {genie::block_collision::standard, genie::block_collision::solid,
                 genie::block_collision::from_tiles, genie::block_collision::none})
          for (const uint8_t color : {0, 1, 63}) {
            const block_ref b{shape, turns, flipped, mode, color};
            EXPECT_EQ(genie::unpack_block(genie::pack_block(b)), b);
            EXPECT_LT(genie::pack_block(b), 1 << 23);
          }
}

TEST(BlockShape, AnUnknownIdIsACube) {
  EXPECT_EQ(genie::find_block_shape(300), nullptr);
  EXPECT_EQ(genie::shape_of({300}).name, "cube");
}

TEST(BlockShape, FacesStayInTheCellAndPointOutward) {
  for (const block_ref& b : every_block()) {
    SCOPED_TRACE(label(b));
    const block_shape& s = genie::shape_of(b);
    for (const auto& part : s.parts) {
      const vec3 middle = middle_of(part);
      for (const block_face& f : part) {
        EXPECT_NEAR(f.normal.length(), 1.0f, 1e-4f);
        if (!s.flat)
          EXPECT_GT(f.normal.dot(middle_of({f}) - middle), 0.0f);
        for (size_t i = 0; i < 4; ++i) {
          for (const float c : {f.p[i].x, f.p[i].y, f.p[i].z, f.uv[i].x, f.uv[i].y}) {
            EXPECT_GE(c, -1e-4f);
            EXPECT_LE(c, 1.0f + 1e-4f);
          }
          EXPECT_NEAR(f.normal.dot(f.p[i] - f.p[0]), 0.0f, 1e-3f) << "not flat";
        }
      }
    }
  }
}

TEST(BlockShape, FacesOnASideOfTheCellShowWhatTheCubeShows) {
  int checked = 0;
  const auto check = [&](const block_shape& s) {
    for (const block_face& f : faces_of(s)) {
      if (!f.side || s.name == "column" || s.name == "pole" ||
          !std::all_of(f.p.begin(), f.p.end(), [&](const vec3& p) { return on_side(*f.side, p); }))
        continue;
      ++checked;
      for (size_t i = 0; i < 4; ++i)
        EXPECT_LT((f.uv[i] - genie::planar_block_uv(*f.side, f.p[i])).length(), 1e-4f);
    }
  };
  for (const block_ref& b : every_block()) {
    SCOPED_TRACE(label(b));
    check(genie::shape_of(b));
  }
  for (uint8_t sides = 1; sides < 16; ++sides)
    for (const tile_face side : kSides)
      if (sides & genie::block_side_bit(side))
        check(genie::thin_wall_panel(sides, side));
  EXPECT_GT(checked, 400);
}

TEST(BlockShape, NoPixelOfATileShowsTwice) {
  constexpr int kSize = 96;
  for (const auto& info : genie::block_shape_catalogue()) {
    SCOPED_TRACE(info.name);
    std::map<tile_face, std::vector<int>> used;
    for (const block_face& f : faces_of(*genie::find_block_shape(info.id))) {
      if (!f.side)
        continue;
      std::vector<int>& count = used.try_emplace(*f.side, static_cast<size_t>(kSize * kSize), 0).first->second;
      for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x) {
          const vec2 at{(static_cast<float>(x) + 0.5f) / kSize, (static_cast<float>(y) + 0.5f) / kSize};
          int left = 0, right = 0;
          for (size_t i = 0; i < 4; ++i) {
            const vec2 e = f.uv[(i + 1) % 4] - f.uv[i], to = at - f.uv[i];
            const float cross = e.x * to.y - e.y * to.x;
            left += cross < -1e-4f;
            right += cross > 1e-4f;
          }
          count[static_cast<size_t>(y * kSize + x)] += !(left && right);
        }
    }
    for (const auto& [side, count] : used) // edges may touch, areas may not
      EXPECT_LE(std::count_if(count.begin(), count.end(), [](int n) { return n > 1; }), kSize)
          << "side " << static_cast<int>(side);
  }
}

TEST(BlockShape, HeightAndOutlineFollowTheFaces) {
  const auto height = [](const char* name, vec2 at, uint8_t turns = 0) {
    return genie::shape_of({*genie::parse_block_shape(name), turns}).height_at(at);
  };
  EXPECT_NEAR(*height("cube", {0.3f, 0.7f}), 1.0f, 1e-4f);
  EXPECT_NEAR(*height("slab", {0.3f, 0.7f}), 0.5f, 1e-4f);
  EXPECT_NEAR(*height("wedge", {0.5f, 0.25f}), 0.75f, 1e-4f);        // rises to the north
  EXPECT_NEAR(*height("wedge", {0.75f, 0.5f}, 1), 0.75f, 1e-4f);     // and, turned right, to the east
  EXPECT_NEAR(*height("stairs", {0.5f, 0.9f}), 0.25f, 1e-4f);
  EXPECT_NEAR(*height("stairs", {0.5f, 0.1f}), 1.0f, 1e-4f);
  EXPECT_NEAR(*height("pyramid", {0.5f, 0.5f}), 1.0f, 1e-4f);
  EXPECT_FALSE(height("column", {0.1f, 0.1f}));
  for (const block_ref& b : every_block()) {
    SCOPED_TRACE(label(b));
    const block_shape& s = genie::shape_of(b);
    for (float y = 0.05f; y < 1.0f; y += 0.1f)
      for (float x = 0.05f; x < 1.0f; x += 0.1f) {
        const auto h = s.height_at({x, y});
        if (h) {
          EXPECT_TRUE(s.contains({x, y}, 1e-3f));
          EXPECT_LE(*h, s.top + 1e-4f);
        } else if (!s.flat) {
          EXPECT_FALSE(s.contains({x, y}, -0.02f));
        }
      }
  }
}

TEST(BlockShape, CoversTheSidesItFills) {
  constexpr uint8_t kSouth = 1, kWest = 2, kNorth = 4, kEast = 8;
  const auto covers = [](const char* name, uint8_t turns = 0, bool flipped = false) {
    return genie::shape_of({*genie::parse_block_shape(name), turns, flipped}).covers;
  };
  EXPECT_EQ(covers("cube"), kSouth | kWest | kNorth | kEast | genie::kCoversTop | genie::kCoversBottom);
  EXPECT_EQ(covers("wedge"), kNorth | genie::kCoversBottom);
  EXPECT_EQ(covers("wedge", 1), kEast | genie::kCoversBottom);
  EXPECT_EQ(covers("wedge", 0, true), kNorth | genie::kCoversTop);
  EXPECT_EQ(covers("slab"), genie::kCoversBottom);
  EXPECT_EQ(covers("slab", 0, true), genie::kCoversTop);
  EXPECT_EQ(covers("half"), kSouth);
  EXPECT_EQ(covers("stairs"), kNorth | genie::kCoversBottom);
  EXPECT_EQ(covers("rounded"), kNorth | kWest);
  EXPECT_EQ(covers("cylinder"), 0);
}

TEST(BlockShape, TheTopTileLiesOnShapesThatShowIt) {
  const auto takes = [](const char* name, bool flipped = false) {
    return genie::shape_of({*genie::parse_block_shape(name), 0, flipped}).takes_top_tile();
  };
  EXPECT_FALSE(takes("cube")); // its top is the floor above, as it always was
  EXPECT_TRUE(takes("slab"));
  EXPECT_TRUE(takes("wedge"));
  EXPECT_TRUE(takes("cylinder"));
  EXPECT_FALSE(takes("cone"));
  EXPECT_TRUE(takes("dome"));
  EXPECT_FALSE(takes("pyramid"));
  EXPECT_FALSE(takes("wedge", true));
}

TEST(BlockShape, ADomeShowsTheTopTileOnItsCap) {
  for (uint8_t turns = 0; turns < 4; ++turns) {
    const genie::block_shape& dome = genie::shape_of({*genie::parse_block_shape("dome"), turns});
    int cap = 0;
    for (const genie::block_face& f : dome.parts[0]) {
      if (f.normal.z < -0.5f)
        continue; // the bottom
      ASSERT_TRUE(f.side);
      EXPECT_EQ(*f.side == genie::tile_face::floor, f.normal.z > 0.9f);
      if (*f.side != genie::tile_face::floor)
        continue;
      ++cap;
      for (size_t i = 0; i < 4; ++i) { // from straight above, whichever way it is turned
        EXPECT_NEAR(f.uv[i].x, f.p[i].x, 1e-5f);
        EXPECT_NEAR(f.uv[i].y, f.p[i].y, 1e-5f);
      }
    }
    EXPECT_EQ(cap, 16);
    EXPECT_FLOAT_EQ(dome.top, 0.5f);
    EXPECT_FALSE(dome.walkable) << "it stays an obstacle";
  }
}

TEST(BlockShape, SilhouettesAreConvexAndSmall) {
  for (const block_ref& b : every_block())
    for (const bool east : {false, true}) {
      SCOPED_TRACE(label(b));
      const std::vector<vec2> hull = genie::shape_of(b).silhouette(east);
      EXPECT_GE(hull.size(), 3u);
      EXPECT_LE(hull.size(), 8u);
    }
  // A wedge rising to the north is a slope seen from the east, north on the right.
  const std::vector<vec2> wedge = genie::shape_of({*genie::parse_block_shape("wedge")}).silhouette(true);
  EXPECT_EQ(wedge.size(), 3u);
  EXPECT_TRUE(std::any_of(wedge.begin(), wedge.end(), [](vec2 p) { return p.x > 0.99f && p.y > 0.99f; }));
  EXPECT_FALSE(std::any_of(wedge.begin(), wedge.end(), [](vec2 p) { return p.x < 0.01f && p.y > 0.01f; }));
}

TEST(BlockShape, ThinWallsMeetInMitredCorners) {
  for (uint8_t sides = 1; sides < 16; ++sides)
    for (const tile_face side : kSides) {
      if (!(sides & genie::block_side_bit(side)))
        continue;
      const block_shape& s = genie::thin_wall_panel(sides, side);
      int with_slot = 0;
      for (const block_face& f : faces_of(s))
        if (f.side) {
          ++with_slot;
          EXPECT_EQ(*f.side, side);
          for (const vec3& p : f.p)
            EXPECT_TRUE(on_side(side, p));
        }
      EXPECT_EQ(with_slot, 1);
      // Panels never overlap: no point is inside two of them.
      for (const tile_face other : kSides)
        for (float t = 0.01f; t < 1.0f && other != side && (sides & genie::block_side_bit(other)); t += 0.02f)
          for (const vec2 at : {vec2{t, 0.03f}, vec2{t, 0.97f}, vec2{0.03f, t}, vec2{0.97f, t}})
            EXPECT_FALSE(s.contains(at, -1e-3f) && genie::thin_wall_panel(sides, other).contains(at, -1e-3f));
    }
}

TEST(BlockShape, RampsTurnAndRiseWithTheirRun) {
  for (uint8_t t = 0; t < 4; ++t)
    EXPECT_EQ(genie::ramp_turns_of(genie::ramp_face_of(t)), t);
  EXPECT_EQ(genie::ramp_face_of(0), tile_face::ramp_north);
  EXPECT_EQ(genie::ramp_face_of(1), tile_face::ramp_east);
  float high = 0.0f;
  for (const block_face& f : genie::ramp_faces(1, 0.25f, 0.5f))
    for (const vec3& p : f.p) {
      high = std::max(high, p.z);
      if (p.z > 0.4f) {
        EXPECT_NEAR(p.x, 1.0f, 1e-5f); // its high edge is to the east
      }
    }
  EXPECT_NEAR(high, 0.5f, 1e-5f);
}

TEST(BlockShape, GuideLinesAreTheOutlinesOfTheFaces) {
  const auto lines = [](const char* name, tile_face side) {
    return genie::block_guide_lines({*genie::parse_block_shape(name)}, side);
  };
  const auto length = [](const std::vector<std::array<vec2, 2>>& all) {
    float sum = 0.0f;
    for (const auto& l : all)
      sum += (l[1] - l[0]).length();
    return sum;
  };
  EXPECT_NEAR(length(lines("cube", tile_face::south)), 4.0f, 1e-3f);
  EXPECT_NEAR(length(lines("wedge", tile_face::east)), 2.0f + std::sqrt(2.0f), 1e-3f);
  EXPECT_TRUE(lines("wedge", tile_face::south).empty());
  EXPECT_TRUE(lines("pyramid", tile_face::floor).empty());
  // The side of stairs is one surface: its outline has no line between steps.
  EXPECT_NEAR(length(lines("stairs", tile_face::east)), 4.0f, 1e-3f);
  // The top shows the edge of each step: four sides and three lines.
  EXPECT_NEAR(length(lines("stairs", tile_face::floor)), 7.0f, 1e-3f);
  // Turned, the lines go with the shape to another side.
  EXPECT_NEAR(length(genie::block_guide_lines({21, 1}, tile_face::south)), 2.0f + std::sqrt(2.0f), 1e-3f);
  // Every line runs along an edge of a face that shows the slot.
  for (const block_ref& b : every_block())
    for (const tile_face side : {tile_face::floor, tile_face::south, tile_face::west, tile_face::north, tile_face::east}) {
      const block_shape& s = genie::shape_of(b);
      const uint8_t bit = side == tile_face::floor ? genie::kCoversTop : genie::block_side_bit(side);
      EXPECT_EQ(genie::block_guide_lines(b, side).empty(), !(s.shows & bit)) << label(b);
    }
}

TEST(BlockShape, AReferenceTileHasTheAskedSize) {
  const std::vector<uint8_t> px = genie::block_guide_pixels({16}, tile_face::south, 32);
  ASSERT_EQ(px.size(), 32u * 32u * 4u);
  const auto alpha = [&](int x, int y) { return px[static_cast<size_t>((y * 32 + x) * 4 + 3)]; };
  for (int i = 0; i < 32; ++i) {
    EXPECT_EQ(alpha(i, 0), 255);
    EXPECT_EQ(alpha(i, 31), 255);
    EXPECT_EQ(alpha(0, i), 255);
    EXPECT_EQ(alpha(31, i), 255);
  }
  EXPECT_EQ(alpha(16, 16), 0);
}

TEST(BlockShape, FormShadingTellsTheSidesApart) {
  const float top = genie::block_form_shade({0, 0, 1}), left = genie::block_form_shade({-0.7071f, 0.7071f, 0}),
              right = genie::block_form_shade({0.7071f, 0.7071f, 0});
  EXPECT_GT(top, left);
  EXPECT_GT(left, right);
  EXPECT_LE(top, 1.0f);
}

TEST(BlockShape, FlatShapesHaveNoThicknessAndACardTurnsToTheViewer) {
  const block_shape& sheet = genie::shape_of({*genie::parse_block_shape("sheet")});
  ASSERT_TRUE(sheet.flat);
  ASSERT_EQ(faces_of(sheet).size(), 2u) << "a front and a back";
  EXPECT_EQ(&genie::shape_seen(sheet, genie::view_heading::east), &sheet);
  // Edge on, bodies still meet a thin strip.
  float left = 1.0f, right = 0.0f;
  for (const vec2 p : sheet.silhouette(true)) {
    left = std::min(left, p.x);
    right = std::max(right, p.x);
  }
  EXPECT_NEAR(right - left, 1.0f / 16.0f, 1e-4f);

  const block_shape& card = genie::shape_of({*genie::parse_block_shape("card")});
  ASSERT_TRUE(card.faces_view);
  EXPECT_EQ(card.covers, 0);
  const tile_face front[] = {tile_face::south, tile_face::west, tile_face::north, tile_face::east};
  for (int h = 0; h < 8; ++h) {
    genie::view_2d view;
    view.heading = static_cast<genie::view_heading>(h);
    const block_shape& seen = genie::shape_seen(card, view.heading);
    ASSERT_EQ(faces_of(seen).size(), 1u);
    const block_face f = faces_of(seen)[0];
    EXPECT_EQ(f.side, front[h % 4]);
    const vec2 normal = view.turn_vector({f.normal.x, f.normal.y});
    EXPECT_NEAR(normal.x, 0.0f, 1e-5f);
    EXPECT_NEAR(normal.y, 1.0f, 1e-5f) << "toward the viewer";
    const vec2 across = view.turn_vector(f.p[1].xy() - f.p[0].xy());
    EXPECT_NEAR(across.x, 1.0f, 1e-5f) << "its picture runs left to right, one cell wide";
    for (const vec2 p : seen.foot)
      EXPECT_TRUE(p.x > -1e-4f && p.y > -1e-4f && p.x < 1.0f + 1e-4f && p.y < 1.0f + 1e-4f);
  }
}
