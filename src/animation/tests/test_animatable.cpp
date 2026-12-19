// MIT License © 2026 Binary Dice Games
/// @file test_animatable.cpp
/// @brief Animatable-field reflection, setter writes and object visibility
///        (spec/37_animation_system step 1).
#include <gtest/gtest.h>

#include "src/animation/animatable.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/sort_order.hpp"
#include "src/server/genie_registry.hpp"

#include <algorithm>

using namespace bdg::bison;

namespace genie = bdg::genie;

namespace {

class AnimatableTest : public ::testing::Test {
 protected:
  void SetUp() override {
    genie::register_engine_classes();
  }

  static dynamic_ptr component(bdg::bison::key_t klass) {
    return dynamic::create_instance("genie"_key, klass);
  }

  static std::shared_ptr<genie::object> with_mesh(const std::string& name) {
    auto obj = genie::object::create(name);
    obj->set_component("PoseComponent"_key, component("PoseComponent"_key));
    auto mesh = component("SpriteComponent"_key);
    (*mesh)["width"_key] = 1.0f;
    (*mesh)["height"_key] = 1.0f;
    obj->set_component("SpriteComponent"_key, mesh);
    return obj;
  }

  static bool has(const dynamic& target, bdg::bison::key_t key) {
    return genie::find_animatable_field(target, key).has_value();
  }
};

TEST_F(AnimatableTest, ComponentFieldsAreListedWithTheirTypes) {
  auto pose = component("PoseComponent"_key);
  auto position = genie::find_animatable_field(*pose, "position"_key);
  ASSERT_TRUE(position);
  EXPECT_EQ(position->type, genie::anim_type::Vector);
  EXPECT_EQ(genie::find_animatable_field(*pose, "rotation"_key)->type, genie::anim_type::Float);
  EXPECT_EQ(genie::find_animatable_field(*pose, "sort_order"_key)->type, genie::anim_type::Int);

  auto mesh = component("SpriteComponent"_key);
  EXPECT_TRUE(has(*mesh, "color"_key));
  EXPECT_EQ(genie::find_animatable_field(*mesh, "pivot_source"_key)->type, genie::anim_type::Key);
}

TEST_F(AnimatableTest, ObjectExposesVisibleButNotStructure) {
  auto obj = genie::object::create("o");
  EXPECT_EQ(genie::find_animatable_field(*obj, "visible"_key)->type, genie::anim_type::Bool);
  EXPECT_FALSE(has(*obj, "name"_key));
  EXPECT_FALSE(has(*obj, "children"_key));
  EXPECT_FALSE(has(*obj, "id"_key));
}

TEST_F(AnimatableTest, DropSlotsAreAnimatableAndExcludedClassesAreNot) {
  EXPECT_TRUE(has(*component("SpriteComponent"_key), "image"_key));
  EXPECT_TRUE(has(*component("AnimatedSpriteComponent"_key), "animation"_key));
  EXPECT_TRUE(genie::animatable_fields(*component("ScriptComponent"_key)).empty());
  EXPECT_TRUE(genie::animatable_fields(*component("AgentInfoComponent"_key)).empty());
  EXPECT_TRUE(genie::animatable_fields(*component("PrefabInstanceComponent"_key)).empty());
}

TEST_F(AnimatableTest, WriteGoesThroughTheSetterAndDirtiesCulling) {
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto obj = with_mesh("o");
  lyr->add_object("o"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  const genie::rect far_away{{99.0f, 99.0f}, {101.0f, 101.0f}};
  EXPECT_TRUE(lyr->query(far_away).empty());

  auto* pose = dynamic_cast<genie::component*>(obj->find_component("PoseComponent"_key));
  ASSERT_TRUE(genie::write_animated_field(*obj, pose, "position"_key, field{std::vector<float>{100.0f, 100.0f}}));
  EXPECT_EQ(pose->get_as<std::vector<float>>("position"_key, {}), (std::vector<float>{100.0f, 100.0f, 0.0f}));
  EXPECT_EQ(lyr->query(far_away).size(), 1u);

  EXPECT_FALSE(genie::write_animated_field(*obj, nullptr, "name"_key, field{std::string{"x"}}));
}

TEST_F(AnimatableTest, HiddenParentHidesSubtreeAndChildKeepsItsOwnValue) {
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  auto parent = with_mesh("parent");
  auto child = with_mesh("child");
  parent->add_child("child"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(child)});
  lyr->add_object("parent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(parent)});

  const genie::rect all{{-10.0f, -10.0f}, {10.0f, 10.0f}};
  auto drawn = [&] {
    auto cells = lyr->query(all);
    genie::sort_cells(*lyr, cells);
    return cells.size();
  };
  EXPECT_EQ(drawn(), 2u);

  ASSERT_TRUE(genie::write_animated_field(*parent, nullptr, "visible"_key, field{false}));
  EXPECT_EQ(drawn(), 0u);
  EXPECT_TRUE(child->visible());
  EXPECT_FALSE(genie::visible_in_tree(*child));

  (*parent)["visible"_key] = true;
  (*child)["visible"_key] = false;
  EXPECT_EQ(drawn(), 1u);
}

} // namespace
