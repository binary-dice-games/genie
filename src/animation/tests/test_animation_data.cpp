// MIT License © 2026 Binary Dice Games
/// @file test_animation_data.cpp
/// @brief Animation model, sampling, serialization, asset and toolchain
///        (spec/37_animation_system step 2).
#include <gtest/gtest.h>

#include "src/animation/animation_data.hpp"
#include "src/assets/animation_asset.hpp"
#include "src/server/genie_registry.hpp"
#include "src/toolchains/animation_toolchain.hpp"
#include "src/toolchains/asset_processor.hpp"

#include <filesystem>
#include <fstream>

using namespace bdg::bison;

namespace genie = bdg::genie;

namespace {

genie::anim_key key_at(int frame, genie::anim_value value, genie::anim_interp interp = genie::anim_interp::Linear) {
  genie::anim_key k;
  k.frame = frame;
  k.value = std::move(value);
  k.interp = interp;
  return k;
}

/// One track of every value type.
genie::animation_data sample_data() {
  using genie::anim_type;
  genie::animation_data data;
  data.add_clip("run");
  data.set_key("run", {"torso", "he/ad"}, "PoseComponent", "rotation", anim_type::Float,
      key_at(0, 0.3f, genie::anim_interp::Bezier));
  data.set_key("run", {"torso", "he/ad"}, "PoseComponent", "rotation", anim_type::Float, key_at(10, 1.0f));
  data.set_key("run", {}, "PoseComponent", "position", anim_type::Vector, key_at(0, std::vector<float>{1.0f, 2.0f}));
  data.set_key("run", {}, "PoseComponent", "sort_order", anim_type::Int, key_at(0, int32_t{3}));
  data.set_key("run", {}, "", "visible", anim_type::Bool, key_at(5, false, genie::anim_interp::Step));
  data.set_key("run", {}, "MaterialComponent", "material_name", anim_type::String,
      key_at(0, std::string{"materials/a.mat"}));
  data.set_key("run", {}, "MeshComponent", "pivot_source", anim_type::Key, key_at(0, bdg::bison::key_t{"Image"}));
  data.add_clip("jump");
  return data;
}

class AnimationDataTest : public ::testing::Test {
 protected:
  void SetUp() override {
    genie::register_engine_classes();
    register_key_name(hash("Image"), "Image");
  }
};

TEST_F(AnimationDataTest, JsonRoundTripIsExactAndDeterministic) {
  const auto data = sample_data();
  const std::string text = genie::animation_to_json(data);
  EXPECT_EQ(genie::animation_from_json(text), data);
  EXPECT_EQ(genie::animation_to_json(genie::animation_from_json(text)), text);
  EXPECT_NE(text.find("0.3"), std::string::npos);
  EXPECT_EQ(text.find("0.30000001"), std::string::npos);
}

TEST_F(AnimationDataTest, BinaryRoundTripIsExactAndDeterministic) {
  const auto data = sample_data();
  const auto bytes = genie::animation_to_binary(data);
  EXPECT_EQ(genie::animation_from_binary(bytes.data(), bytes.size()), data);
  EXPECT_EQ(genie::animation_to_binary(data), bytes);
}

TEST_F(AnimationDataTest, BadBinaryIsRejected) {
  auto bytes = genie::animation_to_binary(sample_data());
  EXPECT_THROW(genie::animation_from_binary(bytes.data(), bytes.size() - 1), std::runtime_error);
  EXPECT_THROW(genie::animation_from_binary(bytes.data(), 3), std::runtime_error);
  auto wrong_version = bytes;
  wrong_version[4] = 99;
  EXPECT_THROW(genie::animation_from_binary(wrong_version.data(), wrong_version.size()), std::runtime_error);
  bytes[0] = 'X';
  EXPECT_THROW(genie::animation_from_binary(bytes.data(), bytes.size()), std::runtime_error);
}

TEST_F(AnimationDataTest, ValidationNamesTheOffendingKey) {
  const char* bad = R"({"version":1,"animations":[{"name":"run","groups":[{"tracks":[
      {"field":"rotation","type":"float","keys":[{"frame":4,"value":true}]}]}]}]})";
  try {
    genie::animation_from_json(bad);
    FAIL();
  } catch (const std::runtime_error& e) {
    const std::string what = e.what();
    EXPECT_NE(what.find("run"), std::string::npos) << what;
    EXPECT_NE(what.find("rotation"), std::string::npos) << what;
    EXPECT_NE(what.find("4"), std::string::npos) << what;
  }
  for (const char* text : {R"({"version":2,"animations":[]})",
           R"({"version":1,"animations":[{"name":"a"},{"name":"a"}]})",
           R"({"version":1,"animations":[{"name":"a","groups":[{"tracks":[{"field":"f","type":"float",
               "keys":[{"frame":2,"value":1},{"frame":2,"value":2}]}]}]}]})",
           R"({"version":1,"animations":[{"name":"a","groups":[{"tracks":[{"field":"f","type":"float",
               "keys":[{"frame":0,"value":1,"interp":"Wobbly"}]}]}]}]})",
           "not json"})
    EXPECT_THROW(genie::animation_from_json(text), std::runtime_error) << text;
}

TEST_F(AnimationDataTest, SamplingInterpolatesHoldsAndSteps) {
  using genie::anim_interp;
  genie::anim_track track{"f", genie::anim_type::Float, {key_at(10, 0.0f), key_at(20, 10.0f)}};
  auto at = [&](float frame) { return std::get<float>(*genie::sample_track(track, frame)); };
  EXPECT_FLOAT_EQ(at(0), 0.0f);
  EXPECT_FLOAT_EQ(at(15), 5.0f);
  EXPECT_FLOAT_EQ(at(30), 10.0f);
  track.keys[0].interp = anim_interp::Step;
  EXPECT_FLOAT_EQ(at(19.9f), 0.0f);
  track.keys[0].interp = anim_interp::EaseIn;
  EXPECT_FLOAT_EQ(at(15), 2.5f);
  track.keys[0].interp = anim_interp::EaseOut;
  EXPECT_FLOAT_EQ(at(15), 7.5f);
  track.keys[0].interp = anim_interp::EaseInOut;
  EXPECT_FLOAT_EQ(at(15), 5.0f);
  track.keys[0].interp = anim_interp::Bezier;
  track.keys[0].bezier = {0.0f, 0.0f, 1.0f, 1.0f};
  EXPECT_NEAR(at(12.5f), 2.5f, 1e-3f);

  genie::anim_track ints{"i", genie::anim_type::Int, {key_at(0, int32_t{0}), key_at(10, int32_t{3})}};
  EXPECT_EQ(std::get<int32_t>(*genie::sample_track(ints, 5)), 2);
  genie::anim_track flags{"b", genie::anim_type::Bool, {key_at(0, true), key_at(10, false)}};
  EXPECT_TRUE(std::get<bool>(*genie::sample_track(flags, 9.9f)));
  EXPECT_FALSE(genie::sample_track(genie::anim_track{}, 0));
}

TEST_F(AnimationDataTest, BlendTakesTheShortestArcAndSwitchesStepValues) {
  const float near_pi = 3.0f;
  const auto mid = genie::blend_anim_values(near_pi, -near_pi, 0.5f, true);
  EXPECT_NEAR(std::abs(std::get<float>(mid)), 3.14159f, 1e-4f);
  EXPECT_TRUE(std::get<bool>(genie::blend_anim_values(true, false, 0.49f)));
  EXPECT_FALSE(std::get<bool>(genie::blend_anim_values(true, false, 0.5f)));
}

TEST_F(AnimationDataTest, RemovingTheLastKeyRemovesTrackAndGroup) {
  auto data = sample_data();
  const size_t groups = data.find("run")->groups.size();
  EXPECT_TRUE(data.remove_key("run", {}, "", "visible", 5));
  EXPECT_EQ(data.find("run")->groups.size(), groups - 1);
  EXPECT_FALSE(data.set_key("run", {}, "PoseComponent", "position", genie::anim_type::Float, key_at(1, 1.0f)));
  EXPECT_FALSE(data.add_clip("run"));
  EXPECT_TRUE(data.rename_clip("jump", "hop"));
}

TEST_F(AnimationDataTest, AssetLoadsBinaryAndEditsThroughMethods) {
  const auto path = std::filesystem::temp_directory_path() / "genie_anim_test.anim";
  ASSERT_TRUE(genie::save_animation_binary(sample_data(), path));
  auto asset = std::dynamic_pointer_cast<genie::animation_asset>(
      dynamic::create_instance("genie"_key, "AnimationAsset"_key));
  ASSERT_TRUE(asset);
  ASSERT_TRUE(asset->load_contents(path));
  EXPECT_EQ(*asset->data(), sample_data());
  const int32_t revision = asset->revision();

  dynamic p;
  p["name"_key] = std::string{"idle"};
  EXPECT_TRUE(asset->call("add_animation"_key, p).get_as<bool>("ok"_key, false));
  dynamic key;
  key["animation"_key] = std::string{"idle"};
  key["target"_key] = std::string{"torso/head"};
  key["component"_key] = std::string{"PoseComponent"};
  key["field"_key] = std::string{"rotation"};
  key["frame"_key] = int32_t{3};
  key["value"_key] = 2.0f;
  EXPECT_TRUE(asset->call("set_key"_key, key).get_as<bool>("ok"_key, false));
  EXPECT_EQ(asset->data()->find("idle")->groups.at(0).target, (std::vector<std::string>{"torso", "head"}));
  EXPECT_GT(asset->revision(), revision);
  std::filesystem::remove(path);
}

TEST_F(AnimationDataTest, ToolchainBakesAndAVersionChangeRebakes) {
  namespace tc = genie::toolchains;
  const auto root = std::filesystem::temp_directory_path() / "genie_anim_bake";
  std::filesystem::remove_all(root);
  std::filesystem::create_directories(root / "assets");
  std::ofstream(root / "assets/hero.animation") << genie::animation_to_json(sample_data());
  std::ofstream(root / "assets/hero.meta")
      << R"({"toolchain":"animation","sources":[{"role":"animation","path":"hero.animation"}]})";

  tc::toolchain_registry registry;
  tc::register_animation_toolchain(registry);
  tc::asset_processor_options options;
  options.assets_dir = root / "assets";
  options.output_dir = root / "resources";
  options.worker_count = 1;
  auto bake = [&] { return tc::asset_processor{options, registry}.run(); };

  auto first = bake();
  ASSERT_EQ(first.size(), 1u);
  EXPECT_TRUE(first[0].success) << first[0].error;
  EXPECT_TRUE(std::filesystem::exists(root / "resources/hero.anim"));
  EXPECT_FALSE(std::filesystem::exists(root / "resources/hero.animation"));
  EXPECT_FALSE(bake()[0].processed);

  struct newer : tc::animation_toolchain {
    uint32_t output_version() const override { return genie::kAnimationFormatVersion + 1; }
  };
  tc::toolchain_registry upgraded;
  upgraded.register_toolchain(std::make_shared<newer>());
  EXPECT_TRUE((tc::asset_processor{options, upgraded}.run()[0].processed));
  std::filesystem::remove_all(root);
}

} // namespace
