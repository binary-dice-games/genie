// MIT License © 2026 Binary Dice Games
/// @file test_scene_loader.cpp
/// @brief Asynchronous scene loading (spec/35_async_loading).
#include <gtest/gtest.h>

#include "src/assets/animation_asset.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/assets/prefab_asset.hpp"
#include "src/assets/script_asset.hpp"
#include "src/events/event_manager.hpp"
#include "src/loading/asset_dependencies.hpp"
#include "src/loading/scene_loader.hpp"
#include "src/scene/prefab_codec.hpp"
#include "src/scene/script_component.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <future>
#include <string>
#include <thread>
#include <vector>

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace test = bdg::genie::test;

namespace {

class SceneLoaderTest : public test::GenieSessionTest {
 protected:
  void SetUp() override {
    test::GenieSessionTest::SetUp();
    auto& events = *ctx_->event_manager;
    for (bdg::bison::key_t channel : genie::scene_load_channels()) {
      events.subscribe(channel, [this](const genie::event& e) {
        seen_.push_back(e.channel);
        if (e.channel == "scene_load_progress"_key)
          progress_.push_back(e.params->get_as<float>("progress"_key));
        if (e.channel == "scene_load_finished"_key)
          previous_ = e.params->get_as<std::string>("previous"_key);
      });
    }
    // A world on disk, referencing one asset that does not exist.
    auto world = ctx_->scene_manager->create(bdg::bison::key_t{"source"});
    auto lyr = dynamic::create_instance("genie"_key, "Layer"_key);
    world->add_layer(bdg::bison::key_t{"Layer"}, lyr);
    auto obj = genie::object::create("hero");
    auto mesh = dynamic::instantiate<genie::sprite_component>(
        "genie"_key, "SpriteComponent"_key);
    mesh->set_image("missing.atlas#hero");
    obj->set_component(
        "SpriteComponent"_key,
        dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
    dynamic_cast<genie::layer*>(lyr.get())->add_object(
        bdg::bison::key_t{"hero"}, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    ctx_->scene_manager->save(bdg::bison::key_t{"source"}, "world.scene");
    ctx_->scene_manager->unload(bdg::bison::key_t{"source"});

    ctx_->scene_manager->create(bdg::bison::key_t{"menu"});
    ctx_->scene_manager->create(bdg::bison::key_t{"loading"});
    register_key_name(hash("menu"), "menu");
  }

  genie::scene_load_request request(
      const std::string& name,
      const std::string& loading = {}) {
    genie::scene_load_request out;
    out.path = "world.scene";
    out.name = name;
    out.loading_scene = loading;
    return out;
  }

  /// One frame, as update_session() runs it.
  bool frame() {
    const bool busy = ctx_->scene_loader->pump(nullptr, 4.0f);
    ctx_->begin_scene_frame();
    return busy;
  }

  genie::scene_load_status finish(uint32_t id) {
    for (int i = 0; i < 2000 && frame(); ++i)
      std::this_thread::sleep_for(std::chrono::milliseconds{1});
    return ctx_->scene_loader->status(id);
  }

  bdg::bison::key_t active() const {
    return ctx_->scene_manager->active();
  }

  std::vector<bdg::bison::key_t> seen_;
  std::vector<float> progress_;
  std::string previous_;
};

TEST_F(
    SceneLoaderTest,
    WithoutALoadingScreenTheCurrentSceneStaysUntilSetActive) {
  const uint32_t id = ctx_->scene_loader->load_async(request("world"));
  EXPECT_EQ(
      ctx_->scene_manager->find(bdg::bison::key_t{"world"}),
      nullptr); // returns before loading

  const auto status = finish(id);
  EXPECT_EQ(status.state, genie::scene_load_state::done);
  ASSERT_NE(ctx_->scene_manager->find(bdg::bison::key_t{"world"}), nullptr);
  EXPECT_EQ(active(), bdg::bison::key_t{"menu"});
  EXPECT_EQ(previous_, "menu");
  EXPECT_EQ(status.failed_assets, std::vector<std::string>{"missing.atlas"});

  ctx_->scene_manager->set_active(bdg::bison::key_t{"world"});
  ctx_->begin_scene_frame();
  EXPECT_EQ(active(), bdg::bison::key_t{"world"});
  EXPECT_EQ(ctx_->scene_manager->previous(), bdg::bison::key_t{"menu"});
}

TEST_F(SceneLoaderTest, EventsArriveInOrderAndProgressNeverDecreases) {
  finish(ctx_->scene_loader->load_async(request("world")));
  ASSERT_GE(seen_.size(), 3u);
  EXPECT_EQ(seen_.front(), "scene_load_started"_key);
  EXPECT_EQ(seen_.back(), "scene_load_finished"_key);
  ASSERT_FALSE(progress_.empty());
  for (size_t i = 1; i < progress_.size(); ++i)
    EXPECT_GE(progress_[i], progress_[i - 1]);
  EXPECT_FLOAT_EQ(progress_.back(), 1.0f);
}

TEST_F(SceneLoaderTest, LoadingScreenIsActiveDuringTheLoadThenTheWorld) {
  const uint32_t id =
      ctx_->scene_loader->load_async(request("world", "loading"));
  frame();
  EXPECT_EQ(active(), bdg::bison::key_t{"loading"});
  finish(id);
  EXPECT_EQ(active(), bdg::bison::key_t{"world"});
  EXPECT_EQ(previous_, "menu");
  EXPECT_EQ(ctx_->scene_manager->previous(), bdg::bison::key_t{"menu"});
}

TEST_F(SceneLoaderTest, ActivateFalseKeepsTheLoadingScreenUp) {
  auto r = request("world", "loading");
  r.activate = false;
  finish(ctx_->scene_loader->load_async(r));
  EXPECT_EQ(active(), bdg::bison::key_t{"loading"});
  EXPECT_NE(ctx_->scene_manager->find(bdg::bison::key_t{"world"}), nullptr);
}

TEST_F(SceneLoaderTest, AFailedLoadRestoresThePreviousScene) {
  auto r = request("world", "loading");
  r.path = "nothing.scene";
  const auto status = finish(ctx_->scene_loader->load_async(r));
  EXPECT_EQ(status.state, genie::scene_load_state::failed);
  EXPECT_FALSE(status.error.empty());
  EXPECT_EQ(active(), bdg::bison::key_t{"menu"});
  EXPECT_EQ(ctx_->scene_manager->find(bdg::bison::key_t{"world"}), nullptr);
  EXPECT_EQ(seen_.back(), "scene_load_failed"_key);
}

TEST_F(SceneLoaderTest, CancelAndSupersedeNeverRegisterTheScene) {
  const uint32_t first =
      ctx_->scene_loader->load_async(request("world", "loading"));
  frame();
  ctx_->scene_loader->cancel(first);
  EXPECT_EQ(finish(first).state, genie::scene_load_state::cancelled);
  EXPECT_EQ(active(), bdg::bison::key_t{"menu"});
  EXPECT_EQ(ctx_->scene_manager->find(bdg::bison::key_t{"world"}), nullptr);

  const uint32_t second = ctx_->scene_loader->load_async(request("world"));
  const uint32_t third = ctx_->scene_loader->load_async(request("world"));
  finish(third);
  EXPECT_EQ(
      ctx_->scene_loader->status(second).state,
      genie::scene_load_state::cancelled);
  EXPECT_EQ(
      ctx_->scene_loader->status(third).state, genie::scene_load_state::done);
}

TEST_F(SceneLoaderTest, UnloadCancelsAPendingLoadOfThatName) {
  register_key_name(hash("world"), "world");
  const uint32_t id = ctx_->scene_loader->load_async(request("world"));
  ctx_->scene_manager->unload(bdg::bison::key_t{"world"});
  EXPECT_EQ(finish(id).state, genie::scene_load_state::cancelled);
}

TEST_F(SceneLoaderTest, OverTheActiveSceneItAlwaysActivates) {
  auto r = request("menu");
  r.activate = false;
  EXPECT_THROW(ctx_->scene_loader->load_async(r), std::runtime_error);
  const auto before = ctx_->scene_manager->find(bdg::bison::key_t{"menu"});
  finish(ctx_->scene_loader->load_async(request("menu")));
  EXPECT_EQ(active(), bdg::bison::key_t{"menu"});
  EXPECT_NE(ctx_->scene_manager->find(bdg::bison::key_t{"menu"}), before);
  EXPECT_EQ(previous_, "");
}

TEST_F(SceneLoaderTest, BadRequestsThrow) {
  EXPECT_THROW(ctx_->scene_loader->load_async(request("")), std::runtime_error);
  EXPECT_THROW(
      ctx_->scene_loader->load_async(request("world", "world")),
      std::runtime_error);
  EXPECT_THROW(
      ctx_->scene_loader->load_async(request("world", "unknown")),
      std::runtime_error);
  auto escaping = request("world");
  escaping.path = "../world.scene";
  EXPECT_THROW(ctx_->scene_loader->load_async(escaping), std::runtime_error);
  EXPECT_THROW(ctx_->scene_loader->status(999), std::runtime_error);
}

TEST_F(SceneLoaderTest, LoadsOnTheAssetManagersWorkers) {
  // With every worker held, a load that needs an asset cannot end.
  std::atomic<bool> hold{true};
  for (int i = 0; i < 64; ++i)
    ctx_->asset_manager->pool().submit([&hold]() -> genie::load_pool::finisher {
      while (hold)
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
      return {};
    });
  auto wanted = request("world");
  wanted.preload = {"missing.png"}; // an atlas is read while discovering
  const uint32_t id = ctx_->scene_loader->load_async(wanted);
  for (int i = 0; i < 50; ++i) {
    frame();
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  EXPECT_NE(ctx_->scene_loader->status(id).state, genie::scene_load_state::done);
  hold = false;
  EXPECT_EQ(finish(id).state, genie::scene_load_state::done);
}

TEST_F(SceneLoaderTest, DestroyingTheSessionMidLoadJoinsTheWorker) {
  ctx_->scene_loader->load_async(request("world"));
  frame(); // starts the worker; TearDown destroys everything
}

TEST_F(SceneLoaderTest, DependenciesAreCollectedOnce) {
  ASSERT_NE(ctx_->scene_manager->load("world.scene", bdg::bison::key_t{"w"}), nullptr);
  auto deps =
      genie::collect_scene_dependencies(*ctx_->scene_manager->find(bdg::bison::key_t{"w"}));
  ASSERT_EQ(deps.size(), 1u);
  EXPECT_EQ(deps[0].klass, "AtlasAsset"_key);
  EXPECT_EQ(deps[0].path, "missing.atlas");
  EXPECT_EQ(genie::asset_class_for_path("a/b.atlas"), "AtlasAsset"_key);
  EXPECT_EQ(genie::asset_class_for_path("a/b.png").id, 0U);
}

TEST_F(SceneLoaderTest, AMeshSurfaceNeedsItsAtlasShaderAndTextures) {
  // spec/42_sprite_surface: the image's atlas, the shader and its textures.
  auto obj = genie::object::create("sprite");
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  mesh->set_image("textures/hero.atlas#idle");
  mesh->set_shader_name("shaders/toon.shader");
  dynamic_ptr textures{std::make_shared<dynamic>()};
  (*textures)["mask"_key] = std::string{"textures/mask.png"};
  (*mesh)["shader_textures"_key] = textures;
  obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});

  std::vector<genie::asset_dependency> deps;
  genie::collect_object_dependencies(*obj, deps);
  auto has = [&](bdg::bison::key_t klass, const std::string& path) {
    for (const auto& d : deps)
      if (d.klass == klass && d.path == path)
        return true;
    return false;
  };
  EXPECT_TRUE(has("AtlasAsset"_key, "textures/hero.atlas"));
  EXPECT_TRUE(has("ShaderAsset"_key, "shaders/toon.shader"));
  EXPECT_TRUE(has("TextureAsset"_key, "textures/mask.png"));
  EXPECT_EQ(deps.size(), 3u);
}

// What releasing idle textures keeps (spec/66 AST-2): the image files the
// loaded scenes list.
TEST_F(SceneLoaderTest, TheTexturesOfTheLoadedScenesAreListedByFile) {
  ASSERT_NE(ctx_->scene_manager->load("world.scene", bdg::bison::key_t{"w"}), nullptr);
  auto obj = genie::object::create("sprite");
  auto mesh = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  mesh->set_shader_name("shaders/toon.shader");
  dynamic_ptr textures{std::make_shared<dynamic>()};
  (*textures)["mask"_key] = std::string{"textures/mask.png"};
  (*mesh)["shader_textures"_key] = textures;
  obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(mesh)});
  auto layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  layer->add_object("Object"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  ctx_->scene_manager->find(bdg::bison::key_t{"w"})
      ->add_layer("Extra"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(layer)});

  const auto files =
      genie::collect_texture_files(*ctx_->scene_manager, *ctx_->asset_manager, ctx_->resource_dir);
  EXPECT_EQ(files.size(), 1u);
  EXPECT_TRUE(files.count(ctx_->asset_manager->file_path("textures/mask.png").string()));
}

TEST_F(SceneLoaderTest, AnImageTrackNeedsItsAtlases) {
  genie::animation_data data;
  data.add_clip("swap");
  genie::anim_key a;
  a.frame = 0;
  a.value = std::string{"textures/a.atlas#one"};
  genie::anim_key b;
  b.frame = 10;
  b.value = std::string{"textures/b.atlas#two"};
  data.set_key("swap", {}, "SpriteComponent", "image", genie::anim_type::String, a);
  data.set_key("swap", {}, "SpriteComponent", "image", genie::anim_type::String, b);
  auto asset = dynamic::instantiate<genie::animation_asset>("genie"_key, "AnimationAsset"_key);
  asset->set_data(std::move(data));

  std::vector<genie::asset_dependency> deps;
  genie::collect_asset_dependencies(*asset, "swap.anim", deps);
  ASSERT_EQ(deps.size(), 2u);
  EXPECT_EQ(deps[0].klass, "AtlasAsset"_key);
  EXPECT_EQ(deps[0].path, "textures/a.atlas");
  EXPECT_EQ(deps[1].path, "textures/b.atlas");
}

bool names(const std::vector<genie::asset_dependency>& deps, bdg::bison::key_t klass, const std::string& path) {
  return std::any_of(deps.begin(), deps.end(), [&](const auto& d) { return d.klass == klass && d.path == path; });
}

TEST_F(SceneLoaderTest, AScriptNamesTheModulesItImportsAndTheAssetsItQuotes) {
  auto script = dynamic::instantiate<genie::script_asset>("genie"_key, "ScriptAsset"_key);
  ASSERT_TRUE(script->set_source(R"(
"""The table's rules."""
import genie, scripts.game.data as data
from scripts.game.ball import Ball
from scripts.game import (rules)
# it's played with 'prefabs/cue.prefab'
BALLS = {"big": "prefabs/big_ball.prefab", 'icon': 'ui/icons.atlas#ball'}
def name(n):
    return 'scenes/' + n + '.scene', f'prefabs/{n}.prefab', 'http://a.b/c.png', 'a.b'
)"));
  std::vector<genie::asset_dependency> deps;
  genie::collect_asset_dependencies(*script, "scripts/a.py", deps);
  for (const char* module : {"scripts/game/data.py", "scripts/game/ball.py", "scripts/game/rules.py"})
    EXPECT_TRUE(names(deps, "ScriptAsset"_key, module)) << module;
  EXPECT_TRUE(names(deps, "PrefabAsset"_key, "prefabs/big_ball.prefab"));
  EXPECT_TRUE(names(deps, "PrefabAsset"_key, "prefabs/cue.prefab"));
  EXPECT_TRUE(names(deps, "AtlasAsset"_key, "ui/icons.atlas"));
  for (const auto& d : deps) {
    EXPECT_TRUE(d.optional) << d.path;
    EXPECT_EQ(d.path.find("http"), std::string::npos);
    EXPECT_NE(d.path, "a.b");
  }
}

TEST_F(SceneLoaderTest, APrefabNeedsWhatItsObjectsDo) {
  auto prefab = dynamic::instantiate<genie::prefab_asset>("genie"_key, "PrefabAsset"_key);
  auto obj = genie::object::create("ball");
  auto sprite = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  sprite->set_image("ball.atlas#eight");
  sprite->set_shader_name("ball.shader");
  obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(sprite)});
  auto scripts = dynamic::instantiate<genie::script_component>("genie"_key, "ScriptComponent"_key);
  scripts->add_slot("roll.py");
  scripts->set_param(0, "spark"_key, field{std::string{"spark.prefab"}});
  obj->set_component("ScriptComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(scripts)});
  ASSERT_TRUE(prefab->set_text(genie::to_prefab_text(*obj)));

  std::vector<genie::asset_dependency> deps;
  genie::collect_asset_dependencies(*prefab, "ball.prefab", deps);
  EXPECT_TRUE(names(deps, "AtlasAsset"_key, "ball.atlas"));
  EXPECT_TRUE(names(deps, "ShaderAsset"_key, "ball.shader"));
  EXPECT_TRUE(names(deps, "ScriptAsset"_key, "roll.py"));
  EXPECT_TRUE(names(deps, "PrefabAsset"_key, "spark.prefab")); // a script's parameter
}

TEST_F(SceneLoaderTest, AButtonNeedsTheImagesAndSoundsOfItsStates) {
  auto obj = genie::object::create("button");
  auto button = dynamic::create_instance("genie"_key, "UiButtonComponent"_key);
  button["pressed_image"_key] = std::string{"ui.atlas#pressed"};
  button["press_sound"_key] = std::string{"click.wav"};
  obj->set_component("UiButtonComponent"_key, button);
  std::vector<genie::asset_dependency> deps;
  genie::collect_object_dependencies(*obj, deps);
  EXPECT_TRUE(names(deps, "AtlasAsset"_key, "ui.atlas"));
  EXPECT_TRUE(names(deps, "SoundAsset"_key, "click.wav"));
}

// ── The start of a scene (spec/35_async_loading section 5) ──────────────────

class SceneStartTest : public SceneLoaderTest {
 protected:
  void SetUp() override {
    SceneLoaderTest::SetUp();
    ASSERT_NE(ctx_->begin_scene_frame(), nullptr); // the menu runs
  }

  void TearDown() override {
    unblock();
    SceneLoaderTest::TearDown();
  }

  /// Keeps every worker busy, so that no asset loads until unblock().
  void block() {
    std::shared_future<void> gate = gate_.get_future().share();
    for (unsigned i = 0; i < ctx_->asset_manager->pool().worker_count(); ++i)
      ctx_->asset_manager->pool().submit([gate]() -> genie::load_pool::finisher {
        gate.wait();
        return {};
      });
    blocked_ = true;
  }

  void unblock() {
    if (std::exchange(blocked_, false))
      gate_.set_value();
  }

  /// Frames until a scene runs.
  genie::scene_ptr run() {
    for (int i = 0; i < 2000; ++i) {
      if (genie::scene_ptr sc = ctx_->begin_scene_frame())
        return sc;
      std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    return nullptr;
  }

  std::promise<void> gate_;
  bool blocked_ = false;
};

TEST_F(SceneStartTest, ASceneStartsOnceItsAssetsAreLoadedOrFailed) {
  auto& scenes = *ctx_->scene_manager;
  const genie::scene_ptr menu = scenes.active_scene();
  block();
  const genie::scene_ptr world = scenes.load("world.scene", "menu"_key); // over the active one
  for (int i = 0; i < 3; ++i)
    EXPECT_EQ(ctx_->begin_scene_frame(), nullptr);
  EXPECT_TRUE(ctx_->scene_waiting);
  EXPECT_FALSE(scenes.started());
  EXPECT_EQ(ctx_->shown_scene(), menu); // the old picture stays
  unblock();
  EXPECT_EQ(run(), world); // its atlas does not exist: that holds nothing
  EXPECT_TRUE(scenes.started());
  EXPECT_EQ(ctx_->shown_scene(), world);
}

TEST_F(SceneStartTest, AStartedSceneIsNotHeldByWhatItAddsLater) {
  auto& scenes = *ctx_->scene_manager;
  const genie::scene_ptr world = scenes.load("world.scene", "menu"_key);
  ASSERT_EQ(run(), world);
  block();
  auto obj = genie::object::create("late");
  auto sprite = dynamic::instantiate<genie::sprite_component>("genie"_key, "SpriteComponent"_key);
  sprite->set_image("other.atlas#late");
  obj->set_component("SpriteComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(sprite)});
  auto layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  layer->add_object("late"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  world->add_layer("Extra"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(layer)});
  EXPECT_EQ(ctx_->begin_scene_frame(), world);
}

TEST_F(SceneStartTest, AStoppedSimulationHoldsNothingAndPlayStartsAnew) {
  auto& scenes = *ctx_->scene_manager;
  const auto set = [&](genie::context::simulation_state state) {
    ctx_->simulation.store(static_cast<int32_t>(state));
  };
  block();
  set(genie::context::simulation_state::stopped);
  const genie::scene_ptr world = scenes.load("world.scene", "menu"_key);
  EXPECT_EQ(ctx_->begin_scene_frame(), world); // the editor shows it as it loads
  set(genie::context::simulation_state::running);
  EXPECT_EQ(ctx_->begin_scene_frame(), nullptr);
  EXPECT_EQ(ctx_->shown_scene(), world);
  unblock();
  EXPECT_EQ(run(), world);
}

TEST_F(SceneStartTest, AFileAScriptOnlySeemsToNameIsNoFailure) {
  std::ofstream(ctx_->resource_dir / "talk.py") << "SAVE = 'there_is_no.prefab'\n";
  auto& scenes = *ctx_->scene_manager;
  auto sc = scenes.create("talk"_key);
  auto obj = genie::object::create("talker");
  auto scripts = dynamic::instantiate<genie::script_component>("genie"_key, "ScriptComponent"_key);
  scripts->add_slot("talk.py");
  obj->set_component("ScriptComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(scripts)});
  auto layer = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  layer->add_object("talker"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(layer)});
  scenes.save("talk"_key, "talk.scene");

  genie::scene_load_request request;
  request.path = "talk.scene";
  request.name = "next";
  const auto status = finish(ctx_->scene_loader->load_async(request));
  EXPECT_EQ(status.state, genie::scene_load_state::done);
  EXPECT_TRUE(status.failed_assets.empty());
  EXPECT_EQ(ctx_->asset_manager->find("there_is_no.prefab", "PrefabAsset"_key), nullptr);
  EXPECT_NE(ctx_->asset_manager->find("talk.py", "ScriptAsset"_key), nullptr);
}

} // namespace
