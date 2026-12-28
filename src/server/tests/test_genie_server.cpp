// MIT License © 2026 Binary Dice Games
/**
 * @file test_genie_server.cpp
 * @brief genie::server + genie::client over memory_transport: session
 *        managers reachable by RMI, client-uploaded content loads, and the
 *        server's editor event pump.
 */
#include "tests/bake_fixture.hpp"

#include <gtest/gtest.h>

#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/font_asset.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/events/event_manager.hpp"
#include "src/net/network_manager.hpp"
#include "src/physics/physics_manager.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/scripting/coroutine_manager.hpp"
#include "src/server/genie_registry.hpp"
#include "src/server/scene_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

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
  // Over RMI an object result is a reference (an object id), not a copy.
  EXPECT_TRUE(client_->ref_proxy(result, "scene"_key).has_value());

  dynamic missing;
  missing["name"_key] = "NoSuchScene"_key;
  EXPECT_FALSE(
      client_
          ->ref_proxy(
              again.call("find"_key, std::move(missing)).get(), "scene"_key)
          .has_value());
}

TEST_F(GenieServerClientTest, VisionQueriesRoundTripOverRmi) {
  auto scenes = client_->find_manager("scene_manager").get();
  dynamic create;
  create["name"_key] = "Sight"_key;
  scenes.call("create"_key, std::move(create)).get();
  dynamic activate;
  activate["name"_key] = "Sight"_key;
  scenes.call("set_active"_key, std::move(activate)).get();

  auto vision = client_->find_manager("vision_manager").get();
  ASSERT_TRUE(vision.valid());
  dynamic point;
  point["x"_key] = 10.0f;
  point["y"_key] = 0.0f;
  dynamic seen = vision.call("can_see"_key, std::move(point)).get();
  // No viewer in the scene: nothing is visible.
  EXPECT_FALSE(seen.get_as<bool>("value"_key, true));
  dynamic segment;
  segment["x1"_key] = 100.0f;
  dynamic clear = vision.call("line_of_sight"_key, std::move(segment)).get();
  EXPECT_TRUE(clear.get_as<bool>("value"_key, false));
}

TEST_F(GenieServerClientTest, FindManagerRejectsUnknownName) {
  EXPECT_THROW(client_->find_manager("no_such_manager"), std::invalid_argument);
  EXPECT_EQ(
      genie::client::manager_class_key("no_such_manager"),
      bdg::bison::key_t{0U});
  EXPECT_EQ(
      genie::client::manager_class_key("asset_manager"),
      "__GenieAssetManager"_key);
  EXPECT_EQ(
      genie::client::manager_class_key("network_manager"),
      "__GenieNetworkManager"_key);
}

TEST_F(GenieServerClientTest, FindManagerReachesTheNetworkManager) {
  auto net = client_->find_manager("network_manager").get();
  auto state = net.call("state"_key, bdg::bison::dynamic{}).get();
  EXPECT_EQ(state.get_as<std::string>("value"_key, std::string{}), "offline");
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
  in.close();  // Windows cannot remove an open file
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

TEST_F(GenieServerClientTest, UploadedAtlasFileLoadsThroughAssetManager) {
  client_
      ->upload_file("textures/a.atlas",
          genie::test::baked_atlas(R"({"page_size": 64, "channels": {"albedo": 1, "normal": 0, "depth": 0},
            "images": [{"name": "x", "page": 0, "x": 0, "y": 0, "w": 8, "h": 8}]})"))
      .get();

  auto assets = client_->find_manager("asset_manager").get();
  dynamic params;
  params["path"_key] = std::string{"textures/a.atlas"};
  params["class"_key] = "AtlasAsset"_key;
  assets.call("load"_key, std::move(params)).get();

  ASSERT_TRUE(wait_until([](genie::context& gs) {
    auto a = gs.asset_manager->find("textures/a.atlas", "AtlasAsset"_key);
    return a && a->state() == "loaded"_key;
  }));
  with_context([](genie::context& gs) {
    auto atlas = std::dynamic_pointer_cast<genie::atlas_asset>(
        gs.asset_manager->find("textures/a.atlas", "AtlasAsset"_key));
    ASSERT_NE(atlas, nullptr);
    EXPECT_TRUE(atlas->find_image("x").has_value());
  });
}

// ── Scene graph built over RMI ───────────────────────────────────────────────

namespace {

dynamic ref_params(
    const char* name_key,
    bdg::bison::key_t name,
    const char* ref_key,
    const rmi::proxy::dynamic& ref) {
  dynamic p;
  p[bdg::bison::key_t{name_key}] = name;
  p[bdg::bison::key_t{ref_key}] = ref.object_id();
  return p;
}

} // namespace

TEST_F(GenieServerClientTest, SceneAssembledWithRmiCallsIsRegisteredAndLinked) {
  auto sc = client_->instantiate("genie"_key, "Scene"_key).get();
  auto lyr = client_->instantiate("genie"_key, "Layer"_key).get();
  dynamic obj_params;
  obj_params["name"_key] = std::string{"Hero"};
  auto obj =
      client_->instantiate("genie"_key, "Object"_key, std::move(obj_params))
          .get();
  auto pose = client_->instantiate("genie"_key, "PoseComponent"_key).get();

  dynamic pos;
  pos["x"_key] = 12.0f;
  pos["y"_key] = -4.0f;
  pose.call("set_position"_key, std::move(pos)).get();
  obj.call(
         "set_component"_key,
         ref_params("class", "PoseComponent"_key, "component", pose))
      .get();
  lyr.call("add_object"_key, ref_params("name", "Hero"_key, "object", obj))
      .get();
  sc.call("add_layer"_key, ref_params("name", "L"_key, "layer", lyr)).get();

  auto scenes = client_->find_manager("scene_manager").get();
  scenes.call("add"_key, ref_params("name", "Built"_key, "scene", sc)).get();

  // The client's proxies can go: the scene graph keeps its objects.
  for (auto* p : {&sc, &lyr, &obj, &pose})
    p->destroy();

  with_context([](genie::context& gs) {
    auto built = gs.scene_manager->find("Built"_key);
    ASSERT_NE(built, nullptr);
    genie::object* hero = nullptr;
    built->for_each_layer_ordered([&](bdg::bison::key_t, genie::layer& l) {
      if (auto* of = l.findField<dynamic_ptr>("objects"_key); of && *of)
        (*of)->forEachChild<genie::object>(
            [&](bdg::bison::key_t, genie::object& o) { hero = &o; });
    });
    ASSERT_NE(hero, nullptr);
    EXPECT_EQ(hero->get_as<std::string>("name"_key, ""), "Hero");
    // __construct gave it a stable id, and add() indexed it.
    auto id = hero->id();
    EXPECT_NE(id, bdg::bison::key_t{0U});
    EXPECT_EQ(built->find_object(id), hero);
    EXPECT_NE(hero->find_component("PoseComponent"_key), nullptr);
  });
}

TEST_F(GenieServerClientTest, ReturnedObjectsAreLiveReferences) {
  auto scenes = client_->find_manager("scene_manager").get();
  dynamic create;
  create["name"_key] = "Live"_key;
  auto sc = client_->ref_proxy(
      scenes.call("create"_key, std::move(create)).get(), "scene"_key);
  ASSERT_TRUE(sc.has_value());

  // Fill the *server's* scene through the returned reference.
  auto lyr = client_->instantiate("genie"_key, "Layer"_key).get();
  dynamic obj_params;
  obj_params["name"_key] = std::string{"Hero"};
  auto obj =
      client_->instantiate("genie"_key, "Object"_key, std::move(obj_params))
          .get();
  lyr.call("add_object"_key, ref_params("name", "Hero"_key, "object", obj))
      .get();
  sc->call("add_layer"_key, ref_params("name", "L"_key, "layer", lyr)).get();
  sc->call("reindex_objects"_key, dynamic{}).get();

  // find_object hands back the live object: renaming it renames the server's.
  dynamic id = obj.get().get();
  dynamic find;
  find["id"_key] =
      id.get_as<bdg::bison::key_t>("id"_key, bdg::bison::key_t{0U});
  auto hero = client_->ref_proxy(
      sc->call("find_object"_key, std::move(find)).get(), "object"_key);
  ASSERT_TRUE(hero.has_value());
  dynamic rename;
  rename["name"_key] = std::string{"Renamed"};
  hero->set(std::move(rename)).get();
  for (auto* p : {&*sc, &lyr, &obj, &*hero})
    p->destroy();

  with_context([](genie::context& gs) {
    auto live = gs.scene_manager->find("Live"_key);
    ASSERT_NE(live, nullptr);
    std::string name;
    live->for_each_layer_ordered([&](bdg::bison::key_t, genie::layer& l) {
      if (auto* of = l.findField<dynamic_ptr>("objects"_key); of && *of)
        (*of)->forEachChild<genie::object>(
            [&](bdg::bison::key_t, genie::object& o) {
              name = o.get_as<std::string>("name"_key, "");
            });
    });
    EXPECT_EQ(name, "Renamed");
  });
}

TEST_F(GenieServerClientTest, KeyParamsAcceptStringsAndIntHashes) {
  // Clients without a native key_t (Python dicts, JSON) send names as
  // strings, or as an int hash from their key() helper.
  auto scenes = client_->find_manager("scene_manager").get();
  dynamic by_string;
  by_string["name"_key] = std::string{"ByString"};
  scenes.call("create"_key, std::move(by_string)).get();
  dynamic by_int;
  by_int["name"_key] = static_cast<int32_t>("ByInt"_key.id);
  scenes.call("create"_key, std::move(by_int)).get();

  with_context([](genie::context& gs) {
    EXPECT_NE(gs.scene_manager->find("ByString"_key), nullptr);
    EXPECT_NE(gs.scene_manager->find("ByInt"_key), nullptr);
  });
}

TEST_F(GenieServerClientTest, UnknownObjectIdRefIsRejected) {
  auto scenes = client_->find_manager("scene_manager").get();
  dynamic p;
  p["name"_key] = "Nope"_key;
  p["scene"_key] = bdg::bison::key_t{12345U};
  EXPECT_ANY_THROW(scenes.call("add"_key, std::move(p)).get());
  with_context([](genie::context& gs) {
    EXPECT_EQ(gs.scene_manager->find("Nope"_key), nullptr);
  });
}

TEST_F(GenieServerClientTest, AssetBuiltOverRmiIsAddedToAssetManager) {
  auto font = client_->instantiate("genie"_key, "FontAsset"_key).get();
  dynamic fields;
  fields["size"_key] = 24.0f;
  font.set(std::move(fields)).get();

  auto assets = client_->find_manager("asset_manager").get();
  dynamic p;
  p["path"_key] = std::string{"fonts/built.ttf"};
  p["asset"_key] = font.object_id();
  assets.call("add"_key, std::move(p)).get();

  with_context([](genie::context& gs) {
    auto found = std::dynamic_pointer_cast<genie::font_asset>(
        gs.asset_manager->find("fonts/built.ttf", "FontAsset"_key));
    ASSERT_NE(found, nullptr);
    EXPECT_FLOAT_EQ((*found)["size"_key].as<float>(), 24.0f);
    EXPECT_EQ(found->state(), "loaded"_key);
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

// render.fps 0 is uncapped, not 1 (spec/66 BUG-4).
TEST(GenieServerFpsCapTest, ZeroIsUncapped) {
  EXPECT_GT(bdg::genie::effective_fps_cap(0), 100000);
  EXPECT_EQ(bdg::genie::effective_fps_cap(1), 1);
  EXPECT_EQ(bdg::genie::effective_fps_cap(60), 60);
}
