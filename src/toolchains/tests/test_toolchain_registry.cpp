// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/toolchains/tests/test_support.hpp"
#include "src/toolchains/toolchain_registry.hpp"

namespace toolchains = bdg::genie::toolchains;

TEST(ToolchainRegistryTest, RegisterThenFindReturnsSameInstance) {
  toolchains::toolchain_registry registry;
  auto tc = std::make_shared<toolchains::test::fake_toolchain>("fake");
  registry.register_toolchain(tc);
  EXPECT_EQ(registry.find("fake"), tc);
}

TEST(ToolchainRegistryTest, UnknownNameReturnsNull) {
  toolchains::toolchain_registry registry;
  EXPECT_EQ(registry.find("does_not_exist"), nullptr);
}

TEST(ToolchainRegistryTest, LaterRegistrationUnderSameNameReplacesEarlier) {
  toolchains::toolchain_registry registry;
  auto tc1 = std::make_shared<toolchains::test::fake_toolchain>("fake");
  auto tc2 = std::make_shared<toolchains::test::fake_toolchain>("fake");
  registry.register_toolchain(tc1);
  registry.register_toolchain(tc2);
  EXPECT_EQ(registry.find("fake"), tc2);
}

TEST(ToolchainRegistryTest, DistinctNamesCoexist) {
  toolchains::toolchain_registry registry;
  auto a = std::make_shared<toolchains::test::fake_toolchain>("a");
  auto b = std::make_shared<toolchains::test::fake_toolchain>("b");
  registry.register_toolchain(a);
  registry.register_toolchain(b);
  EXPECT_EQ(registry.find("a"), a);
  EXPECT_EQ(registry.find("b"), b);
}
