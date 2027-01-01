// MIT License © 2026 Binary Dice Games
/// @file test_receding_card.cpp
/// @brief Sprites that run away from the viewer
///        (spec/49_fake_perspective/DESIGN.md section 3.10).
#include "src/scene/receding_card.hpp"
#include "src/server/genie_registry.hpp"

#include <gtest/gtest.h>

using namespace bdg::bison;

namespace genie = bdg::genie;

using genie::receding_card;
using genie::transform2d;
using genie::vec2;
using genie::view_2d;

namespace {

/// A door 32 long and 16 high, 6 wide, in a wall through (200, 100): its
/// picture is 48 high.
struct RecedingCard : public ::testing::Test {
  void SetUp() override {
    genie::register_engine_classes();
    sprite_ = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
    (*sprite_)["width"_key] = 6.0f;
    (*sprite_)["height"_key] = 48.0f;
    (*sprite_)["pivot"_key] = std::vector<float>{0.5f, 32.0f / 48.0f};
    (*sprite_)["ground_depth"_key] = 32.0f;
    view_.size = {640.0f, 360.0f};
    view_.camera = {50.0f, 80.0f};
    view_.perspective = 0.2f;
    view_.lean = 1.0f;
  }

  std::optional<receding_card> card(const view_2d& view) const {
    return genie::receding_card_of(*sprite_, {}, transform2d{1, 0, 0, 1, 200.0f, 100.0f}, {}, view);
  }

  std::shared_ptr<genie::sprite_component> sprite_;
  view_2d view_;
};

} // namespace

TEST_F(RecedingCard, StandsWithItsFloorPointInTheMiddleOfItsDepth) {
  const auto c = card(view_);
  ASSERT_TRUE(c);
  EXPECT_FLOAT_EQ(c->near_y, 116.0f);
  EXPECT_FLOAT_EQ(c->height, 16.0f);
  const auto foot = c->at({200.0f, 116.0f}), edge = c->at({200.0f, 100.0f}), far = c->at({200.0f, 68.0f});
  EXPECT_FLOAT_EQ(foot.ground.y, 116.0f);
  EXPECT_FLOAT_EQ(foot.z, 0.0f);
  EXPECT_FLOAT_EQ(edge.ground.y, 116.0f);
  EXPECT_FLOAT_EQ(edge.z, 16.0f);
  EXPECT_FLOAT_EQ(far.ground.y, 84.0f);
  EXPECT_FLOAT_EQ(far.z, 16.0f);
}

TEST_F(RecedingCard, FollowsTheWallItStandsIn) {
  const auto c = card(view_);
  ASSERT_TRUE(c);
  // The edges of a wall's top at its two ends.
  for (const float y : {116.0f, 84.0f}) {
    const vec2 wall = view_.to_clip_raised({203.0f, y}, {203.0f, y - 16.0f});
    const vec2 door = c->to_clip(view_, {203.0f, y - 16.0f});
    EXPECT_FLOAT_EQ(door.x, wall.x);
    EXPECT_FLOAT_EQ(door.y, wall.y);
  }
  EXPECT_LT(c->to_clip(view_, {200.0f, 68.0f}).x, c->to_clip(view_, {200.0f, 100.0f}).x - 0.01f) << "it slants";
}

TEST_F(RecedingCard, IsAnOrdinaryCardWithoutPerspective) {
  view_.perspective = 0.0f;
  const auto c = card(view_);
  ASSERT_TRUE(c);
  for (const vec2 p : {vec2{197.0f, 68.0f}, {203.0f, 100.0f}, {200.0f, 110.0f}, {200.0f, 118.0f}}) {
    EXPECT_FLOAT_EQ(c->to_clip(view_, p).x, view_.to_clip(p).x);
    EXPECT_FLOAT_EQ(c->to_clip(view_, p).y, view_.to_clip(p).y);
  }
}

TEST_F(RecedingCard, IsPickedWhereItIsDrawn) {
  const auto c = card(view_);
  ASSERT_TRUE(c);
  for (const vec2 p : {vec2{198.0f, 70.0f}, {202.0f, 90.0f}, {198.0f, 104.0f}, {202.0f, 115.0f}}) {
    const vec2 clip = c->to_clip(view_, p);
    const vec2 back = c->from_screen(view_, {(clip.x + 1.0f) * 320.0f, (clip.y + 1.0f) * 180.0f});
    EXPECT_NEAR(back.x, p.x, 0.01f);
    EXPECT_NEAR(back.y, p.y, 0.01f);
  }
}

TEST_F(RecedingCard, OnlyUprightSpritesInATopViewHaveOne) {
  view_2d side = view_;
  side.pitch = genie::view_pitch::side;
  EXPECT_FALSE(card(side));
  view_2d isometric = view_;
  isometric.pitch = genie::view_pitch::isometric;
  isometric.heading = genie::view_heading::north_west;
  EXPECT_FALSE(card(isometric));
  (*sprite_)["ground_orientation"_key] = "Flat"_key;
  EXPECT_FALSE(card(view_));
  (*sprite_)["ground_orientation"_key] = "Upright"_key;
  (*sprite_)["ground_depth"_key] = 0.0f;
  EXPECT_FALSE(card(view_));
}
