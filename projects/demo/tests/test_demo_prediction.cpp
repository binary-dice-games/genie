// MIT License © 2026 Binary Dice Games
/// @file test_demo_prediction.cpp
/// @brief The demo's predicted mover, and its arena scene.
///
/// `scenes/prediction.scene` is made from the multiplayer scene: run this
/// binary with GENIE_WRITE_DEMO_SCENE=1 to write it again.
#include "demo_mover.hpp"

#include "src/baked/baked_scene.hpp"
#include "src/net/tests/net_test_harness.hpp"
#include "src/scene/scene_codec.hpp"
#include "src/scene/trigger_component.hpp"

#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>

using namespace bdg::bison;
using namespace bdg::genie;
using namespace bdg::genie::demo;
using namespace bdg::genie::test;
namespace bison = bdg::bison;
namespace fs = std::filesystem;

namespace {

const fs::path kAssets = fs::path(GENIE_DEMO_ASSETS_DIR);
constexpr const char* kScene = "scenes/prediction.scene";

void register_classes_once() {
  register_engine_classes();
  static const bool done = [] {
    register_demo_classes();
    return true;
  }();
  (void)done;
}

std::shared_ptr<object> make_mover(const std::string& name) {
  auto obj = make_net_object(name, 0.0f, 0.0f);
  (*obj->find_component("NetworkComponent"_key))["authority"_key] = "Predicted"_key;
  obj->set_component("DemoMoverComponent"_key,
      dynamic_ptr{std::static_pointer_cast<dynamic>(
          dynamic::instantiate<demo_mover_component>("genie"_key, "DemoMoverComponent"_key))});
  return obj;
}

std::vector<object*> roots_of(scene& sc) {
  std::vector<object*> out;
  sc.for_each_layer_ordered([&](bison::key_t, layer& lyr) {
    lyr.for_each_descendant([&](object& o) { out.push_back(&o); });
  });
  return out;
}

/// A scene source (JSON text under assets/, not a baked file) linked as
/// scene::load links a baked one.
scene_ptr load_source(const char* path) {
  std::ifstream in(kAssets / path, std::ios::binary);
  if (!in)
    throw std::runtime_error(std::string("cannot open scene source ") + path);
  std::ostringstream text;
  text << in.rdbuf();
  auto sc = from_scene_json(baked::scene_document_from_text(text.str()));
  sc->for_each_layer_ordered([](bison::key_t, layer& lyr) { lyr.link_objects(); });
  sc->reindex_objects();
  return sc;
}

/// The multiplayer room without its key and door, marked as the arena.
void write_scene() {
  auto sc = load_source("scenes/multiplayer.scene");
  const std::map<std::string, std::string> texts{
      {"Title", "Prediction"}, {"Help", "WASD: move   Space: dash   H: help   Esc: hub"}, {"Status", ""}};
  sc->for_each_layer_ordered([&](bison::key_t, layer& lyr) {
    std::vector<object*> gone;
    lyr.for_each_descendant([&](object& obj) {
      const auto name = obj.get_as<std::string>("name"_key, std::string{});
      if (name == "Game" || name == "Key" || name == "Door")
        gone.push_back(&obj);
      else if (name == "NetInfo")
        obj.remove_component("ScriptComponent"_key);
      if (auto it = texts.find(name); it != texts.end())
        if (component* text = obj.find_component("TextComponent"_key))
          (*text)["text"_key] = it->second;
    });
    auto* objects = lyr.findField<dynamic_ptr>("objects"_key);
    if (!objects || !*objects)
      return;
    for (object* obj : gone) {
      bison::key_t key{0U};
      (*objects)->forEach([&](bison::key_t k, const bison::field& f) {
        if (f.is<dynamic_ptr>() && f.as<dynamic_ptr>().get() == obj)
          key = k;
      });
      if (key.id == 0U)
        continue;
      lyr.remove_subtree(*obj);
      remove_collection_entry(lyr, "objects"_key, key);
    }
  });
  auto arena = object::create("Arena");
  (*arena)["id"_key] = bison::rmi::shared::generate_id();
  arena->set_component("DemoPredictionComponent"_key,
      dynamic_ptr{std::static_pointer_cast<dynamic>(
          dynamic::instantiate<component>("genie"_key, "DemoPredictionComponent"_key))});
  bool added = false;
  sc->for_each_layer_ordered([&](bison::key_t, layer& lyr) {
    if (!added) {
      lyr.add_object("Arena"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(arena)});
      added = true;
    }
  });
  sc->reindex_objects();
  std::ofstream(kAssets / kScene, std::ios::binary) << to_scene_text(*sc);
}

} // namespace

TEST(DemoPrediction, TheMoverWalksDashesAndStopsAtTheWalls) {
  register_classes_once();
  mover_input in;
  demo_mover_simulation sim([&] { return in; });
  auto obj = make_mover("m");
  const auto run = [&](int steps) {
    for (int i = 0; i < steps; ++i) {
      sim.latch_input(*obj);
      std::vector<std::byte> command;
      sim.sample_input(*obj, command);
      sim.step(*obj, command, sim_step{1, 0.1f, false, 0});
    }
  };
  in.x = 1.0f;
  run(1);
  EXPECT_NEAR(position_of(obj.get())[0], 14.0f, 0.01f);
  in.dash = true;
  run(3); // one press, one dash
  EXPECT_NEAR(position_of(obj.get())[0], 14.0f * 4 + 80.0f, 0.01f);
  run(100);
  EXPECT_FLOAT_EQ(position_of(obj.get())[0], 300.0f);
}

TEST(DemoPrediction, TheOwnerAgreesWithTheHost) {
  register_classes_once();
  net_settings settings;
  settings.sim_rate = 50.0f;
  net_test_world w(settings);
  auto& host = w.add("host");
  auto& client = w.add("client");
  mover_input in;
  host.net->register_simulation(std::make_shared<demo_mover_simulation>([] { return mover_input{}; }));
  client.net->register_simulation(std::make_shared<demo_mover_simulation>([&] { return in; }));
  make_arena(w, {make_mover("m")});
  ASSERT_TRUE(start_session(w));
  host.net->set_owner(*host.find("m"), client.net->local_peer());
  ASSERT_TRUE(w.step_until([&] { return client.net->predicts(*client.find("m")); }));
  const auto run = [&](int frames) {
    for (int i = 0; i < frames; ++i) {
      w.hub->advance(20);
      host.net->debug_step(0.02);
      client.net->debug_step(0.02);
    }
  };
  in = {1.0f, 0.5f, false};
  run(30);
  in.dash = true;
  run(30);
  in = {};
  run(30);
  EXPECT_EQ(client.net->corrections(), 0u);
  EXPECT_NEAR(position_of(client.find("m"))[0], position_of(host.find("m"))[0], 0.01f);
  EXPECT_GT(position_of(host.find("m"))[0], 100.0f);
}

TEST(DemoPrediction, TheArenaSceneHasAMarkerAndATextPanel) {
  register_classes_once();
  if (std::getenv("GENIE_WRITE_DEMO_SCENE"))
    write_scene();
  auto sc = load_source(kScene);
  int arenas = 0;
  std::vector<std::string> names;
  for (object* o : roots_of(*sc)) {
    names.push_back(o->get_as<std::string>("name"_key, std::string{}));
    if (o->find_component("DemoPredictionComponent"_key))
      ++arenas;
  }
  const auto has = [&](const char* n) { return std::find(names.begin(), names.end(), n) != names.end(); };
  EXPECT_EQ(arenas, 1);
  EXPECT_TRUE(has("Main Camera"));
  EXPECT_TRUE(has("NetInfo"));
  EXPECT_TRUE(has("Status"));
  EXPECT_FALSE(has("Door"));
  EXPECT_FALSE(has("Game"));
}
