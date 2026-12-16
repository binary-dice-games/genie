// MIT License © 2026 Binary Dice Games
/// @file test_target_cache.cpp
#include <gtest/gtest.h>

#include "src/render/target_cache.hpp"

#include <map>
#include <vector>

namespace genie = bdg::genie;

namespace {

struct group {
  int id = 0;
  uint64_t last_used = 0;
};

} // namespace

TEST(TargetCache, FreesOnlyTheGroupsLeftIdle) {
  std::map<int, group> groups{{1, {1, 10}}, {2, {2, 10 + genie::kIdleTargetFrames - 1}}};
  std::vector<int> destroyed;
  auto destroy = [&](group& g) { destroyed.push_back(g.id); };

  genie::release_idle_targets(groups, 10 + genie::kIdleTargetFrames - 1, destroy);
  EXPECT_TRUE(destroyed.empty());

  genie::release_idle_targets(groups, 10 + genie::kIdleTargetFrames, destroy);
  EXPECT_EQ(destroyed, std::vector<int>{1});
  EXPECT_EQ(groups.size(), 1u);
}
