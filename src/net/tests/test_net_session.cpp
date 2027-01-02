// MIT License © 2026 Binary Dice Games
/// @file test_net_session.cpp
/// @brief Handshake, join snapshots, scene changes, leaving and timeouts
///        (spec/39_networking/PLAN.md step 5).
#include "src/events/event_manager.hpp"
#include "src/net/network_manager.hpp"
#include "src/net/tests/net_test_harness.hpp"
#include "src/scene/script_component.hpp"
#include "src/server/scene_manager.hpp"

#include "src/editor/editor_manager.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <imgui/imgui_renderer.hpp>

#include <chrono>
#include <fstream>
#include <thread>

using namespace bdg::bison;
using namespace bdg::genie;
using namespace bdg::genie::test;
namespace bison = bdg::bison;

namespace {

bool near(const std::vector<float>& v, float x, float y) {
  return v.size() >= 2 && std::abs(v[0] - x) < 1e-4f && std::abs(v[1] - y) < 1e-4f;
}

/// Remove top-level object @p name of layer "L" (added by make_arena).
void remove_top_level(net_test_app& app, const std::string& name) {
  auto sc = app.sc();
  object* obj = app.find(name);
  ASSERT_NE(obj, nullptr);
  sc->for_each_layer_ordered([&](bison::key_t, layer& lyr) {
    if (lyr.findField("objects"_key)) {
      lyr.remove_subtree(*obj);
      remove_collection_entry(lyr, "objects"_key, bison::key_t{name});
    }
  });
  sc->reindex_objects();
}

std::string reason_of(const std::shared_ptr<std::vector<dynamic_ptr>>& events) {
  if (events->empty())
    return {};
  return events->back()->get_as<std::string>("reason"_key, std::string{});
}

} // namespace

// ── Handshake ──────────────────────────────────────────────────────────────

TEST(NetSession, MismatchedContentIsRejectedWithAReason) {
  net_test_world w;
  w.add("host");
  auto& joiner = w.add("joiner");
  make_arena(w, {make_net_object("Box", 1, 2)});
  {
    std::ofstream extra(joiner.res / "other.scene");
    extra << "different";
  }
  auto ended = joiner.record("session_ended");
  w.apps.front()->net->host(kTestPort, net_mode::client_server, "host");
  joiner.net->connect("host", kTestPort);
  ASSERT_TRUE(w.step_until([&] { return joiner.net->state() == net_state::offline; }));
  joiner.dispatch();
  ASSERT_EQ(ended->size(), 1u);
  EXPECT_NE(reason_of(ended).find("different content"), std::string::npos) << reason_of(ended);
  EXPECT_EQ(w.apps.front()->net->peer_ids().size(), 1u);
}

TEST(NetSession, MismatchedProtocolVersionIsRejectedWithAReason) {
  net_test_world w;
  w.add("host");
  make_arena(w, {make_net_object("Box", 1, 2)});
  w.apps.front()->net->host(kTestPort, net_mode::client_server, "host");
  loopback_driver raw{w.hub, "raw"};
  const net_link_id link = raw.connect(net_endpoint{"host", kTestPort});
  std::vector<net_driver_event> evs;
  ASSERT_TRUE(w.step_until([&] {
    raw.poll(evs);
    for (const auto& e : evs)
      if (e.type == net_driver_event::kind::connected)
        return true;
    return false;
  }));
  auto hello = encode(msg_hello{"net_test", 0, "old", "", 0});
  hello[0] = std::byte{static_cast<uint8_t>(kNetProtocolVersion + 1)};
  raw.send(link, net_channel::reliable, hello);
  msg_reject reject;
  evs.clear();
  ASSERT_TRUE(w.step_until([&] {
    raw.poll(evs);
    for (const auto& e : evs)
      if (e.type == net_driver_event::kind::received && decode(e.payload, reject))
        return true;
    return false;
  }));
  EXPECT_NE(reject.reason.find("protocol version"), std::string::npos);
}

TEST(NetSession, PeersGetIdsAndJoinEvents) {
  net_test_world w;
  auto& host = w.add("host");
  auto& a = w.add("a");
  auto& b = w.add("b");
  make_arena(w, {make_net_object("Box", 1, 2)});
  auto host_joined = host.record("peer_joined");
  auto a_joined = a.record("peer_joined");
  ASSERT_TRUE(start_session(w));
  EXPECT_EQ(host.net->local_peer(), 1);
  EXPECT_EQ(a.net->local_peer(), 2);
  EXPECT_EQ(b.net->local_peer(), 3);
  EXPECT_EQ(host.net->peer_ids(), (std::vector<uint8_t>{1, 2, 3}));
  ASSERT_TRUE(w.step_until([&] { return a.net->peer_ids().size() == 3; }));
  EXPECT_EQ(a.net->peer_name(3), "b");
  host.dispatch();
  a.dispatch();
  EXPECT_EQ(host_joined->size(), 2u);
  EXPECT_EQ(a_joined->size(), 1u); // b; the host was known before
  EXPECT_EQ(a_joined->front()->get_as<int32_t>("peer"_key, 0), 3);
}

// ── Join snapshot ──────────────────────────────────────────────────────────

TEST(NetSession, LateJoinerGetsCurrentValuesNotTheFiles) {
  net_test_world w;
  auto& host = w.add("host");
  auto& joiner = w.add("joiner");
  make_arena(w, {make_net_object("Box", 1, 2), make_net_object("Crate", 0, 0), make_net_object("Barrel", 3, 3)});
  object* plain = nullptr;
  {
    // A non-networked scene-file object.
    auto rock = object::create("Rock");
    auto sc = host.sc();
    sc->for_each_layer_ordered([&](bison::key_t, layer& lyr) {
      lyr.add_object("Rock"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(rock)});
    });
    sc->reindex_objects();
    plain = rock.get();
  }
  // Re-save so the joiner's file has Rock too (the host's live scene is the source).
  host.sc()->save("arena.scene", host.res);
  std::filesystem::copy_file(host.res / "arena.scene", joiner.res / "arena.scene",
      std::filesystem::copy_options::overwrite_existing);
  ASSERT_NE(plain, nullptr);

  host.net->host(kTestPort, net_mode::client_server, "host");
  pose_of(host.find("Box"))->set_position(50, 60);
  (*host.find("Box"))["visible"_key] = false;
  remove_top_level(host, "Crate");
  remove_top_level(host, "Rock");
  w.step();
  joiner.net->connect("host", kTestPort);
  ASSERT_TRUE(w.step_until([&] { return joiner.net->state() == net_state::connected; }));

  EXPECT_TRUE(near(position_of(joiner.find("Box")), 50, 60));
  EXPECT_FALSE(joiner.find("Box")->get_as<bool>("visible"_key, true));
  EXPECT_EQ(joiner.count("Crate"), 0);
  EXPECT_EQ(joiner.count("Rock"), 0);
  EXPECT_EQ(joiner.count("Barrel"), 1);
}

TEST(NetSession, HostSceneChangeReachesEveryPeerAndReSnapshots) {
  net_test_world w;
  auto& host = w.add("host");
  auto& a = w.add("a");
  auto& b = w.add("b");
  make_arena(w, {make_net_object("Box", 1, 2)});
  {
    // A second scene in every sandbox.
    auto sc2 = dynamic::instantiate<scene>("genie"_key, "Scene"_key);
    auto lyr = dynamic::instantiate<layer>("genie"_key, "Layer"_key);
    (*lyr)["name"_key] = std::string{"L"};
    sc2->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
    auto other = make_net_object("Other", 4, 4);
    lyr->add_object("Other"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(other)});
    w.save_everywhere(*sc2, "level2.scene");
  }
  ASSERT_TRUE(start_session(w));
  register_key_name(bison::key_t{"Level2"}.id, "Level2");
  host.scenes->load("level2.scene", bison::key_t{"Level2"});
  host.scenes->set_active(bison::key_t{"Level2"});
  host.scenes->apply_switch();
  w.step(); // the host notices the switch
  ASSERT_NE(host.find("Other"), nullptr);
  pose_of(host.find("Other"))->set_position(7, 7);
  ASSERT_TRUE(w.step_until([&] {
    return a.find("Other") && b.find("Other") && a.net->state() == net_state::connected &&
        b.net->state() == net_state::connected;
  }));
  EXPECT_EQ(a.count("Box"), 0);
  EXPECT_TRUE(w.step_until([&] { return near(position_of(a.find("Other")), 7, 7); }));
  EXPECT_TRUE(near(position_of(b.find("Other")), 7, 7));
  pose_of(host.find("Other"))->set_position(8, 9);
  EXPECT_TRUE(w.step_until([&] { return near(position_of(b.find("Other")), 8, 9); }));
}

TEST(NetSession, NonHostSceneLoadRaises) {
  net_test_world w;
  w.add("host");
  auto& joiner = w.add("joiner");
  make_arena(w, {make_net_object("Box", 1, 2)});
  ASSERT_TRUE(start_session(w));
  const bison::key_t active = joiner.scenes->active();
  ASSERT_NE(active.id, 0u);
  EXPECT_THROW(joiner.scenes->load("arena.scene", active), std::runtime_error);
  // Another name is a local, non-active scene: allowed; activating it is not.
  EXPECT_NO_THROW(joiner.scenes->load("arena.scene", bison::key_t{"Local"}));
  EXPECT_THROW(joiner.scenes->set_active(bison::key_t{"Local"}), std::runtime_error);
  joiner.net->disconnect();
  EXPECT_NO_THROW(joiner.scenes->set_active(bison::key_t{"Local"}));
}

// ── Leaving ────────────────────────────────────────────────────────────────

TEST(NetSession, HostLeavingEndsTheSessionOnPeers) {
  net_test_world w;
  auto& host = w.add("host");
  auto& joiner = w.add("joiner");
  make_arena(w, {make_net_object("Box", 1, 2)});
  ASSERT_TRUE(start_session(w));
  auto ended = joiner.record("session_ended");
  host.net->disconnect();
  ASSERT_TRUE(w.step_until([&] { return joiner.net->state() == net_state::offline; }));
  joiner.dispatch();
  EXPECT_EQ(reason_of(ended), "host_left");
  EXPECT_EQ(joiner.count("Box"), 1); // objects stay, now local
  EXPECT_TRUE(joiner.net->is_authority(*joiner.find("Box")));
}

TEST(NetSession, PeerLeavingIsAnnounced) {
  net_test_world w;
  auto& host = w.add("host");
  auto& a = w.add("a");
  auto& b = w.add("b");
  make_arena(w, {make_net_object("Box", 1, 2)});
  ASSERT_TRUE(start_session(w));
  ASSERT_TRUE(w.step_until([&] { return a.net->peer_ids().size() == 3; }));
  auto host_left = host.record("peer_left");
  auto a_left = a.record("peer_left");
  b.net->disconnect();
  ASSERT_TRUE(w.step_until([&] { return a.net->peer_ids().size() == 2; }));
  host.dispatch();
  a.dispatch();
  ASSERT_EQ(host_left->size(), 1u);
  EXPECT_EQ(host_left->front()->get_as<int32_t>("peer"_key, 0), 3);
  EXPECT_EQ(host_left->front()->get_as<std::string>("name"_key, std::string{}), "b");
  ASSERT_EQ(a_left->size(), 1u);
}

TEST(NetSession, SilentPeersTimeOut) {
  net_settings s;
  s.timeout_ms = 1000;
  net_test_world w{s};
  auto& host = w.add("host");
  auto& joiner = w.add("joiner");
  make_arena(w, {make_net_object("Box", 1, 2)});
  ASSERT_TRUE(start_session(w));
  auto ended = joiner.record("session_ended");
  // The host stops answering: only the joiner steps.
  for (int i = 0; i < 60 && joiner.net->state() != net_state::offline; ++i) {
    w.hub->advance(50);
    joiner.net->debug_step();
  }
  // Delivered by the step that timed out: an app without a session steps no more.
  EXPECT_EQ(joiner.net->state(), net_state::offline);
  EXPECT_EQ(reason_of(ended), "timeout");
  // And the host drops the silent joiner.
  for (int i = 0; i < 60 && host.net->peer_ids().size() > 1; ++i) {
    w.hub->advance(50);
    host.net->debug_step();
  }
  EXPECT_EQ(host.net->peer_ids().size(), 1u);
}

// The host's scene replaces the joiner's under the same name, in the middle of
// a frame: the old scene's scripts still get their last calls with their object.
TEST(NetSession, ScriptsOfTheSceneAJoinerLeavesGetTheirLastCalls) {
  net_test_world w;
  auto& host = w.add("host");
  make_arena(w, {make_net_object("Box", 1, 2)});
  session_host sh{std::make_unique<bdg::wish::null_renderer>()};
  sh.start();
  context* gs = sh.ctx;
  ASSERT_NE(gs, nullptr);
  fs::copy_file(host.res / "arena.scene", gs->resource_dir / "arena.scene", fs::copy_options::overwrite_existing);
  std::ofstream(gs->resource_dir / "leaver.py") << "import genie\n"
                                                   "class Leaver(genie.Behaviour):\n"
                                                   "    def on_create(self):\n"
                                                   "        genie.publish('call', what='create')\n"
                                                   "    def on_disable(self):\n"
                                                   "        genie.publish('call', what=self.object.name)\n";
  std::vector<std::string> calls;
  gs->event_manager->subscribe("call"_key, [&calls](const auto& event) {
    calls.push_back(event.params->template get_as<std::string>("what"_key, std::string{}));
  });
  net_services svc;
  svc.scenes = gs->scene_manager;
  svc.events = gs->event_manager;
  svc.clock = w.hub->clock();
  svc.project_id = "net_test";
  svc.content_hash = [dir = host.res] { return project_content_hash(dir); };
  svc.make_driver = [hub = w.hub]() -> std::unique_ptr<net_driver> {
    return std::make_unique<loopback_driver>(hub, "joiner");
  };
  gs->network_manager = network_manager::instantiate(svc);

  auto button = object::create("Button");
  auto script = dynamic::instantiate<script_component>("genie"_key, "ScriptComponent"_key);
  script->add_slot("leaver.py");
  button->set_component("ScriptComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(script)});
  auto lyr = dynamic::instantiate<layer>("genie"_key, "Layer"_key);
  lyr->add_object("Button"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(button)});
  auto menu = dynamic::instantiate<scene>("genie"_key, "Scene"_key);
  menu->add_layer("L"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(lyr)});
  gs->scene_manager->add(bison::key_t{"Arena"}, menu);
  bdg::wish::imgui_renderer renderer;
  for (int i = 0; i < 2000 && calls.empty(); ++i) { // the menu starts once its script is loaded
    update_session(renderer, *gs);
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  update_session(renderer, *gs);
  ASSERT_EQ(calls, (std::vector<std::string>{"create"}));

  host.net->host(kTestPort, net_mode::client_server, "host");
  gs->network_manager->connect("host", kTestPort);
  for (int i = 0; i < 400 && gs->network_manager->state() != net_state::connected; ++i) {
    w.step();
    update_session(renderer, *gs);
  }
  ASSERT_EQ(gs->network_manager->state(), net_state::connected);
  update_session(renderer, *gs);
  EXPECT_EQ(calls, (std::vector<std::string>{"create", "Button"}));
  gs->network_manager->disconnect("done");
  sh.stop();
}

// ── Play mode ──────────────────────────────────────────────────────────────

TEST(NetSession, StoppingPlayModeDisconnects) {
  register_engine_classes();
  session_host sh{std::make_unique<bdg::wish::null_renderer>()};
  sh.start();
  context* gs = sh.ctx;
  ASSERT_NE(gs, nullptr);
  auto hub = std::make_shared<loopback_hub>(true);
  net_services svc;
  svc.scenes = gs->scene_manager;
  svc.events = gs->event_manager;
  svc.clock = hub->clock();
  svc.make_driver = [hub]() -> std::unique_ptr<net_driver> { return std::make_unique<loopback_driver>(hub, "h"); };
  gs->network_manager = network_manager::instantiate(svc);
  auto sc = dynamic::instantiate<scene>("genie"_key, "Scene"_key);
  gs->scene_manager->add("Demo"_key, sc);
  gs->network_manager->host(kTestPort, net_mode::client_server, "h");
  ASSERT_TRUE(gs->network_manager->active());
  bdg::wish::imgui_renderer renderer;
  update_session(renderer, *gs);
  EXPECT_TRUE(gs->network_manager->active()) << "a game simulates: the session stays";
  gs->editor_manager->enter_edit_mode(*gs);
  update_session(renderer, *gs);
  EXPECT_FALSE(gs->network_manager->active());
  sh.stop();
}
