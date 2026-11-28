// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/math/field_vector_view.hpp"
#include "src/server/genie_registry.hpp"

#include <ui/ui_element.hpp>
#include <ui/ui_importer.hpp>

using namespace bdg::bison;
using bdg::wish::ui_element;

namespace genie = bdg::genie;
namespace wish = bdg::wish;

namespace {

class ViewportTest : public ::testing::Test {
 protected:
  void SetUp() override { genie::register_engine_classes(); }
};

} // namespace

// ── Registration / inheritance from Element ──────────────────────────────────

TEST_F(ViewportTest, CanBeInstantiatedAndInheritsElementFields) {
  auto obj = dynamic::instantiate("wish"_key, "Viewport"_key);
  auto* cls = obj.findField(dynamic::CLASS);
  ASSERT_NE(cls, nullptr);
  EXPECT_EQ(cls->as<bdg::bison::key_t>(), "Viewport"_key);

  auto* visible = obj.findField("visible"_key);
  ASSERT_NE(visible, nullptr);
  EXPECT_TRUE(visible->is<bool>());
  EXPECT_TRUE(visible->as<bool>());

  auto* children = obj.findField("children"_key);
  ASSERT_NE(children, nullptr);
  EXPECT_TRUE(children->is<dynamic_ptr>());

  auto* order = obj.findField("order"_key);
  ASSERT_NE(order, nullptr);
  EXPECT_TRUE(order->is<int32_t>());
}

// ── Viewport-specific fields ──────────────────────────────────────────────────

TEST_F(ViewportTest, HasSceneField) {
  auto obj = dynamic::instantiate("wish"_key, "Viewport"_key);
  auto* f = obj.findField("scene"_key);
  ASSERT_NE(f, nullptr);
  EXPECT_TRUE(f->is<std::string>());
  EXPECT_EQ(f->as<std::string>(), "");
}

TEST_F(ViewportTest, HasCameraFieldsDefaultingCorrectly) {
  auto obj = dynamic::instantiate("wish"_key, "Viewport"_key);
  auto* camera_position_field = obj.findField("camera_position"_key);
  ASSERT_NE(camera_position_field, nullptr);
  genie::vec2 camera_position = static_cast<genie::vec2>(genie::vec2_field_view(*camera_position_field));
  EXPECT_EQ(camera_position, (genie::vec2{0.0f, 0.0f}));
  EXPECT_FLOAT_EQ(obj.findField("camera_zoom"_key)->as<float>(), 1.0f);
}

TEST_F(ViewportTest, HasIntegerDimensions) {
  auto obj = dynamic::instantiate("wish"_key, "Viewport"_key);
  EXPECT_TRUE(obj.findField("width"_key)->is<int32_t>());
  EXPECT_TRUE(obj.findField("height"_key)->is<int32_t>());
}

TEST_F(ViewportTest, HasGammaFieldDefaultingToOne) {
  auto obj = dynamic::instantiate("wish"_key, "Viewport"_key);
  EXPECT_FLOAT_EQ(obj.findField("gamma"_key)->as<float>(), 1.0f);
}

TEST_F(ViewportTest, HasNoRenderModeField) {
  auto obj = dynamic::instantiate("wish"_key, "Viewport"_key);
  EXPECT_EQ(obj.findField("render_mode"_key), nullptr);
}

TEST_F(ViewportTest, LegacyRenderModeFieldStillImports) {
  auto result = wish::import_json(
      R"({"type": "Viewport", "scene": "main", "width": 64, "height": 64, "render_mode": "Forward"})");
  auto& view = result[""];
  ASSERT_NE(view, nullptr);
  EXPECT_EQ((*view)["scene"_key].as<std::string>(), "main");
}

// ── Composition with an existing wish widget ──────────────────────────────────

TEST_F(ViewportTest, CanBeAddedAsChildOfWindow) {
  constexpr auto desc = R"({
    "type": "Window",
    "children": {
      "view": { "type": "Viewport", "scene": "main", "width": 640, "height": 480 }
    }
  })";

  auto result = wish::import_json(desc);
  auto& win = result[""];
  ASSERT_NE(win, nullptr);

  auto& view = result["view"];
  ASSERT_NE(view, nullptr);
  EXPECT_EQ((*view)["scene"_key].as<std::string>(), "main");
  EXPECT_EQ((*view)["width"_key].as<int32_t>(), 640);
  EXPECT_EQ((*view)["height"_key].as<int32_t>(), 480);
}
