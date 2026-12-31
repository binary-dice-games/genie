// MIT License © 2026 Binary Dice Games
// "video.fit": how a Game view uses a screen of another shape
// (docs/platforms.md).
#include <gtest/gtest.h>

#include "src/imgui/viewport_common.hpp"
#include "src/player/view_fit.hpp"
#include "src/scene/camera_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"

using namespace bdg::bison;
namespace genie = bdg::genie;

TEST(ViewFitTest, TheSettingWinsOverTheShellsDefault) {
  auto fit = [](const char* settings, const char* dflt) {
    genie::config::load_layers({extensions::from_json(settings)});
    dynamic view;
    genie::apply_view_fit(view, dflt);
    if (!view.findField("reference_size"_key))
      return std::string{"window"};
    return std::string{view.get_as<bool>("reference_expand"_key, false) ? "expand" : "keep"};
  };
  EXPECT_EQ(fit("{}", ""), "window");
  EXPECT_EQ(fit("{}", "keep"), "keep");
  EXPECT_EQ(fit(R"({"video": {"fit": "expand"}})", "keep"), "expand");
  EXPECT_EQ(fit(R"({"video": {"fit": "keep"}})", ""), "keep");
  EXPECT_EQ(fit(R"({"video": {"fit": "stretch"}})", "keep"), "keep");
}

TEST(ViewFitTest, ExpandingNeverCutsTheReferenceFrame) {
  genie::register_engine_classes();
  auto scene = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  auto layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  scene->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(layer)});
  auto object = genie::object::create("Camera");
  auto camera = dynamic::instantiate<genie::camera_component>("genie"_key, "CameraComponent"_key);
  (*camera)["orthographic_size"_key] = 360.0f; // 1280x720 at zoom 1
  object->set_component("CameraComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(camera)});
  layer->add_object("Camera"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(object)});

  const genie::vec2 game{1280.0f, 720.0f};
  auto zoom = [&](float w, float h, bool expand) {
    const auto cam = genie::viewport::resolve_game_camera(*scene, w, h, game, expand);
    EXPECT_TRUE(cam.found);
    return cam.zoom;
  };
  EXPECT_FLOAT_EQ(zoom(1280, 720, true), 1.0f);
  EXPECT_FLOAT_EQ(zoom(1600, 720, true), 1.0f);  // wider: more at the sides
  EXPECT_FLOAT_EQ(zoom(640, 720, true), 0.5f);   // narrower: all 1280 units still fit
  EXPECT_FLOAT_EQ(zoom(640, 720, false), 1.0f);  // without it the sides are cut
}
