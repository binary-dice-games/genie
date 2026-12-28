// MIT License © 2026 Binary Dice Games
/// @file test_scene_loader.cpp
/// @brief Asynchronous scene loading (spec/35_async_loading).
#include <gtest/gtest.h>

#include "src/assets/animation_asset.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/events/event_manager.hpp"
#include "src/loading/asset_dependencies.hpp"
#include "src/loading/scene_loader.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <atomic>
#include <chrono>
#include <fstream>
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

} // namespace
