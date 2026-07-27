// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/server/genie_registry.hpp"
#include "src/server/genie_server.hpp"

#include "src/rmi/rmi.hpp"

#include <memory>
#include <mutex>
#include <utility>
#include <vector>

using namespace bdg::bison;
using namespace bdg::bison::rmi;
using namespace bdg::bison::rmi::transport;
namespace wish = bdg::wish;
namespace genie = bdg::genie;

namespace {

// Records every genie::context handed to on_session_created, downcast from
// the wish::context& the hook receives -- proves genie::server's
// on_create_context() override actually produces a genie::context, not a
// plain wish::context.
class tracking_server : public genie::server {
 public:
  tracking_server(server_transport_iface& t, std::unique_ptr<wish::renderer> r) : genie::server(t, std::move(r)) {}

  std::mutex mtx;
  std::vector<genie::context*> sessions;

 protected:
  void on_session_created(wish::context& s) override {
    // Per genie::server's class doc: a further override must call the base
    // implementation to keep the asset/scene/event manager attachment.
    genie::server::on_session_created(s);
    std::lock_guard<std::mutex> lk(mtx);
    sessions.push_back(&static_cast<genie::context&>(s));
  }
};

} // namespace

// ── genie::context production ────────────────────────────────────────────────

TEST(GenieContextTest, ClientConnectProducesGenieContext) {
  memory_server_transport transport;
  tracking_server srv{transport, std::make_unique<wish::null_renderer>()};
  srv.start();

  {
    client c{transport.connect()};
    c.connect();

    std::lock_guard<std::mutex> lk(srv.mtx);
    ASSERT_EQ(srv.sessions.size(), 1u);
    EXPECT_NE(dynamic_cast<genie::context*>(srv.sessions[0]), nullptr);

    c.disconnect();
  }

  srv.stop();
}

// ── Service attachment ────────────────────────────────────────────────────────

TEST(GenieContextTest, ServicesNonNullAfterSessionCreated) {
  memory_server_transport transport;
  tracking_server srv{transport, std::make_unique<wish::null_renderer>()};
  srv.start();

  {
    client c{transport.connect()};
    c.connect();

    std::lock_guard<std::mutex> lk(srv.mtx);
    ASSERT_EQ(srv.sessions.size(), 1u);
    genie::context* ctx = srv.sessions[0];
    EXPECT_NE(ctx->asset_manager, nullptr);
    EXPECT_NE(ctx->scene_manager, nullptr);
    EXPECT_NE(ctx->event_manager, nullptr);
    EXPECT_NE(ctx->audio_manager, nullptr);
    EXPECT_NE(ctx->physics_manager, nullptr);
    EXPECT_NE(ctx->nav_manager, nullptr);

    c.disconnect();
  }

  srv.stop();
}

TEST(GenieContextTest, TwoSessionsGetDifferentManagerInstances) {
  memory_server_transport transport;
  tracking_server srv{transport, std::make_unique<wish::null_renderer>()};
  srv.start();

  {
    client c1{transport.connect()};
    client c2{transport.connect()};
    c1.connect();
    c2.connect();

    std::lock_guard<std::mutex> lk(srv.mtx);
    ASSERT_EQ(srv.sessions.size(), 2u);
    EXPECT_NE(srv.sessions[0]->asset_manager, srv.sessions[1]->asset_manager);
    EXPECT_NE(srv.sessions[0]->scene_manager, srv.sessions[1]->scene_manager);
    EXPECT_NE(srv.sessions[0]->event_manager, srv.sessions[1]->event_manager);
    EXPECT_NE(srv.sessions[0]->audio_manager, srv.sessions[1]->audio_manager);
    EXPECT_NE(srv.sessions[0]->nav_manager, srv.sessions[1]->nav_manager);

    c1.disconnect();
    c2.disconnect();
  }

  srv.stop();
}

// ── __GenieAudioManager reachable and functional over RMI ────────────────────
//
// audio_manager exposes no RMI method that observes shared state as
// directly as asset_manager's load/unload/find (its own debug_* hooks are
// deliberately C++-only, not bison methods), so unlike
// RepeatedInstantiateReturnsSameAssetManager below this doesn't prove
// singleton identity behaviorally -- that's already covered directly by
// ServicesNonNullAfterSessionCreated (non-null) and
// TwoSessionsGetDifferentManagerInstances (distinct per session) above.
// This test's job is narrower: confirm register_audio_manager()'s
// play_music/stop_music RMI methods are reachable end-to-end through a real
// client connection without throwing.

TEST(GenieContextTest, AudioManagerPlayMusicAndStopMusicAreReachableOverRmi) {
  memory_server_transport transport;
  tracking_server srv{transport, std::make_unique<wish::null_renderer>()};
  srv.start();

  {
    client c{transport.connect()};
    c.connect();

    auto proxy = c.instantiate("genie"_key, "__GenieAudioManager"_key).get();

    dynamic play_args;
    play_args["sound_name"_key] = std::string{"does/not/exist.wav"};
    play_args["volume"_key] = 1.0f;
    play_args["fade_in_ms"_key] = std::int32_t{0};
    EXPECT_NO_THROW(proxy.call("play_music"_key, std::move(play_args)).get());

    dynamic stop_args;
    stop_args["fade_out_ms"_key] = std::int32_t{0};
    EXPECT_NO_THROW(proxy.call("stop_music"_key, std::move(stop_args)).get());

    c.disconnect();
  }

  srv.stop();
}

// ── Singleton semantics over RMI ─────────────────────────────────────────────
//
// Two separate instantiate() calls for the same session-singleton class must
// hand back the *same* underlying asset_manager -- proven behaviorally
// (rather than by pointer identity, which RMI's by-value field serialization
// wouldn't preserve across the wire anyway): load a placeholder asset through
// one proxy, unload it through a second proxy for the same class, then
// confirm the first proxy's find() no longer sees it. Two independent
// instances would leave the first proxy's own cache entry untouched.

TEST(GenieContextTest, RepeatedInstantiateReturnsSameAssetManager) {
  memory_server_transport transport;
  tracking_server srv{transport, std::make_unique<wish::null_renderer>()};
  srv.start();

  {
    client c{transport.connect()};
    c.connect();

    auto proxy1 = c.instantiate("genie"_key, "__GenieAssetManager"_key).get();
    auto proxy2 = c.instantiate("genie"_key, "__GenieAssetManager"_key).get();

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

    c.disconnect();
  }

  srv.stop();
}

// ── register_engine_classes() at startup ─────────────────────────────────────

TEST(GenieContextTest, RegisterEngineClassesRunsAtStartupAndIsIdempotent) {
  memory_server_transport t1;
  tracking_server s1{t1, std::make_unique<wish::null_renderer>()};
  EXPECT_NO_THROW(s1.start());
  s1.stop();

  // A second server instance in the same process re-runs
  // register_engine_classes() as part of its own start() -- must not throw
  // on the resulting double registration.
  memory_server_transport t2;
  tracking_server s2{t2, std::make_unique<wish::null_renderer>()};
  EXPECT_NO_THROW(s2.start());
  s2.stop();
}
