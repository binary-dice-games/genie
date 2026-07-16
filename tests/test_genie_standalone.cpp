// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/standalone/genie_standalone.hpp"

#include <atomic>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace wish = bdg::wish;

// ── Lifecycle ─────────────────────────────────────────────────────────────────
//
// genie::standalone adds no behaviour of its own yet -- these tests just
// confirm the inheritance from wish::standalone is wired up correctly (the
// class is constructible, start()/stop() don't hang, and RMI calls work with
// no transport).

TEST(GenieStandaloneTest, StartStopDoesNotHang) {
  genie::standalone sa{std::make_unique<wish::null_renderer>()};
  sa.start();
  sa.stop();
}

TEST(GenieStandaloneTest, InstantiateWindowSucceeds) {
  genie::standalone sa{std::make_unique<wish::null_renderer>()};
  sa.start();

  auto proxy = sa.instantiate("wish"_key, "Window"_key).get();
  EXPECT_TRUE(proxy.valid());
  EXPECT_NE(proxy.id(), 0u);

  sa.stop();
}
