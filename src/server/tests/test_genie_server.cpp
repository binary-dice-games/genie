// MIT License © 2026 Binary Dice Games
/**
 * @file test_genie_server.cpp
 * @brief genie::server + genie::client over memory_transport: session
 *        managers reachable by RMI, client-uploaded content loads, and the
 *        server's editor event pump.
 */
#include <gtest/gtest.h>

#include "src/assets/material_asset.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <thread>

using namespace bdg::bison;

namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace test = bdg::genie::test;

namespace {

class GenieServerClientTest : public test::GenieServerTest {};

} // namespace

// ── Lifecycle
// ─────────────────────────────────────────────────────────────────

TEST(GenieServerLifecycleTest, StartStopWithoutClientDoesNotHang) {
  rmi::transport::memory_server_transport transport;
  genie::server srv{transport, std::make_unique<wish::null_renderer>()};
  srv.start();
  srv.stop();
  srv.stop(); // idempotent
}

TEST_F(GenieServerClientTest, SessionGetsGenieContextWithManagers) {
  with_context([](genie::context& gs) {
    EXPECT_NE(gs.scene_manager, nullptr);
    EXPECT_NE(gs.asset_manager, nullptr);
    EXPECT_NE(gs.event_manager, nullptr);
    EXPECT_NE(gs.editor_manager, nullptr);
    EXPECT_NE(gs.physics_manager, nullptr);
    EXPECT_NE(gs.coroutine_manager, nullptr);
  });
}

// ── Manager lookup over RMI ──────────────────────────────────────────────────

TEST_F(GenieServerClientTest, FindManagerResolvesToTheSessionInstance) {
  auto scenes = client_->find_manager("scene_manager").get();
  ASSERT_TRUE(scenes.valid());

  dynamic params;
  params["name"_key] = "Fixture"_key;
  scenes.call("create"_key, std::move(params)).get();

  with_context([](genie::context& gs) {
    EXPECT_NE(gs.scene_manager->find("Fixture"_key), nullptr);
  });

  // A second lookup reaches the same instance, not a fresh one.
  auto again = client_->find_manager("scene_manager").get();
  dynamic find_params;
  find_params["name"_key] = "Fixture"_key;
  dynamic result = again.call("find"_key, std::move(find_params)).get();
  auto* found = result.findField<dynamic_ptr>("scene"_key);
  EXPECT_TRUE(found && *found);
}

TEST_F(GenieServerClientTest, FindManagerRejectsUnknownName) {
  EXPECT_THROW(client_->find_manager("no_such_manager"), std::invalid_argument);
  EXPECT_EQ(
      genie::client::manager_class_key("no_such_manager"),
      bdg::bison::key_t{0U});
  EXPECT_EQ(
      genie::client::manager_class_key("asset_manager"),
      "__GenieAssetManager"_key);
}

// ── Client-uploaded content ──────────────────────────────────────────────────

TEST_F(GenieServerClientTest, UploadedSceneLoadsThroughSceneManager) {
  genie::register_engine_classes();
  auto sc = dynamic::instantiate<genie::scene>("genie"_key, "Scene"_key);
  auto lyr = dynamic::instantiate<genie::layer>("genie"_key, "Layer"_key);
  sc->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});

  // Serialize locally, upload the bytes, load on the server.
  auto scratch = std::filesystem::temp_directory_path() /
      ("genie_server_test_" +
       std::string(
           ::testing::UnitTest::GetInstance()->current_test_info()->name()));
  std::filesystem::create_directories(scratch);
  sc->save("level.bin", scratch);
  std::ifstream in(scratch / "level.bin", std::ios::binary);
  std::string bytes(
      (std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  std::filesystem::remove_all(scratch);
  client_->upload_file("levels/level.bin", bytes).get();

  auto scenes = client_->find_manager("scene_manager").get();
  dynamic params;
  params["path"_key] = std::string{"levels/level.bin"};
  params["name"_key] = "Level"_key;
  scenes.call("load"_key, std::move(params)).get();

  with_context([](genie::context& gs) {
    auto loaded = gs.scene_manager->find("Level"_key);
    ASSERT_NE(loaded, nullptr);
    size_t layers = 0;
    loaded->for_each_layer_ordered(
        [&](bdg::bison::key_t, genie::layer&) { ++layers; });
    EXPECT_EQ(layers, 1u);
  });
}

TEST_F(GenieServerClientTest, UploadedMatFileLoadsThroughAssetManager) {
  client_
      ->upload_file(
          "materials/red.mat",
          R"({"image": "a.atlas#x", "color": [1.0, 0.0, 0.0, 1.0]})")
      .get();

  auto assets = client_->find_manager("asset_manager").get();
  dynamic params;
  params["path"_key] = std::string{"materials/red.mat"};
  params["class"_key] = "MaterialAsset"_key;
  assets.call("load"_key, std::move(params)).get();

  ASSERT_TRUE(wait_until([](genie::context& gs) {
    auto a = gs.asset_manager->find("materials/red.mat", "MaterialAsset"_key);
    return a && a->state() == "loaded"_key;
  }));
  with_context([](genie::context& gs) {
    auto mat = std::dynamic_pointer_cast<genie::material_asset>(
        gs.asset_manager->find("materials/red.mat", "MaterialAsset"_key));
    ASSERT_NE(mat, nullptr);
    EXPECT_EQ(mat->image_name(), "x");
  });
}

// ── Editor event pump ────────────────────────────────────────────────────────

TEST_F(GenieServerClientTest, EditorEventsAreDeliveredWithoutAWidgetEvent) {
  // A subscriber taking the session lock itself, like the editor windows do:
  // proves the pump dispatches outside that lock.
  std::atomic<int> delivered{0};
  with_context([&](genie::context& gs) {
    gs.event_manager->subscribe(
        "on_editor_select_object"_key,
        [&, sync = session_](const genie::event&) {
          auto lock = wish::context_wlock{*sync};
          delivered.fetch_add(1);
        });
    // Enqueue only -- e.g. what Viewport click-to-select does on the render
    // thread, with no widget event to dispatch it afterwards.
    gs.event_manager->send(
        "on_editor_select_object"_key, bdg::bison::key_t{0U}, nullptr);
  });

  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{5};
  while (delivered.load() == 0 && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds{5});
  EXPECT_EQ(delivered.load(), 1);
}
