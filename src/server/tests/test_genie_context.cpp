// MIT License © 2026 Binary Dice Games
#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/audio/audio_manager.hpp"
#include "src/events/event_manager.hpp"
#include "src/game_ui/ui_manager.hpp"
#include "src/navigation/nav_manager.hpp"
#include "src/persistence/save_manager.hpp"
#include "src/physics/physics_manager.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/script_component.hpp"
#include "src/scripting/script_manager.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <chrono>
#include <fstream>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

using namespace bdg::bison;
namespace wish = bdg::wish;
namespace genie = bdg::genie;
namespace test = bdg::genie::test;

// ── genie::context production ────────────────────────────────────────────────

using GenieContextTest = test::GenieSessionTest;

TEST_F(GenieContextTest, SessionIsActuallyAGenieContext) {
  // Proves genie::server::on_create_context() really returns a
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

// Every client connection is its own session with its own managers.
//
// Plain TEST() (not TEST_F(GenieContextTest, ...)): needs two client
// connections, not the one-client GenieSessionTest fixture -- and gtest
// forbids mixing TEST()/TEST_F() under the same suite name, so this gets its
// own suite.
TEST(GenieContextMultiSessionTest, TwoClientsGetDifferentManagerInstances) {
  rmi::transport::memory_server_transport transport;
  genie::server srv{transport, std::make_unique<wish::null_renderer>()};
  srv.start();
  genie::client c1{transport.connect()};
  genie::client c2{transport.connect()};
  c1.connect();
  c2.connect();
  // A round trip on each guarantees both sessions exist.
  c1.find_manager("scene_manager").get();
  c2.find_manager("scene_manager").get();

  std::set<genie::asset_manager*> assets;
  std::set<genie::scene_manager*> scenes;
  std::set<genie::event_manager*> events;
  {
    auto lp = srv.session_contexts().rlock();
    ASSERT_EQ(lp->size(), 2u);
    for (const auto& [id, holder] : *lp) {
      auto sess = wish::context_wlock{*holder};
      auto& gs = static_cast<genie::context&>(*sess);
      assets.insert(gs.asset_manager.get());
      scenes.insert(gs.scene_manager.get());
      events.insert(gs.event_manager.get());
    }
  }
  EXPECT_EQ(assets.size(), 2u);
  EXPECT_EQ(scenes.size(), 2u);
  EXPECT_EQ(events.size(), 2u);

  c1.disconnect();
  c2.disconnect();
  srv.stop();
}

// ── __GenieAudioManager reachable and functional through dynamic dispatch ────
//
// audio_manager exposes no bison method that observes shared state as
// directly as asset_manager's load/unload/find (its own debug_* hooks are
// deliberately C++-only, not bison methods), so unlike
// RepeatedInstantiateReturnsSameAssetManager below this doesn't prove
// singleton identity behaviorally -- that's already covered directly by
// ServicesNonNullAfterSessionCreated (non-null) and
// TwoClientsGetDifferentManagerInstances (distinct per session) above. This
// test's job is narrower: confirm register_audio_manager()'s
// play_music/stop_music bison methods are reachable end-to-end over RMI
// without throwing.

TEST_F(GenieContextTest, AudioManagerPlayMusicAndStopMusicAreReachable) {
  auto proxy =
      client_->instantiate("genie"_key, "__GenieAudioManager"_key).get();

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
  auto proxy1 =
      client_->instantiate("genie"_key, "__GenieAssetManager"_key).get();
  auto proxy2 =
      client_->instantiate("genie"_key, "__GenieAssetManager"_key).get();

  dynamic load_args;
  load_args["path"_key] = std::string{"dummy.png"};
  load_args["class"_key] = bdg::bison::key_t{"TextureAsset"};
  auto load_result = proxy1.call("load"_key, std::move(load_args)).get();
  auto loaded = client_->ref_proxy(load_result, "asset"_key);
  ASSERT_TRUE(loaded.has_value());
  loaded->destroy();

  dynamic unload_args;
  unload_args["name"_key] = std::string{"dummy.png"};
  unload_args["class"_key] = bdg::bison::key_t{"TextureAsset"};
  proxy2.call("unload"_key, std::move(unload_args)).get();

  dynamic find_args;
  find_args["name"_key] = std::string{"dummy.png"};
  find_args["class"_key] = bdg::bison::key_t{"TextureAsset"};
  auto find_result = proxy1.call("find"_key, std::move(find_args)).get();
  EXPECT_FALSE(client_->ref_proxy(find_result, "asset"_key).has_value());
}

// ── __GenieSceneManager "save" reachable and functional ──────────────────────
//
// scene_manager::save() has no other bison-method coverage (unlike
// load()/unload()/find(), it isn't exercised by any editor-window test's
// scene-loading setup) -- prove it round-trips a real file: save a freshly
// built scene under one name, save() it to a second path through the
// generic dispatch surface, then load() that second path back under a new
// name and confirm the "name" field survived the round trip.

TEST_F(GenieContextTest, CreateMethodRegistersAnEmptyFindableScene) {
  auto proxy =
      client_->instantiate("genie"_key, "__GenieSceneManager"_key).get();

  dynamic create_args;
  create_args["name"_key] = bdg::bison::key_t{"Fresh"};
  auto created = client_->ref_proxy(
      proxy.call("create"_key, std::move(create_args)).get(), "scene"_key);
  ASSERT_TRUE(created.has_value());
  created->destroy();

  dynamic find_args;
  find_args["name"_key] = bdg::bison::key_t{"Fresh"};
  auto found = client_->ref_proxy(
      proxy.call("find"_key, std::move(find_args)).get(), "scene"_key);
  ASSERT_TRUE(found.has_value());
  found->destroy();
  EXPECT_NE(ctx_->scene_manager->find(bdg::bison::key_t{"Fresh"}), nullptr);
}

TEST_F(GenieContextTest, SaveMethodWritesLoadableSceneFile) {
  auto proxy =
      client_->instantiate("genie"_key, "__GenieSceneManager"_key).get();

  auto s = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  (*s)["name"_key] = std::string{"MyScene"};
  s->save("__save_test_source.bin", ctx_->resource_dir);

  dynamic load_args;
  load_args["path"_key] = std::string{"__save_test_source.bin"};
  load_args["name"_key] = bdg::bison::key_t{"SaveSrc"};
  proxy.call("load"_key, std::move(load_args)).get();

  dynamic save_args;
  save_args["name"_key] = bdg::bison::key_t{"SaveSrc"};
  save_args["path"_key] = std::string{"__save_test_dest.bin"};
  proxy.call("save"_key, std::move(save_args)).get();

  dynamic reload_args;
  reload_args["path"_key] = std::string{"__save_test_dest.bin"};
  reload_args["name"_key] = bdg::bison::key_t{"SaveDst"};
  auto reload_result = proxy.call("load"_key, std::move(reload_args)).get();

  auto reloaded = client_->ref_proxy(reload_result, "scene"_key);
  ASSERT_TRUE(reloaded.has_value());
  EXPECT_EQ(
      reloaded->get().get().get_as<std::string>("name"_key, ""), "MyScene");
  reloaded->destroy();
}

TEST_F(GenieContextTest, SaveMethodThrowsForUnknownSceneName) {
  auto proxy =
      client_->instantiate("genie"_key, "__GenieSceneManager"_key).get();

  dynamic save_args;
  save_args["name"_key] = bdg::bison::key_t{"NeverLoaded"};
  save_args["path"_key] = std::string{"__save_test_never.bin"};
  EXPECT_THROW(proxy.call("save"_key, std::move(save_args)).get(), std::exception);
}

// ── __GenieSceneManager "for_each_scene" (C++-only, no RMI method) ───────────
//
// update_session() (src/imgui/genie_ui_renderer.cpp) relies on this to tick
// every loaded scene exactly once per frame regardless of Viewport count --
// prove it visits every currently loaded scene exactly once, and skips a
// scene unload()d before the walk.

TEST_F(GenieContextTest, ForEachSceneVisitsEveryLoadedSceneExactlyOnce) {
  ctx_->scene_manager->create(bdg::bison::key_t{"A"});
  ctx_->scene_manager->create(bdg::bison::key_t{"B"});
  ctx_->scene_manager->create(bdg::bison::key_t{"C"});
  ctx_->scene_manager->unload(bdg::bison::key_t{"B"});

  std::unordered_map<bdg::bison::key_t, int, bdg::bison::key_t, bdg::bison::key_t> visit_counts;
  ctx_->scene_manager->for_each_scene(
      [&](bdg::bison::key_t name, genie::scene&) { visit_counts[name]++; });

  EXPECT_EQ(visit_counts.size(), 2u);
  EXPECT_EQ(visit_counts[bdg::bison::key_t{"A"}], 1);
  EXPECT_EQ(visit_counts[bdg::bison::key_t{"C"}], 1);
  EXPECT_EQ(visit_counts.count(bdg::bison::key_t{"B"}), 0u);
}

// ── register_engine_classes() at startup ─────────────────────────────────────

TEST(GenieRegistryTest, RegisterEngineClassesRunsAtStartupAndIsIdempotent) {
  rmi::transport::memory_server_transport t1;
  genie::server s1{t1, std::make_unique<wish::null_renderer>()};
  EXPECT_NO_THROW(s1.start());
  s1.stop();

  // A second server in the same process re-runs register_engine_classes()
  // as part of its own start() -- must not throw on the resulting double
  // registration.
  rmi::transport::memory_server_transport t2;
  genie::server s2{t2, std::make_unique<wish::null_renderer>()};
  EXPECT_NO_THROW(s2.start());
  s2.stop();
}

// ── The active scene (spec/35_async_loading step 2) ─────────────────────────

TEST_F(GenieContextTest, OneSceneIsActiveAndSwitchesAtTheFrameBoundary) {
  auto& scenes = *ctx_->scene_manager;
  const bdg::bison::key_t a{"A"}, b{"B"};
  auto first = scenes.create(a);
  scenes.create(b);
  EXPECT_EQ(scenes.active(), a); // the first registered
  EXPECT_EQ(ctx_->begin_scene_frame(), first);

  scenes.set_active(b);
  EXPECT_EQ(scenes.active(), a); // not before the next frame
  EXPECT_EQ(ctx_->begin_scene_frame(), scenes.find(b));
  EXPECT_EQ(scenes.active(), b);
  EXPECT_EQ(scenes.previous(), a);

  EXPECT_THROW(scenes.set_active(bdg::bison::key_t{"missing"}), std::runtime_error);
  scenes.unload(b);
  EXPECT_EQ(scenes.active().id, 0U);
  EXPECT_EQ(ctx_->begin_scene_frame(), nullptr);
}

// A scene is replaced or unloaded between two frames: its scripts' last calls
// come at the next one, and still find their object.
TEST_F(GenieContextTest, ScriptsOfAReplacedSceneGetTheirLastCallsWithTheirObject) {
  std::ofstream(ctx_->resource_dir / "leaver.py")
      << "import genie\n"
         "class Leaver(genie.Behaviour):\n"
         "    def on_disable(self):\n"
         "        genie.publish('last', what='disable ' + self.object.name)\n"
         "    def on_destroy(self):\n"
         "        genie.publish('last', what='destroy ' + self.object.name)\n";
  std::vector<std::string> calls;
  auto sub = ctx_->event_manager->subscribe("last"_key, [&](const auto& event) {
    calls.push_back(event.params->template get_as<std::string>("what"_key, std::string{}));
  });
  auto& scenes = *ctx_->scene_manager;
  const auto with_script = [&](const std::string& name) {
    auto obj = genie::object::create(name);
    auto script = dynamic::instantiate<genie::script_component>("genie"_key, "ScriptComponent"_key);
    script->add_slot("leaver.py");
    obj->set_component("ScriptComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(script)});
    auto layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
    layer->add_object(bdg::bison::key_t{name}, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
    sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(layer)});
    scenes.add("A"_key, sc);
  };
  const auto frame = [&] {
    ctx_->begin_scene_frame();
    for (int i = 0; i < 2000 && ctx_->scene_waiting; ++i) { // for the script to load
      std::this_thread::sleep_for(std::chrono::milliseconds{1});
      ctx_->begin_scene_frame();
    }
    ctx_->script_manager->tick(0.016f);
    ctx_->script_manager->late_tick(0.016f);
    ctx_->event_manager->dispatch();
  };
  with_script("First");
  frame();
  with_script("Second"); // replaces the scene under its name
  frame();
  EXPECT_EQ(calls, (std::vector<std::string>{"disable First", "destroy First"}));
  calls.clear();
  scenes.unload("A"_key);
  frame();
  EXPECT_EQ(calls, (std::vector<std::string>{"disable Second", "destroy Second"}));
  ctx_->event_manager->unsubscribe(sub);
}

TEST_F(GenieContextTest, AReplacedSceneIsFreedAtTheNextFrame) {
  auto& scenes = *ctx_->scene_manager;
  std::weak_ptr<genie::scene> old = scenes.create("A"_key);
  ctx_->begin_scene_frame();
  scenes.unload("A"_key);
  EXPECT_FALSE(old.expired());
  ctx_->begin_scene_frame();
  EXPECT_TRUE(old.expired());
}

TEST_F(GenieContextTest, UiStateOfAnUnloadedSceneIsReleased) {
  auto& scenes = *ctx_->scene_manager;
  for (int i = 0; i < 3; ++i) {
    auto sc = scenes.create(bdg::bison::key_t{"A"});
    ctx_->ui_manager->layout(*sc, genie::ui_viewport{}, {});
    ctx_->begin_scene_frame();
    EXPECT_TRUE(ctx_->ui_manager->last_viewport(*sc)) << "still loaded";
    scenes.unload(bdg::bison::key_t{"A"});
    ctx_->begin_scene_frame();
    EXPECT_EQ(ctx_->ui_manager->debug_state_count(), 0U);
  }
}

TEST_F(GenieContextTest, PreviousSkipsLoadingScreensAndScratchNeverActivates) {
  auto& scenes = *ctx_->scene_manager;
  const bdg::bison::key_t world{"World"}, loading{"Loading"}, next{"Next"}, scratch{"Scratch"};
  scenes.add_scratch(scratch, scenes.create(world));
  scenes.unload(world);
  scenes.unload(scratch);
  EXPECT_EQ(scenes.active().id, 0U);

  scenes.add_scratch(scratch, bdg::bison::dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key));
  EXPECT_EQ(scenes.active().id, 0U);

  scenes.create(world);
  scenes.create(loading);
  scenes.create(next);
  scenes.mark_loading_screen(loading);
  scenes.set_active(loading);
  scenes.apply_switch();
  EXPECT_EQ(scenes.previous(), world);
  scenes.set_active(next);
  scenes.apply_switch();
  EXPECT_EQ(scenes.previous(), world);
}

// A session's context and managers are freed with the session: no manager
// may hold a strong reference back to its own session (asset_manager once
// did, leaking every session and its script VM slot).
TEST(GenieContextLifetimeTest, ClosingASessionFreesItsContextAndManagers) {
  std::weak_ptr<void> assets, scripts, events, saves;
  {
    test::session_host host{std::make_unique<wish::null_renderer>()};
    host.start();
    ASSERT_NE(host.ctx, nullptr);
    assets = host.ctx->asset_manager;
    scripts = host.ctx->script_manager;
    events = host.ctx->event_manager;
    saves = host.ctx->save_manager;
  }
  EXPECT_TRUE(assets.expired());
  EXPECT_TRUE(scripts.expired());
  EXPECT_TRUE(events.expired());
  EXPECT_TRUE(saves.expired());
}
