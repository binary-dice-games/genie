// MIT License © 2026 Binary Dice Games
// Layer "camera_distance"/"screen_space" fields, projection helpers and their
// persistence (spec/25_camera_parallax/PLAN.md step 2).
#include <gtest/gtest.h>

#include "src/scene/layer.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"

#include <context/context.hpp>
#include "src/rmi/shared/ids.hpp"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <string>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace bison = bdg::bison;

namespace {

constexpr float kEps = 1e-4f;

class LayerParallaxTest : public ::testing::Test {
 protected:
  void SetUp() override { genie::register_engine_classes(); }

  static std::shared_ptr<genie::layer> make_layer() {
    return dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  }
};

struct LayerParallaxSerializationTest : public LayerParallaxTest {
  wish::sync_context_ptr sync_sess;
  std::filesystem::path resource_dir;

  void SetUp() override {
    LayerParallaxTest::SetUp();
    sync_sess = std::make_shared<wish::sync_context>(
        std::in_place, std::make_unique<wish::context>(bdg::bison::rmi::shared::generate_id()));
    resource_dir = wish::context_wlock{*sync_sess}->resource_dir;
  }

  genie::layer* loaded_layer(const genie::scene_ptr& loaded, bison::key_t name) {
    auto* layers = (*loaded)["layers"_key].as<dynamic_ptr>().get();
    return dynamic_cast<genie::layer*>(layers->findField<dynamic_ptr>(name)->get());
  }
};

} // namespace

// ── Fields and accessors ──────────────────────────────────────────────────

TEST_F(LayerParallaxTest, CameraDistanceDefaultsToOne) {
  auto lyr = make_layer();
  EXPECT_FLOAT_EQ(lyr->camera_distance(), 1.0f);
  EXPECT_FALSE(lyr->screen_space());
  EXPECT_FLOAT_EQ(lyr->parallax_scale(), 1.0f);
}

TEST_F(LayerParallaxTest, CameraDistanceClampsNonPositiveAndNaN) {
  auto lyr = make_layer();
  (*lyr)["camera_distance"_key] = 0.0f;
  EXPECT_FLOAT_EQ(lyr->camera_distance(), genie::layer::kMinCameraDistance);
  (*lyr)["camera_distance"_key] = -5.0f;
  EXPECT_FLOAT_EQ(lyr->camera_distance(), genie::layer::kMinCameraDistance);
  (*lyr)["camera_distance"_key] = std::numeric_limits<float>::quiet_NaN();
  EXPECT_FLOAT_EQ(lyr->camera_distance(), 1.0f);
  (*lyr)["camera_distance"_key] = std::numeric_limits<float>::infinity();
  EXPECT_TRUE(std::isfinite(lyr->camera_distance()));
  EXPECT_TRUE(std::isfinite(lyr->parallax_scale()));
}

TEST_F(LayerParallaxTest, ParallaxScaleIsInverseDistance) {
  auto lyr = make_layer();
  (*lyr)["camera_distance"_key] = 4.0f;
  EXPECT_FLOAT_EQ(lyr->parallax_scale(), 0.25f);
}

TEST_F(LayerParallaxTest, ScreenSpaceParallaxScaleIsOne) {
  auto lyr = make_layer();
  (*lyr)["camera_distance"_key] = 4.0f;
  (*lyr)["screen_space"_key] = true;
  EXPECT_TRUE(lyr->screen_space());
  EXPECT_FLOAT_EQ(lyr->parallax_scale(), 1.0f);
}

// ── Projection helpers ────────────────────────────────────────────────────

TEST_F(LayerParallaxTest, LayerToViewAndViewToLayerRoundTrip) {
  auto lyr = make_layer();
  (*lyr)["camera_distance"_key] = 2.0f;
  genie::vec2 camera{100.0f, -40.0f};
  genie::vec2 p{300.0f, 60.0f};

  genie::vec2 view = lyr->layer_to_view(p, camera);
  EXPECT_NEAR(view.x, 100.0f + 200.0f * 0.5f, kEps);
  EXPECT_NEAR(view.y, -40.0f + 100.0f * 0.5f, kEps);
  genie::vec2 back = lyr->view_to_layer(view, camera);
  EXPECT_NEAR(back.x, p.x, kEps);
  EXPECT_NEAR(back.y, p.y, kEps);

  (*lyr)["screen_space"_key] = true;
  view = lyr->layer_to_view(p, camera);
  EXPECT_NEAR(view.x, 400.0f, kEps);
  EXPECT_NEAR(view.y, 20.0f, kEps);
  back = lyr->view_to_layer(view, camera);
  EXPECT_NEAR(back.x, p.x, kEps);
  EXPECT_NEAR(back.y, p.y, kEps);
}

TEST_F(LayerParallaxTest, ProjectionMethodsReachableViaGenericBisonDispatch) {
  auto lyr = make_layer();
  (*lyr)["camera_distance"_key] = 2.0f;
  dynamic& dyn = *lyr;

  EXPECT_FLOAT_EQ(dyn.call("parallax_scale"_key, dynamic{})["value"_key].as<float>(), 0.5f);

  dynamic params;
  params["x"_key] = 300.0f;
  params["y"_key] = 60.0f;
  params["camera_x"_key] = 100.0f;
  params["camera_y"_key] = -40.0f;
  dynamic view = dyn.call("layer_to_view"_key, params);
  EXPECT_NEAR(view["x"_key].as<float>(), 200.0f, kEps);
  EXPECT_NEAR(view["y"_key].as<float>(), 10.0f, kEps);

  params["x"_key] = view["x"_key].as<float>();
  params["y"_key] = view["y"_key].as<float>();
  dynamic back = dyn.call("view_to_layer"_key, params);
  EXPECT_NEAR(back["x"_key].as<float>(), 300.0f, kEps);
  EXPECT_NEAR(back["y"_key].as<float>(), 60.0f, kEps);
}

TEST_F(LayerParallaxTest, PerspectiveFlagTurnsTheCameraTiltOffPerLayer) {
  // spec/49_fake_perspective: a layer follows the camera's ground perspective
  // unless its "perspective" flag is off; screen-space layers never do.
  genie::view_2d base{{50.0f, 20.0f}, 2.0f, {640.0f, 480.0f}, {}, 0.4f};
  auto lyr = make_layer();
  EXPECT_TRUE(lyr->perspective_enabled());
  EXPECT_FLOAT_EQ(genie::layer_view(base, *lyr).perspective, 0.4f);

  (*lyr)["perspective"_key] = false;
  EXPECT_FALSE(lyr->perspective_enabled());
  genie::view_2d v = genie::layer_view(base, *lyr);
  EXPECT_FLOAT_EQ(v.perspective, 0.0f);
  EXPECT_FLOAT_EQ(v.zoom, 2.0f); // only the tilt changes, not the parallax
  const genie::vec2 p{100.0f, 300.0f};
  EXPECT_FLOAT_EQ(v.to_screen(p).y, (p.y - 20.0f) * 2.0f + 240.0f); // orthographic again

  (*lyr)["perspective"_key] = true;
  (*lyr)["screen_space"_key] = true;
  EXPECT_FLOAT_EQ(genie::layer_view(base, *lyr).perspective, 0.0f);
}

TEST_F(LayerParallaxTest, LayerViewSelectsScaledOrFixedView) {
  genie::view_2d base{{50.0f, 20.0f}, 2.0f, {640.0f, 480.0f}, {}};
  auto lyr = make_layer();

  genie::view_2d v = genie::layer_view(base, *lyr);
  EXPECT_FLOAT_EQ(v.zoom, 2.0f);
  EXPECT_FLOAT_EQ(v.camera.x, 50.0f);

  (*lyr)["camera_distance"_key] = 4.0f;
  v = genie::layer_view(base, *lyr);
  EXPECT_FLOAT_EQ(v.zoom, 0.5f);
  EXPECT_FLOAT_EQ(v.camera.x, 50.0f);

  (*lyr)["screen_space"_key] = true;
  v = genie::layer_view(base, *lyr);
  EXPECT_FLOAT_EQ(v.zoom, 2.0f);
  EXPECT_FLOAT_EQ(v.camera.x, 0.0f);
  EXPECT_FLOAT_EQ(v.camera.y, 0.0f);
}

// ── Persistence ───────────────────────────────────────────────────────────

TEST_F(LayerParallaxSerializationTest, LayerParallaxFieldsRoundTrip) {
  auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  auto far_layer = make_layer();
  (*far_layer)["camera_distance"_key] = 3.5f;
  auto sky_layer = make_layer();
  (*sky_layer)["screen_space"_key] = true;
  s->add_layer("far"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(far_layer)});
  s->add_layer("sky"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(sky_layer)});
  s->save("parallax.scene", resource_dir);

  auto loaded = genie::scene::load("parallax.scene", resource_dir);
  ASSERT_NE(loaded, nullptr);
  auto* far_loaded = loaded_layer(loaded, "far"_key);
  auto* sky_loaded = loaded_layer(loaded, "sky"_key);
  ASSERT_NE(far_loaded, nullptr);
  ASSERT_NE(sky_loaded, nullptr);
  EXPECT_FLOAT_EQ(far_loaded->camera_distance(), 3.5f);
  EXPECT_FALSE(far_loaded->screen_space());
  EXPECT_TRUE(sky_loaded->screen_space());
}

TEST_F(LayerParallaxSerializationTest, LegacySceneLoadsAtDistanceOne) {
  // A scene file written before these fields existed has no
  // "camera_distance"/"screen_space" entries on its layers.
  auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  s->add_layer("game"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(make_layer())});
  s->save("legacy.scene", resource_dir);
  std::string text;
  {
    std::ifstream in(resource_dir / "legacy.scene", std::ios::binary);
    text.assign(std::istreambuf_iterator<char>(in), {});
  }
  ASSERT_EQ(text.find("camera_distance"), std::string::npos);

  auto loaded = genie::scene::load("legacy.scene", resource_dir);
  ASSERT_NE(loaded, nullptr);
  auto* lyr = loaded_layer(loaded, "game"_key);
  ASSERT_NE(lyr, nullptr);
  EXPECT_FLOAT_EQ(lyr->camera_distance(), 1.0f);
  EXPECT_FALSE(lyr->screen_space());
}
