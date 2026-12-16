// MIT License © 2026 Binary Dice Games
//
// UI binding paths and value conversion (spec/44_game_ui/DESIGN.md section 8.2).
#include <gtest/gtest.h>

#include "src/game_ui/ui_path.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"

#include <memory>
#include <stdexcept>
#include <string>

using namespace bdg::genie;
using namespace bdg::bison;

namespace {

dynamic_ptr as_ptr(const std::shared_ptr<dynamic>& p) {
  return dynamic_ptr{p};
}

/// Scene "Game", layer "UI": Canvas > Menu > {Play, Options}.
class UiPathTest : public ::testing::Test {
 protected:
  void SetUp() override {
    register_engine_classes();
    sc = dynamic::instantiate<scene>("genie"_key, "Scene"_key);
    (*sc)["name"_key] = std::string{"Game"};
    auto lyr = dynamic::instantiate<layer>("genie"_key, "Layer"_key);
    auto canvas = object::create("Canvas");
    auto menu = object::create("Menu");
    play = object::create("Play");
    options = object::create("Options");
    menu->add_child("Play"_key, as_ptr(play));
    menu->add_child("Options"_key, as_ptr(options));
    canvas->add_child("Menu"_key, as_ptr(menu));
    lyr->add_object("Canvas"_key, as_ptr(canvas));
    sc->add_layer("UI"_key, as_ptr(lyr));
  }

  scene_ptr sc;
  std::shared_ptr<object> play;
  std::shared_ptr<object> options;
};

} // namespace

TEST_F(UiPathTest, PathsResolveRelativeAndAbsolute) {
  EXPECT_EQ(resolve_ui_path(*sc, *play, ""), play.get());
  EXPECT_EQ(resolve_ui_path(*sc, *play, "../Options"), options.get());
  EXPECT_EQ(resolve_ui_path(*sc, *play, "/UI/Canvas/Menu/Options"), options.get());
  EXPECT_EQ(resolve_ui_path(*sc, *play, "../.."), resolve_ui_path(*sc, *play, "/UI/Canvas"));
  EXPECT_EQ(resolve_ui_path(*sc, *play, "../Missing"), nullptr);
  EXPECT_EQ(resolve_ui_path(*sc, *play, "/HUD/Canvas"), nullptr);
}

TEST(AssignConvertedTest, ConvertsToTheDestinationType) {
  field number{0.0f};
  EXPECT_TRUE(assign_converted(number, field{std::string{"1.5"}}));
  EXPECT_FLOAT_EQ(number.as<float>(), 1.5f);
  EXPECT_FALSE(assign_converted(number, field{1.5f})) << "unchanged";
  EXPECT_THROW(assign_converted(number, field{std::string{"not a number"}}), std::runtime_error);
}
