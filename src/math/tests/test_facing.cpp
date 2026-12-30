// MIT License © 2026 Binary Dice Games
/// @file test_facing.cpp
/// @brief genie::facing and direction_slot() (spec/64_directional_sprites
///        section 2.3).
#include <gtest/gtest.h>

#include "src/math/facing.hpp"

#include <limits>

namespace genie = bdg::genie;

using genie::facing;
using genie::view_heading;
using genie::view_pitch;

namespace {

/// The slot of a direction on the screen: 0 is down, then counterclockwise.
int screen_slot(genie::vec2 v) {
  return static_cast<int>(genie::nearest_facing(v, facing::south, 16));
}

genie::view_2d make_view(view_heading direction, view_pitch pitch) {
  genie::view_2d v;
  v.pitch = pitch;
  v.heading = genie::heading_for(direction, pitch);
  return v;
}

constexpr view_heading kQuarters[] = {
    view_heading::north, view_heading::east, view_heading::south, view_heading::west};

} // namespace

TEST(Facing, SlotIsWhereTheFacingPointsOnScreen) {
  for (const view_pitch pitch : {view_pitch::top, view_pitch::side, view_pitch::isometric})
    for (const view_heading direction : kQuarters)
      for (int i = 0; i < genie::kDirectionSlots; ++i) {
        const auto f = static_cast<facing>(i);
        const auto view = make_view(direction, pitch);
        // Before an isometric view's 2:1 squash.
        const genie::vec2 on_screen = view.turn_vector(genie::facing_vector(f));
        EXPECT_EQ(genie::direction_slot(f, genie::view_turn(view.heading)), screen_slot(on_screen))
            << "facing " << i << " " << genie::view_heading_name(direction) << " " << genie::view_pitch_name(pitch);
      }
}

TEST(Facing, MirroredSlotIsTheLeftRightOppositeOfWhatShows) {
  // Drawn mirrored, slot s shows direction (16 - s) & 15. An object whose
  // scale mirrors it looks to the mirrored facing in the north view, and
  // must go on turning the right way in every other one.
  for (int h = 0; h < 8; ++h)
    for (int i = 0; i < genie::kDirectionSlots; ++i) {
      const int turn = genie::view_turn(static_cast<view_heading>(h));
      const auto f = static_cast<facing>(i);
      const auto looks = static_cast<facing>((16 - i) & 15);
      const int shown = (16 - genie::direction_slot(f, turn, /*mirrored=*/true)) & 15;
      EXPECT_EQ(shown, genie::direction_slot(looks, turn));
    }
}

TEST(Facing, NearestFacingRoundsToEighths) {
  for (int i = 0; i < genie::kDirectionSlots; i += 2) {
    const auto f = static_cast<facing>(i);
    const genie::vec2 v = genie::facing_vector(f);
    EXPECT_EQ(genie::nearest_facing({v.x * 250.0f, v.y * 250.0f}, facing::north), f);
  }
  EXPECT_EQ(genie::nearest_facing({1.0f, 0.3f}, facing::north), facing::east);
  EXPECT_EQ(genie::nearest_facing({1.0f, 0.5f}, facing::north), facing::south_east);
  EXPECT_EQ(genie::nearest_facing({0.0f, 0.0f}, facing::west), facing::west);
  EXPECT_EQ(genie::nearest_facing({std::numeric_limits<float>::quiet_NaN(), 1.0f}, facing::west), facing::west);
}

TEST(Facing, NearestFacingChoosesFromAsManyAsAsked) {
  for (int i = 0; i < genie::kDirectionSlots; ++i) {
    const auto f = static_cast<facing>(i);
    const genie::vec2 v = genie::facing_vector(f);
    EXPECT_EQ(genie::nearest_facing({v.x * 250.0f, v.y * 250.0f}, facing::north, 16), f);
  }
  EXPECT_EQ(genie::nearest_facing({1.0f, 0.3f}, facing::north, 16), facing::east_south_east);
  EXPECT_EQ(genie::nearest_facing({-0.4f, 1.0f}, facing::north, 16), facing::south_south_west);
  EXPECT_EQ(genie::nearest_facing({1.0f, 0.9f}, facing::north, 4), facing::east);
  EXPECT_EQ(genie::nearest_facing({-1.0f, -1.1f}, facing::south, 4), facing::north);
}

TEST(Facing, FacingsAddUp) {
  EXPECT_EQ(facing::east + facing::south, facing::east);
  EXPECT_EQ(facing::east + facing::east, facing::north);
  EXPECT_EQ(facing::south_west + facing::south_east, facing::south);
  EXPECT_EQ(facing::south_south_west + facing::south_south_east, facing::south);
  EXPECT_EQ(facing::east_south_east + facing::south_south_east, facing::east);
}
