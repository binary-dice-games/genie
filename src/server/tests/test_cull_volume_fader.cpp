// MIT License © 2026 Binary Dice Games
// cull_volume_fader (spec/67_cull_volumes/DESIGN.md section 4, item 2).
#include <gtest/gtest.h>

#include "src/scene/cull_volume_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/server/cull_volume_fader.hpp"
#include "src/server/genie_registry.hpp"

#include <memory>
#include <string>

using namespace bdg::bison;

namespace genie = bdg::genie;

namespace {

class CullVolumeFaderTest : public ::testing::Test {
 protected:
  void SetUp() override {
    genie::register_engine_classes();
    scene_ = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    layer_ = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    scene_->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(layer_)});
    volume_ = add_volume(1.0f);
  }

  std::shared_ptr<genie::cull_volume_component> add_volume(float fade_time, bool enabled = true) {
    auto obj = genie::object::create("V");
    auto v = dynamic::instantiate<genie::cull_volume_component>("genie"_key, "CullVolumeComponent"_key);
    (*v)["fade_time"_key] = fade_time;
    (*v)["enabled"_key] = enabled;
    obj->set_component("CullVolumeComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(v)});
    layer_->add_object(
        bdg::bison::key_t{"V" + std::to_string(count_++)}, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    return v;
  }

  float step(float dt) {
    fader_.tick(*scene_, dt);
    return volume_->weight();
  }

  std::shared_ptr<genie::scene> scene_;
  std::shared_ptr<genie::layer> layer_;
  std::shared_ptr<genie::cull_volume_component> volume_;
  genie::cull_volume_fader fader_;
  int count_ = 0;
};

} // namespace

TEST_F(CullVolumeFaderTest, FirstSightIsSettledAndChangesFadeLinearly) {
  EXPECT_FLOAT_EQ(step(0.1f), 1.0f);
  (*volume_)["enabled"_key] = false;
  EXPECT_FLOAT_EQ(step(0.25f), 0.75f);
  EXPECT_FLOAT_EQ(step(0.25f), 0.5f);
  // Turned back halfway, it goes on from where it is.
  (*volume_)["enabled"_key] = true;
  EXPECT_FLOAT_EQ(step(0.25f), 0.75f);
  EXPECT_EQ(step(5.0f), 1.0f);
  (*volume_)["enabled"_key] = false;
  EXPECT_EQ(step(5.0f), 0.0f);
}

TEST_F(CullVolumeFaderTest, AVolumeEnabledAfterItSpawnedDisabledFadesIn) {
  volume_ = add_volume(1.0f, false);
  EXPECT_FLOAT_EQ(step(0.5f), 0.0f);
  (*volume_)["enabled"_key] = true;
  EXPECT_FLOAT_EQ(step(0.5f), 0.5f);
}

TEST_F(CullVolumeFaderTest, AZeroFadeTimeSwitchesAtOnce) {
  step(0.1f);
  (*volume_)["fade_time"_key] = 0.0f;
  (*volume_)["enabled"_key] = false;
  EXPECT_FLOAT_EQ(step(0.0f), 0.0f);
}

TEST_F(CullVolumeFaderTest, AHiddenOwnerFadesOut) {
  step(0.1f);
  layer_->for_each_component<genie::cull_volume_component>("CullVolumeComponent"_key,
      [](genie::object& obj, genie::cull_volume_component&) { obj["visible"_key] = false; });
  EXPECT_FLOAT_EQ(step(0.25f), 0.75f);
}

TEST_F(CullVolumeFaderTest, SetEnabledReplacesTheFadeTimeForOneChange) {
  step(0.1f);
  volume_->set_enabled(false, 0.0f);
  EXPECT_FLOAT_EQ(step(0.01f), 0.0f);
  (*volume_)["enabled"_key] = true;
  EXPECT_FLOAT_EQ(step(0.25f), 0.25f);

  // Given while a fade runs, it takes over; written back, it is over.
  volume_->set_enabled(true, 0.5f);
  EXPECT_FLOAT_EQ(step(0.25f), 0.75f);
  (*volume_)["enabled"_key] = false;
  EXPECT_FLOAT_EQ(step(0.25f), 0.5f);

  // For what is already so, nothing is left behind.
  EXPECT_FLOAT_EQ(step(5.0f), 0.0f);
  volume_->set_enabled(false, 0.0f);
  step(0.1f);
  (*volume_)["enabled"_key] = true;
  EXPECT_FLOAT_EQ(step(0.25f), 0.25f);
}

TEST_F(CullVolumeFaderTest, AStoppedGameClockHoldsTheFade) {
  auto time = std::make_shared<genie::game_time>();
  fader_.set_game_time(time);
  fader_.tick(*scene_);
  (*volume_)["enabled"_key] = false;
  time->set_scale(0.0f);
  fader_.reset_clock(0.25f);
  fader_.tick(*scene_);
  EXPECT_FLOAT_EQ(volume_->weight(), 1.0f);
  time->set_scale(1.0f);
  fader_.reset_clock(0.25f);
  fader_.tick(*scene_);
  EXPECT_FLOAT_EQ(volume_->weight(), 0.75f);
}

TEST_F(CullVolumeFaderTest, ResetForgetsWeightsAndOneOffTimes) {
  step(0.1f);
  volume_->set_enabled(false, 9.0f);
  step(0.1f);
  EXPECT_GT(volume_->weight(), 0.0f);
  fader_.reset(*scene_);
  EXPECT_FLOAT_EQ(volume_->weight(), 0.0f);
  EXPECT_FALSE(volume_->fade().seen);
  EXPECT_FLOAT_EQ(step(0.1f), 0.0f);
}
