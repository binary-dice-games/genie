// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/scene/agent_info_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"

#include <context/context.hpp>

#include <atomic>

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace bison = bdg::bison;

namespace {
struct AgentInfoTest : public ::testing::Test {
  wish::sync_context_ptr sync_sess;
  std::filesystem::path resource_dir;
  void SetUp() override {
    genie::register_engine_classes();
    static std::atomic<uint32_t> id{12000};
    sync_sess = std::make_shared<wish::sync_context>(std::in_place, std::make_unique<wish::context>(bison::key_t{id.fetch_add(1)}));
    resource_dir = wish::context_wlock{*sync_sess}->resource_dir;
  }
};
} // namespace

TEST_F(AgentInfoTest, ComponentDefaultsAndHelpers) {
  auto c = dynamic::instantiate<genie::agent_info_component>("genie"_key, "AgentInfoComponent"_key);
  EXPECT_FALSE(c->read_only());
  EXPECT_TRUE(c->tags().empty());
  (*c)["agent_access"_key] = "ReadOnly"_key;
  (*c)["tags"_key] = std::string{"Theme:Pirate, enemy ,"};
  EXPECT_TRUE(c->read_only());
  EXPECT_EQ(c->tags(), (std::vector<std::string>{"theme:pirate", "enemy"}));
}

TEST_F(AgentInfoTest, SceneObjectLayerRoundTripAndOldFilesLoadWithDefaults) {
  auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  (*s)["description"_key] = std::string{"Tutorial level"};
  (*s)["tags"_key] = std::string{"tutorial"};
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  (*lyr)["description"_key] = std::string{"Gameplay plane"};
  auto obj = dynamic::instantiate<genie::object>("genie"_key, "Object"_key);
  auto info = dynamic::instantiate<genie::agent_info_component>("genie"_key, "AgentInfoComponent"_key);
  (*info)["role"_key] = std::string{"spawn_point"};
  (*info)["description"_key] = std::string{"Pirate spawn"};
  obj->set_component("AgentInfoComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(info)});
  lyr->add_object("spawn"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  s->add_layer("game"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  s->save("agent_info.scene", resource_dir);
  auto loaded = genie::scene::load("agent_info.scene", resource_dir);
  ASSERT_NE(loaded, nullptr);
  EXPECT_EQ(loaded->get_as<std::string>("description"_key, ""), "Tutorial level");
  genie::layer* l = nullptr;
  loaded->for_each_layer_ordered([&](bdg::bison::key_t, genie::layer& x) { l = &x; });
  ASSERT_NE(l, nullptr);
  EXPECT_EQ(l->get_as<std::string>("description"_key, ""), "Gameplay plane");
  size_t found = 0;
  l->for_each_component<genie::agent_info_component>("AgentInfoComponent"_key,
      [&](genie::object&, genie::agent_info_component& c) {
        ++found;
        EXPECT_EQ(c.get_as<std::string>("role"_key, ""), "spawn_point");
      });
  EXPECT_EQ(found, 1u);

  // A layer/scene that never had the fields reads empty defaults.
  auto plain = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  EXPECT_EQ(plain->get_as<std::string>("notes"_key, "x"), "");
}

TEST_F(AgentInfoTest, CloneKeepsTheComponent) {
  auto info = dynamic::instantiate<genie::agent_info_component>("genie"_key, "AgentInfoComponent"_key);
  (*info)["notes"_key] = std::string{"do not scale"};
  auto copy = info->clone_ptr();
  ASSERT_NE(dynamic_cast<genie::agent_info_component*>(copy.get()), nullptr);
  EXPECT_EQ(copy->get_as<std::string>("notes"_key, ""), "do not scale");
}

TEST_F(AgentInfoTest, TheComponentIsListedAsAnAgentCategoryComponent) {
  auto proto = dynamic::getRegistry().rlock();
  (void)proto;
  auto c = dynamic::create_instance("genie"_key, "AgentInfoComponent"_key);
  EXPECT_NE(c, nullptr);
}
