// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/standalone/genie_standalone.hpp"

#include <atomic>
#include <string>
#include <utility>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace wish = bdg::wish;

// ── Lifecycle ─────────────────────────────────────────────────────────────────
//
// These tests confirm the inheritance from wish::standalone is wired up
// correctly (the class is constructible, start()/stop() don't hang, and RMI
// calls work with no transport).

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

// ── genie::context production + service attachment ────────────────────────────

namespace {

// Records the genie::context handed to on_session_created, downcast from the
// wish::context& the hook receives -- proves genie::standalone's
// on_create_context() override actually produces a genie::context, not a
// plain wish::context (DESIGN.md §8's addendum). Mirrors
// src/server/tests/test_genie_context.cpp's tracking_server fixture for the
// server case.
class tracking_standalone : public genie::standalone {
 public:
  using genie::standalone::standalone;

  genie::context* session = nullptr;

 protected:
  void on_session_created(wish::context& s) override {
    // Per genie::standalone's class doc: a further override must call the
    // base implementation to keep the asset/scene/event manager attachment.
    genie::standalone::on_session_created(s);
    session = &static_cast<genie::context&>(s);
  }
};

} // namespace

TEST(GenieStandaloneTest, StartProducesGenieContextWithServices) {
  tracking_standalone sa{std::make_unique<wish::null_renderer>()};
  sa.start();

  ASSERT_NE(sa.session, nullptr);
  EXPECT_NE(sa.session->asset_manager, nullptr);
  EXPECT_NE(sa.session->scene_manager, nullptr);
  EXPECT_NE(sa.session->event_manager, nullptr);

  sa.stop();
}

// ── Singleton semantics over RMI (no transport) ────────────────────────────────
//
// Two separate instantiate() calls for the same session-singleton class must
// hand back the *same* underlying asset_manager -- proven behaviorally
// (rather than by pointer identity, which RMI's by-value field serialization
// wouldn't preserve across the wire anyway): load a placeholder asset through
// one proxy, unload it through a second proxy for the same class, then
// confirm the first proxy's find() no longer sees it. Two independent
// instances would leave the first proxy's own cache entry untouched. Mirrors
// GenieContextTest.RepeatedInstantiateReturnsSameAssetManager
// (src/server/tests/test_genie_context.cpp) for the standalone case.

TEST(GenieStandaloneTest, RepeatedInstantiateReturnsSameAssetManager) {
  genie::standalone sa{std::make_unique<wish::null_renderer>()};
  sa.start();

  auto proxy1 = sa.instantiate("genie"_key, "__GenieAssetManager"_key).get();
  auto proxy2 = sa.instantiate("genie"_key, "__GenieAssetManager"_key).get();

  dynamic load_args;
  load_args["path"_key] = std::string{"dummy.png"};
  load_args["class"_key] = bdg::bison::key_t{"TextureAsset"};
  auto load_result = proxy1.call("load"_key, std::move(load_args)).get();
  ASSERT_NE(load_result.findField<dynamic_ptr>("asset"_key), nullptr);

  dynamic unload_args;
  unload_args["name"_key] = std::string{"dummy.png"};
  unload_args["class"_key] = bdg::bison::key_t{"TextureAsset"};
  proxy2.call("unload"_key, std::move(unload_args)).get();

  dynamic find_args;
  find_args["name"_key] = std::string{"dummy.png"};
  find_args["class"_key] = bdg::bison::key_t{"TextureAsset"};
  auto find_result = proxy1.call("find"_key, std::move(find_args)).get();
  EXPECT_EQ(find_result.findField<dynamic_ptr>("asset"_key), nullptr);

  sa.stop();
}
