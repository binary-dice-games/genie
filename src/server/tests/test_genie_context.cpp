// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/server/genie_context.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/tests/genie_standalone_test_fixture.hpp"
#include "src/standalone/genie_standalone.hpp"

#include <memory>

using namespace bdg::bison;
namespace wish = bdg::wish;
namespace genie = bdg::genie;
namespace test = bdg::genie::test;

// ── genie::context production ────────────────────────────────────────────────

using GenieContextTest = test::GenieStandaloneTest;

TEST_F(GenieContextTest, SessionIsActuallyAGenieContext) {
  // Proves genie::standalone::on_create_context() really returns a
  // genie::context, not just that this fixture treats it as one --
  // dynamic_cast only succeeds if the underlying object's runtime type
  // actually is (or derives from) genie::context.
  wish::context* base = ctx_;
  EXPECT_NE(dynamic_cast<genie::context*>(base), nullptr);
}

// ── Service attachment ────────────────────────────────────────────────────────

TEST_F(GenieContextTest, ServicesNonNullAfterSessionCreated) {
  EXPECT_NE(ctx_->asset_manager, nullptr);
  EXPECT_NE(ctx_->scene_manager, nullptr);
  EXPECT_NE(ctx_->event_manager, nullptr);
  EXPECT_NE(ctx_->audio_manager, nullptr);
  EXPECT_NE(ctx_->physics_manager, nullptr);
  EXPECT_NE(ctx_->nav_manager, nullptr);
}

// genie::server's multi-connection session map has no genie::standalone
// equivalent (wish::standalone: "There is exactly one session for the
// lifetime of the object") -- the closest surviving proof that manager
// instances aren't accidentally shared is two independent standalone
// instances getting two independent sets of managers.
//
// Plain TEST() (not TEST_F(GenieContextTest, ...)): needs two standalone
// instances, not the one-instance-per-test GenieStandaloneTest fixture --
// and gtest forbids mixing TEST()/TEST_F() under the same suite name, so
// this gets its own suite.
TEST(GenieContextMultiInstanceTest, TwoStandaloneInstancesGetDifferentManagerInstances) {
  test::tracking_standalone sa1{std::make_unique<wish::null_renderer>()};
  test::tracking_standalone sa2{std::make_unique<wish::null_renderer>()};
  sa1.start();
  sa2.start();

  ASSERT_NE(sa1.ctx, nullptr);
  ASSERT_NE(sa2.ctx, nullptr);
  EXPECT_NE(sa1.ctx->asset_manager, sa2.ctx->asset_manager);
  EXPECT_NE(sa1.ctx->scene_manager, sa2.ctx->scene_manager);
  EXPECT_NE(sa1.ctx->event_manager, sa2.ctx->event_manager);
  EXPECT_NE(sa1.ctx->audio_manager, sa2.ctx->audio_manager);
  EXPECT_NE(sa1.ctx->nav_manager, sa2.ctx->nav_manager);

  sa1.stop();
  sa2.stop();
}

// ── __GenieAudioManager reachable and functional through dynamic dispatch ────
//
// audio_manager exposes no bison method that observes shared state as
// directly as asset_manager's load/unload/find (its own debug_* hooks are
// deliberately C++-only, not bison methods), so unlike
// RepeatedInstantiateReturnsSameAssetManager below this doesn't prove
// singleton identity behaviorally -- that's already covered directly by
// ServicesNonNullAfterSessionCreated (non-null) and
// TwoStandaloneInstancesGetDifferentManagerInstances (distinct per instance)
// above. This test's job is narrower: confirm register_audio_manager()'s
// play_music/stop_music bison methods are reachable end-to-end through
// genie::standalone's instantiate()/call() path without throwing.

TEST_F(GenieContextTest, AudioManagerPlayMusicAndStopMusicAreReachable) {
  auto proxy = sa_->instantiate("genie"_key, "__GenieAudioManager"_key).get();

  dynamic play_args;
  play_args["sound_name"_key] = std::string{"does/not/exist.wav"};
  play_args["volume"_key] = 1.0f;
  play_args["fade_in_ms"_key] = std::int32_t{0};
  EXPECT_NO_THROW(proxy.call("play_music"_key, std::move(play_args)).get());

  dynamic stop_args;
  stop_args["fade_out_ms"_key] = std::int32_t{0};
  EXPECT_NO_THROW(proxy.call("stop_music"_key, std::move(stop_args)).get());
}

// ── Singleton semantics ────────────────────────────────────────────────────
//
// Two separate instantiate() calls for the same session-singleton class must
// hand back the *same* underlying asset_manager -- proven behaviorally
// (rather than by pointer identity, which the proxy layer's by-value field
// serialization wouldn't preserve anyway, RMI or not): load a placeholder
// asset through one proxy, unload it through a second proxy for the same
// class, then confirm the first proxy's find() no longer sees it. Two
// independent instances would leave the first proxy's own cache entry
// untouched.

TEST_F(GenieContextTest, RepeatedInstantiateReturnsSameAssetManager) {
  auto proxy1 = sa_->instantiate("genie"_key, "__GenieAssetManager"_key).get();
  auto proxy2 = sa_->instantiate("genie"_key, "__GenieAssetManager"_key).get();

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
}

// ── register_engine_classes() at startup ─────────────────────────────────────

TEST(GenieRegistryTest, RegisterEngineClassesRunsAtStartupAndIsIdempotent) {
  test::tracking_standalone sa1{std::make_unique<wish::null_renderer>()};
  EXPECT_NO_THROW(sa1.start());
  sa1.stop();

  // A second standalone instance in the same process re-runs
  // register_engine_classes() as part of its own start() -- must not throw
  // on the resulting double registration.
  test::tracking_standalone sa2{std::make_unique<wish::null_renderer>()};
  EXPECT_NO_THROW(sa2.start());
  sa2.stop();
}
