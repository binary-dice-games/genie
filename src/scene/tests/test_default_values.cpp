// MIT License © 2026 Binary Dice Games
/// @file test_default_values.cpp
/// @brief Scene and prefab files leave out class defaults
///        (spec/40_binary_baked_assets/DESIGN.md "Scene sources").
#include <gtest/gtest.h>

#include "src/config/config.hpp"
#include "src/scene/component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/prefab_codec.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/scene_codec.hpp"
#include "src/server/genie_registry.hpp"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace bison = bdg::bison;

namespace {

struct DefaultValuesTest : public ::testing::Test {
  void SetUp() override { genie::register_engine_classes(); }
  void TearDown() override { genie::config::load_layers({}); }
};

bool identity(bison::key_t k) {
  return k == dynamic::CLASS || k == dynamic::PARENT || k == dynamic::NAMESPACE;
}

/// Expects that @p got reads every value @p want holds, in the whole tree.
void expect_same_values(const dynamic& want, const dynamic& got, const std::string& at) {
  std::vector<std::pair<bison::key_t, field>> held;
  want.forEach([&](bison::key_t k, const field& f) { held.emplace_back(k, f); });
  for (const auto& [k, f] : held) {
    if (identity(k))
      continue;
    const std::string here = at + "/" + genie::codec_key_name(k);
    const field* other = got.findField(k);
    if (!other) {
      ADD_FAILURE() << here << " is missing";
    } else if (f.is<dynamic_ptr>() && f.as<dynamic_ptr>() && other->is<dynamic_ptr>() && other->as<dynamic_ptr>()) {
      expect_same_values(*f.as<dynamic_ptr>(), *other->as<dynamic_ptr>(), here);
    } else {
      EXPECT_EQ(genie::field_to_value(f), genie::field_to_value(*other)) << here;
    }
  }
}

/// A pose whose fields were all read, which copies their defaults into it.
dynamic_ptr read_pose() {
  auto pose = dynamic::create_instance("genie"_key, "PoseComponent"_key);
  for (const char* name : {"position", "rotation", "scale", "sort_order"})
    EXPECT_NE(pose->findField(bison::key_t{name}), nullptr);
  return pose;
}

} // namespace

TEST_F(DefaultValuesTest, FieldsThatHoldTheirDefaultAreLeftOut) {
  auto obj = genie::object::create("Hero");
  auto pose = read_pose();
  (*pose)["rotation"_key] = 0.5f;
  obj->set_component("PoseComponent"_key, pose);
  const auto doc = genie::to_prefab_json(*obj);
  EXPECT_EQ(doc["root"]["components"][0]["fields"], (genie::json{{"rotation", 0.5}}));

  auto back = genie::from_prefab_json(doc);
  auto* read = back->find_component("PoseComponent"_key);
  ASSERT_NE(read, nullptr);
  EXPECT_EQ(read->get_as<std::vector<float>>("scale"_key), pose->get_as<std::vector<float>>("scale"_key));
}

TEST_F(DefaultValuesTest, ASettingWritesThemAll) {
  genie::config::load_layers({bison::extensions::from_json(R"({"editor": {"omit_default_values": false}})")});
  auto obj = genie::object::create("Hero");
  obj->set_component("PoseComponent"_key, read_pose());
  const auto fields = genie::to_prefab_json(*obj)["root"]["components"][0]["fields"];
  for (const char* name : {"position", "rotation", "scale", "sort_order"})
    EXPECT_TRUE(fields.contains(name)) << name;
}

TEST_F(DefaultValuesTest, FieldsWithoutAPrototypeAreKept) {
  auto obj = genie::object::create("Hero");
  (*obj)["not_a_field"_key] = int32_t{0};
  EXPECT_TRUE(genie::to_prefab_json(*obj)["root"]["fields"].contains(genie::codec_key_name("not_a_field"_key)));
}

// A field left out reads as the class default, so an instance must not start
// with another value.
TEST_F(DefaultValuesTest, NewInstancesStartWithTheirClassDefaults) {
  std::vector<bison::key_t> classes;
  {
    auto registry = dynamic::getRegistry().rlock();
    for (const auto& [klass, proto] : registry->find("genie"_key)->second)
      classes.push_back(klass);
  }
  int checked = 0;
  for (bison::key_t klass : classes) {
    auto inst = dynamic::create_instance("genie"_key, klass);
    if (!inst ||
        !(dynamic_cast<genie::component*>(inst.get()) || dynamic_cast<genie::object*>(inst.get()) ||
            dynamic_cast<genie::layer*>(inst.get()) || dynamic_cast<genie::scene*>(inst.get())))
      continue;
    ++checked;
    inst->forEach([&](bison::key_t k, const field& f) {
      const field* proto = identity(k) ? nullptr : genie::class_field_proto(klass, k);
      if (proto && !f.is<dynamic_ptr>())
        EXPECT_EQ(genie::field_to_value(f), genie::field_to_value(*proto))
            << genie::codec_key_name(klass) << "." << genie::codec_key_name(k);
    });
  }
  EXPECT_GT(checked, 40);
}

TEST_F(DefaultValuesTest, ShippedScenesReadTheSameValuesAfterSaving) {
  namespace fs = std::filesystem;
  int checked = 0;
  for (const char* folder : {"projects/demo/assets/scenes", "examples/chess/assets/scenes"}) {
    for (const auto& entry : fs::directory_iterator(fs::path{GENIE_SOURCE_DIR} / folder)) {
      if (entry.path().extension() != ".scene")
        continue;
      std::ifstream in(entry.path(), std::ios::binary);
      const auto scene = genie::from_scene_json(genie::json::parse(in));
      const auto saved = genie::from_scene_json(genie::json::parse(genie::to_scene_text(*scene)));
      expect_same_values(*scene, *saved, entry.path().filename().string());
      ++checked;
    }
  }
  EXPECT_GT(checked, 10);
}
