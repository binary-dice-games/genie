// MIT License © 2026 Binary Dice Games
/// @file test_component_cache.cpp
/// @brief The components an object remembers (spec/66 CPU-5): every way of
///        changing them is seen.
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/tile_sprite_component.hpp"
#include "src/server/genie_registry.hpp"

#include <gtest/gtest.h>

#if defined(__GLIBC__)
#include <malloc.h>
#endif

#include <memory>
#include <string>

using namespace bdg::bison;
namespace genie = bdg::genie;

namespace {

template <class T>
std::shared_ptr<T> make(const char* klass) {
  return std::static_pointer_cast<T>(dynamic::instantiate<T>("genie"_key, bdg::bison::key_t{klass}));
}

dynamic_ptr erased(const std::shared_ptr<genie::component>& c) {
  return dynamic_ptr{std::static_pointer_cast<dynamic>(c)};
}

class ComponentCacheTest : public ::testing::Test {
 protected:
  static void SetUpTestSuite() { genie::register_engine_classes(); }

  std::shared_ptr<genie::object> obj_ = make<genie::object>("Object");
};

} // namespace

TEST_F(ComponentCacheTest, SeesAComponentAddedReplacedAndRemovedAfterItWasAskedFor) {
  EXPECT_EQ(obj_->component_as<genie::sprite_component>(), nullptr);

  auto first = make<genie::sprite_component>("SpriteComponent");
  obj_->set_component("SpriteComponent"_key, erased(first));
  EXPECT_EQ(obj_->component_as<genie::sprite_component>(), first.get());
  EXPECT_EQ(obj_->find_component("SpriteComponent"_key), first.get());

  auto second = make<genie::sprite_component>("SpriteComponent");
  obj_->set_component("SpriteComponent"_key, erased(second));
  EXPECT_EQ(obj_->component_as<genie::sprite_component>(), second.get());

  obj_->remove_component("SpriteComponent"_key);
  EXPECT_EQ(obj_->component_as<genie::sprite_component>(), nullptr);
  EXPECT_EQ(obj_->find_component("SpriteComponent"_key), nullptr);
}

TEST_F(ComponentCacheTest, ASubclassAnswersForItsAlias) {
  EXPECT_EQ(obj_->component_as<genie::tilemap_component>(), nullptr);
  auto tiles = make<genie::tile_sprite_component>("TileSpriteComponent");
  obj_->set_component("TileSpriteComponent"_key, erased(tiles));
  EXPECT_EQ(obj_->component_as<genie::tilemap_component>(), tiles.get());
}

TEST_F(ComponentCacheTest, SeesAReplacedCollectionWithoutBeingTold) {
  auto first = make<genie::pose_component>("PoseComponent");
  obj_->set_component("PoseComponent"_key, erased(first));
  EXPECT_EQ(obj_->pose(), first.get());

  auto collection = std::make_shared<dynamic>();
  auto second = make<genie::pose_component>("PoseComponent");
  (*collection)["PoseComponent"_key] = erased(second);
  (*obj_)["components"_key] = dynamic_ptr{collection};
  EXPECT_EQ(obj_->pose(), second.get());
}

TEST_F(ComponentCacheTest, SeesTheCollectionHelpers) {
  EXPECT_EQ(obj_->pose(), nullptr);
  auto pose = make<genie::pose_component>("PoseComponent");
  genie::set_collection_entry(*obj_, "components"_key, "PoseComponent"_key, erased(pose));
  EXPECT_EQ(obj_->pose(), pose.get());
  genie::remove_collection_entry(*obj_, "components"_key, "PoseComponent"_key);
  EXPECT_EQ(obj_->pose(), nullptr);
}

TEST_F(ComponentCacheTest, ACloneHasItsOwnAnswers) {
  auto pose = make<genie::pose_component>("PoseComponent");
  obj_->set_component("PoseComponent"_key, erased(pose));
  ASSERT_EQ(obj_->pose(), pose.get());

  auto copy = make<genie::object>("Object");
  EXPECT_EQ(copy->pose(), nullptr);
  auto other = make<genie::pose_component>("PoseComponent");
  copy->set_component("PoseComponent"_key, erased(other));
  EXPECT_EQ(copy->pose(), other.get());
  EXPECT_EQ(obj_->pose(), pose.get());
}

// ── Entries under ever-new keys (spec/69_memory_management section 3.1) ─────

TEST_F(ComponentCacheTest, RemovedEntriesAreForgottenAndTheRestIsStillFound) {
  auto kept = make<genie::pose_component>("PoseComponent");
  obj_->set_component("PoseComponent"_key, erased(kept));
  for (int i = 0; i < 100; ++i) {
    const bdg::bison::key_t key{"Extra#" + std::to_string(i)};
    genie::set_collection_entry(*obj_, "components"_key, key, erased(make<genie::pose_component>("PoseComponent")));
    EXPECT_TRUE(genie::remove_collection_entry(*obj_, "components"_key, key));
    EXPECT_EQ((*obj_)["components"_key].as<dynamic_ptr>()->findField(key), nullptr);
  }
  EXPECT_EQ(obj_->pose(), kept.get());
}

#if defined(__GLIBC__) && !defined(__SANITIZE_ADDRESS__)
TEST_F(ComponentCacheTest, AddingAndRemovingEntriesKeepsNoMemory) {
  auto in_use = [] {
    const auto info = mallinfo2();
    return info.uordblks + info.hblkhd;
  };
  auto comp = make<genie::pose_component>("PoseComponent");
  auto churn = [&](std::uint32_t first, std::uint32_t count) {
    for (std::uint32_t i = first; i < first + count; ++i) {
      const bdg::bison::key_t key{0x80000000u + i};
      genie::set_collection_entry(*obj_, "components"_key, key, erased(comp));
      genie::remove_collection_entry(*obj_, "components"_key, key);
    }
  };
  churn(1, 1000);
  const auto before = in_use();
  churn(2000, 50000);
  EXPECT_LT(in_use(), before + (64u << 10));
}
#endif
