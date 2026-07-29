// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/math/field_array_view.hpp"
#include "src/math/field_vector_view.hpp"

using namespace bdg::bison;
using bdg::genie::as_vector;
using bdg::genie::color4;
using bdg::genie::color4_field_view;
using bdg::genie::field_vector_view;
using bdg::genie::vec2;
using bdg::genie::vec2_array_view;
using bdg::genie::vec2_field_view;

TEST(FieldVectorViewTest, UnsetFieldReadsAsZeroAndPopulatesField) {
  dynamic obj;
  vec2_field_view position(obj["position"_key]);

  EXPECT_EQ(static_cast<vec2>(position), (vec2{0.0f, 0.0f}));

  // Reading through the view coerced the previously-unset field to N
  // zero-initialized floats.
  const auto& floats = obj["position"_key].as<std::vector<float>>();
  ASSERT_EQ(floats.size(), 2U);
  EXPECT_FLOAT_EQ(floats[0], 0.0f);
  EXPECT_FLOAT_EQ(floats[1], 0.0f);
}

TEST(FieldVectorViewTest, WriteRoundTripsThroughUnderlyingField) {
  dynamic obj;
  vec2_field_view position(obj["position"_key]);

  position = vec2{3.0f, 4.0f};

  EXPECT_EQ(static_cast<vec2>(position), (vec2{3.0f, 4.0f}));

  const auto& floats = obj["position"_key].as<std::vector<float>>();
  ASSERT_EQ(floats.size(), 2U);
  EXPECT_FLOAT_EQ(floats[0], 3.0f);
  EXPECT_FLOAT_EQ(floats[1], 4.0f);
}

TEST(FieldVectorViewTest, SpanExposesUnderlyingFloatsMutably) {
  dynamic obj;
  color4_field_view tint(obj["tint"_key]);

  tint.span()[0] = 1.0f;
  tint.span()[3] = 0.5f;

  EXPECT_EQ(static_cast<color4>(tint), (color4{1.0f, 0.0f, 0.0f, 0.5f}));
}

TEST(FieldVectorViewTest, DoesNotInterfereWithFieldArrayViewOfSameType) {
  dynamic obj;
  vec2_field_view single_position(obj["position"_key]);
  vec2_array_view points(obj["points"_key]);

  single_position = vec2{1.0f, 2.0f};
  points.push_back({10.0f, 20.0f});
  points.push_back({30.0f, 40.0f});

  // Each adaptor's field keeps its own independent shape/size.
  EXPECT_EQ(static_cast<vec2>(single_position), (vec2{1.0f, 2.0f}));
  ASSERT_EQ(points.size(), 2U);
  EXPECT_EQ(points[0], (vec2{10.0f, 20.0f}));
  EXPECT_EQ(points[1], (vec2{30.0f, 40.0f}));

  const auto& position_floats = obj["position"_key].as<std::vector<float>>();
  const auto& points_floats = obj["points"_key].as<std::vector<float>>();
  EXPECT_EQ(position_floats.size(), 2U);
  EXPECT_EQ(points_floats.size(), 4U);
}

TEST(FieldVectorViewTest, AsVectorGivesReadOnlyValueFromConstField) {
  dynamic obj;
  vec2_field_view position(obj["position"_key]);
  position = vec2{7.0f, 8.0f};

  const dynamic& const_obj = obj;
  EXPECT_EQ(as_vector<vec2>(const_obj["position"_key]), (vec2{7.0f, 8.0f}));
}

TEST(FieldVectorViewTest, AsVectorThrowsIfFieldIsUnset) {
  dynamic obj;
  const dynamic& const_obj = obj;
  EXPECT_THROW(as_vector<vec2>(const_obj["position"_key]), std::runtime_error);
}
