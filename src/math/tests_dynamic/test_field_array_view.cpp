// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/math/field_array_view.hpp"

using namespace bdg::bison;
using bdg::genie::field_array_view;
using bdg::genie::rect;
using bdg::genie::rect_array_view;
using bdg::genie::transform2d;
using bdg::genie::transform2d_array_view;
using bdg::genie::vec2;
using bdg::genie::vec2_array_view;

TEST(FieldArrayViewTest, UnsetFieldStartsEmpty) {
  dynamic obj;
  vec2_array_view points(obj["points"_key]);
  EXPECT_EQ(points.size(), 0U);
  EXPECT_TRUE(points.empty());
}

TEST(FieldArrayViewTest, PushBackAndIndexRoundTripsVec2) {
  dynamic obj;
  vec2_array_view points(obj["points"_key]);

  points.push_back({1.0f, 2.0f});
  points.push_back({3.0f, 4.0f});

  ASSERT_EQ(points.size(), 2U);
  EXPECT_EQ(points[0], (vec2{1.0f, 2.0f}));
  EXPECT_EQ(points[1], (vec2{3.0f, 4.0f}));

  // Backed directly by the field's float vector -- no separate copy.
  const auto& floats = obj["points"_key].as<std::vector<float>>();
  ASSERT_EQ(floats.size(), 4U);
  EXPECT_FLOAT_EQ(floats[2], 3.0f);
  EXPECT_FLOAT_EQ(floats[3], 4.0f);
}

TEST(FieldArrayViewTest, ResizeZeroInitializesNewElements) {
  dynamic obj;
  rect_array_view rects(obj["rects"_key]);

  rects.resize(2);
  ASSERT_EQ(rects.size(), 2U);
  EXPECT_EQ(rects[0].min, (vec2{0.0f, 0.0f}));
  EXPECT_EQ(rects[0].max, (vec2{0.0f, 0.0f}));
  EXPECT_EQ(rects[1].min, (vec2{0.0f, 0.0f}));
  EXPECT_EQ(rects[1].max, (vec2{0.0f, 0.0f}));
}

TEST(FieldArrayViewTest, MutationThroughSpanIsVisibleViaIndex) {
  dynamic obj;
  transform2d_array_view transforms(obj["transforms"_key]);
  transforms.resize(1);

  transforms[0] = transform2d::from_trs({5.0f, 6.0f}, 0.0f, {1.0f, 1.0f});

  EXPECT_FLOAT_EQ(transforms[0].tx, 5.0f);
  EXPECT_FLOAT_EQ(transforms[0].ty, 6.0f);
}

TEST(FieldArrayViewTest, IterationVisitsEveryElement) {
  dynamic obj;
  vec2_array_view points(obj["points"_key]);
  points.push_back({1.0f, 1.0f});
  points.push_back({2.0f, 2.0f});
  points.push_back({3.0f, 3.0f});

  float sum = 0.0f;
  for (const vec2& p : points) sum += p.x;
  EXPECT_FLOAT_EQ(sum, 6.0f);
}

TEST(FieldArrayViewTest, AsArrayGivesReadOnlySpanFromConstField) {
  dynamic obj;
  vec2_array_view points(obj["points"_key]);
  points.push_back({7.0f, 8.0f});

  const dynamic& const_obj = obj;
  std::span<const vec2> view = bdg::genie::as_array<vec2>(const_obj["points"_key]);
  ASSERT_EQ(view.size(), 1U);
  EXPECT_EQ(view[0], (vec2{7.0f, 8.0f}));
}
