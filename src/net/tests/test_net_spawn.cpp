// MIT License © 2026 Binary Dice Games
/// @file test_net_spawn.cpp
/// @brief Runtime spawns, destroys, reparenting, component changes and
///        ownership (spec/39_networking/PLAN.md step 6).
#include "src/net/tests/net_test_harness.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/scene/text_component.hpp"
#include "src/server/prefab_manager.hpp"
#include "tests/bake_fixture.hpp"

#include "context/context.hpp"

#include <fstream>

using namespace bdg::bison;
using namespace bdg::genie;
using namespace bdg::genie::test;
namespace bison = bdg::bison;

namespace {

bool near(const std::vector<float>& v, float x, float y) {
  return v.size() >= 2 && std::abs(v[0] - x) < 1e-4f && std::abs(v[1] - y) < 1e-4f;
}

layer* layer_of(net_test_app& app) {
  layer* out = nullptr;
  app.sc()->for_each_layer_ordered([&](bison::key_t, layer& l) { out = &l; });
  return out;
}

/// Attach @p obj at the top level of layer "L", or under @p parent.
object* spawn(net_test_app& app, const std::shared_ptr<object>& obj, object* parent = nullptr) {
  const bison::key_t key{obj->get_as<std::string>("name"_key, std::string{})};
  if (parent) {
    parent->add_child(key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  } else {
    layer_of(app)->add_object(key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
  }
  layer_of(app)->mark_dirty(*obj);
  app.sc()->reindex_objects();
  return obj.get();
}

/// Detach @p obj (top level of "L" or a child) from @p app's scene.
void destroy(net_test_app& app, object* obj) {
  auto ud = std::dynamic_pointer_cast<object_parent>(obj->getUserdata());
  const bison::key_t key{obj->get_as<std::string>("name"_key, std::string{})};
  layer_of(app)->remove_subtree(*obj);
  if (ud && ud->parent)
    remove_collection_entry(*ud->parent, "children"_key, key);
  else
    remove_collection_entry(*layer_of(app), "objects"_key, key);
  app.sc()->reindex_objects();
}

object* parent_of(object* obj) {
  auto ud = obj ? std::dynamic_pointer_cast<object_parent>(obj->getUserdata()) : nullptr;
  return ud ? ud->parent : nullptr;
}

network_component* net_of(object* obj) {
  return obj ? dynamic_cast<network_component*>(obj->find_component("NetworkComponent"_key)) : nullptr;
}

} // namespace

// ── Spawns ─────────────────────────────────────────────────────────────────

TEST(NetSpawn, SubtreeSpawnArrivesWithNestedNetIdsAndValues) {
  net_test_world w;
  auto& host = w.add("host");
  auto& joiner = w.add("joiner");
  make_arena(w, {make_net_object("Box", 1, 2)});
  ASSERT_TRUE(start_session(w));

  auto ship = make_net_object("Ship", 10, 20);
  auto turret = make_net_object("Turret", 1, 0);
  auto flame = object::create("Flame"); // not networked: copied, not synced
  ship->add_child("Turret"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(turret)});
  ship->add_child("Flame"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(flame)});
  spawn(host, ship);
  w.step();
  const net_id ship_id = host.net->id_of(*ship);
  const net_id turret_id = host.net->id_of(*turret);
  EXPECT_EQ(ship_id.origin, 1u);
  EXPECT_EQ(turret_id.origin, 1u);
  EXPECT_EQ(turret_id.serial, ship_id.serial + 1); // pre-order

  ASSERT_TRUE(w.step_until([&] { return joiner.find("Turret") != nullptr; }));
  object* js = joiner.find("Ship");
  object* jt = joiner.find("Turret");
  ASSERT_NE(js, nullptr);
  EXPECT_EQ(parent_of(jt), js);
  EXPECT_EQ(parent_of(joiner.find("Flame")), js);
  EXPECT_EQ(joiner.net->id_of(*js), ship_id);
  EXPECT_EQ(joiner.net->id_of(*jt), turret_id);
  EXPECT_NE(js->id(), ship->id()) << "replicas get fresh local ids";
  EXPECT_TRUE(near(position_of(js), 10, 20));

  pose_of(turret.get())->set_position(3, 4);
  EXPECT_TRUE(w.step_until([&] { return near(position_of(jt), 3, 4); }));
}

TEST(NetSpawn, PrefabInstanceSpawnArrives) {
  net_test_world w;
  auto& host = w.add("host");
  auto& joiner = w.add("joiner");
  make_arena(w, {make_net_object("Box", 1, 2)});
  std::filesystem::create_directories(host.res / "prefabs");
  {
    std::ofstream out(host.res / "prefabs/coin.prefab", std::ios::binary);
    out << bdg::genie::test::baked_prefab(R"({"genie_prefab": 1, "root": {"class": "Object", "fields": {"name": "Coin"},
      "components": [{"class": "NetworkComponent", "fields": {"interpolate": false}}],
      "children": [{"key": "Gem", "class": "Object", "node": "#80000001", "fields": {"name": "Gem"},
        "components": [{"class": "NetworkComponent", "fields": {"interpolate": false}}]}]}})");
  }
  auto sync = std::make_shared<bdg::wish::sync_context>(
      std::in_place, std::make_unique<bdg::wish::context>(rmi::shared::generate_id()));
  auto prefabs = prefab_manager::instantiate(host.res, asset_manager::instantiate(host.res, sync), host.scenes,
      host.events);
  ASSERT_TRUE(start_session(w));
  auto coin = prefabs->instantiate_prefab("prefabs/coin.prefab", host.scenes->active(), std::nullopt, nullptr, "Gold",
      std::array<float, 3>{5, 6, 0});
  ASSERT_TRUE(w.step_until([&] { return joiner.find("Gem") != nullptr; }));
  object* jc = joiner.find("Gold");
  ASSERT_NE(jc, nullptr);
  EXPECT_TRUE(near(position_of(jc), 5, 6));
  EXPECT_EQ(parent_of(joiner.find("Gem")), jc);
  EXPECT_NE(jc->find_component("PrefabInstanceComponent"_key), nullptr);
  EXPECT_EQ(joiner.net->id_of(*joiner.find("Gem")), host.net->id_of(*host.find("Gem")));
}

TEST(NetSpawn, StateIsWithheldUntilTheSpawnIsAcknowledged) {
  net_test_world w;
  auto& host = w.add("host");
  auto& joiner = w.add("joiner");
  make_arena(w, {make_net_object("Box", 1, 2)});
  ASSERT_TRUE(start_session(w));
  loopback_impairment slow;
  slow.latency_ms = 300;
  w.hub->set_impairment(slow);
  auto ship = make_net_object("Ship", 0, 0);
  spawn(host, ship);
  for (int i = 0; i < 40; ++i) {
    pose_of(ship.get())->set_position(static_cast<float>(i), 0);
    w.step();
  }
  ASSERT_TRUE(w.step_until([&] { return near(position_of(joiner.find("Ship")), 39, 0); }));
  EXPECT_EQ(joiner.net->counters().fields_dropped, 0u) << "no state reached the joiner before the spawn";
}

TEST(NetSpawn, NonHostCannotSpawnServerAuthorityObjects) {
  net_test_world w;
  auto& host = w.add("host");
  auto& joiner = w.add("joiner");
  make_arena(w, {make_net_object("Box", 1, 2)});
  ASSERT_TRUE(start_session(w));
  spawn(joiner, make_net_object("Cheat", 0, 0));
  w.step();
  EXPECT_EQ(joiner.count("Cheat"), 0) << "removed locally";
  for (int i = 0; i < 10; ++i)
    w.step();
  EXPECT_EQ(host.count("Cheat"), 0);

  // Owner authority is fine; the owner is always the spawner.
  auto avatar = make_net_object("Avatar", 0, 0, true, 7);
  spawn(joiner, avatar);
  ASSERT_TRUE(w.step_until([&] { return host.find("Avatar") != nullptr; }));
  EXPECT_EQ(net_of(host.find("Avatar"))->owner(), 2);
  EXPECT_TRUE(joiner.net->is_authority(*avatar));
  EXPECT_FALSE(host.net->is_authority(*host.find("Avatar")));
  pose_of(avatar.get())->set_position(4, 5);
  EXPECT_TRUE(w.step_until([&] { return near(position_of(host.find("Avatar")), 4, 5); }));
}

TEST(NetSpawn, ClientServerRelaysOwnerObjectsThroughTheHost) {
  net_test_world w;
  auto& host = w.add("host");
  auto& a = w.add("a");
  auto& b = w.add("b");
  make_arena(w, {make_net_object("Box", 1, 2)});
  ASSERT_TRUE(start_session(w));
  auto avatar = make_net_object("Avatar", 0, 0, true);
  spawn(a, avatar);
  ASSERT_TRUE(w.step_until([&] { return b.find("Avatar") != nullptr; }));
  pose_of(avatar.get())->set_position(9, 8);
  EXPECT_TRUE(w.step_until([&] { return near(position_of(b.find("Avatar")), 9, 8); }));
  EXPECT_EQ(b.net->id_of(*b.find("Avatar")).origin, 2u);
  destroy(a, avatar.get());
  EXPECT_TRUE(w.step_until([&] { return b.count("Avatar") == 0 && host.count("Avatar") == 0; }));
}

// ── Destroy ────────────────────────────────────────────────────────────────

TEST(NetSpawn, HostDestroyReplicates) {
  net_test_world w;
  auto& host = w.add("host");
  auto& joiner = w.add("joiner");
  make_arena(w, {make_net_object("Box", 1, 2)});
  ASSERT_TRUE(start_session(w));
  auto crate = make_net_object("Crate", 0, 0);
  spawn(host, crate);
  ASSERT_TRUE(w.step_until([&] { return joiner.find("Crate") != nullptr; }));
  destroy(host, crate.get());
  destroy(host, host.find("Box"));
  EXPECT_TRUE(w.step_until([&] { return joiner.count("Crate") == 0 && joiner.count("Box") == 0; }));
}

TEST(NetSpawn, DestroyByANonAuthorityIsRejectedByTheHost) {
  net_test_world w;
  auto& host = w.add("host");
  make_arena(w, {make_net_object("Box", 1, 2)});
  host.net->host(kTestPort, net_mode::client_server, "host");
  // A forged peer: handshake by hand, then a destroy for the host's Box.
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
  raw.send(link, net_channel::reliable, encode(msg_hello{"net_test", project_content_hash(host.res), "raw", "", 0, 60000}));
  w.step();
  w.step();
  const uint64_t dropped = host.net->dropped_messages();
  const net_id box = host.net->id_of(*host.find("Box"));
  raw.send(link, net_channel::reliable, encode(msg_kind::destroy, msg_object_ref{box}));
  for (int i = 0; i < 5; ++i)
    w.step();
  EXPECT_EQ(host.count("Box"), 1);
  EXPECT_GT(host.net->dropped_messages(), dropped);
}

// ── Structure ──────────────────────────────────────────────────────────────

TEST(NetSpawn, ReparentAndComponentChangesReplicate) {
  net_test_world w;
  auto& host = w.add("host");
  auto& joiner = w.add("joiner");
  make_arena(w, {make_net_object("Box", 1, 2)});
  ASSERT_TRUE(start_session(w));
  auto a = make_net_object("A", 0, 0);
  auto b = make_net_object("B", 5, 5);
  spawn(host, a);
  spawn(host, b);
  ASSERT_TRUE(w.step_until([&] { return joiner.find("B") != nullptr; }));

  // Move B under A.
  layer_of(host)->remove_subtree(*b);
  remove_collection_entry(*layer_of(host), "objects"_key, "B"_key);
  a->add_child("B"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(b)});
  host.sc()->reindex_objects();
  ASSERT_TRUE(w.step_until([&] { return parent_of(joiner.find("B")) == joiner.find("A"); }));

  // Add a component, change one of its fields, remove it.
  auto text = dynamic::instantiate<text_component>("genie"_key, "TextComponent"_key);
  (*text)["text"_key] = std::string{"hello"};
  a->set_component("TextComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(text)});
  ASSERT_TRUE(w.step_until([&] { return joiner.find("A")->find_component("TextComponent"_key) != nullptr; }));
  EXPECT_EQ(joiner.find("A")->find_component("TextComponent"_key)->get_as<std::string>("text"_key, ""), "hello");
  (*text)["text"_key] = std::string{"world"};
  ASSERT_TRUE(w.step_until([&] {
    return joiner.find("A")->find_component("TextComponent"_key)->get_as<std::string>("text"_key, "") == "world";
  }));
  a->remove_component("TextComponent"_key);
  EXPECT_TRUE(w.step_until([&] { return joiner.find("A")->find_component("TextComponent"_key) == nullptr; }));
}

// ── Ownership ──────────────────────────────────────────────────────────────

TEST(NetSpawn, OwnerLeavingDestroysOrTransfersItsObjects) {
  net_test_world w;
  auto& host = w.add("host");
  auto& a = w.add("a");
  auto& b = w.add("b");
  make_arena(w, {make_net_object("Box", 1, 2)});
  ASSERT_TRUE(start_session(w));
  auto avatar = make_net_object("Avatar", 0, 0, true);
  auto flag = make_net_object("Flag", 0, 0, true);
  (*net_of(flag.get()))["on_owner_leave"_key] = bison::key_t{"TransferToHost"};
  spawn(a, avatar);
  spawn(a, flag);
  ASSERT_TRUE(w.step_until([&] { return b.find("Avatar") && b.find("Flag"); }));
  a.net->disconnect();
  ASSERT_TRUE(w.step_until([&] { return b.count("Avatar") == 0 && host.count("Avatar") == 0; }));
  object* hf = host.find("Flag");
  ASSERT_NE(hf, nullptr);
  EXPECT_TRUE(host.net->is_authority(*hf));
  pose_of(hf)->set_position(2, 2);
  EXPECT_TRUE(w.step_until([&] { return near(position_of(b.find("Flag")), 2, 2); }));
}

TEST(NetSpawn, OwnershipTransferMovesAuthority) {
  net_test_world w;
  auto& host = w.add("host");
  auto& joiner = w.add("joiner");
  make_arena(w, {make_net_object("Ball", 0, 0, true)});
  ASSERT_TRUE(start_session(w));
  object* hb = host.find("Ball");
  object* jb = joiner.find("Ball");
  EXPECT_TRUE(host.net->is_authority(*hb));
  EXPECT_FALSE(joiner.net->is_owner(*jb));

  // Through the component's bison method, as scripts call it.
  net_of(jb)->call("request_ownership"_key, dynamic{});
  ASSERT_TRUE(w.step_until([&] { return joiner.net->is_authority(*jb) && !host.net->is_authority(*hb); }));
  dynamic is_owner = net_of(jb)->call("is_owner"_key, dynamic{});
  EXPECT_TRUE(is_owner.get_as<bool>("value"_key, false));

  pose_of(jb)->set_position(6, 7); // the new owner's writes win
  ASSERT_TRUE(w.step_until([&] { return near(position_of(hb), 6, 7); }));
  pose_of(hb)->set_position(0, 0); // the host's are overwritten
  pose_of(jb)->set_position(8, 9);
  EXPECT_TRUE(w.step_until([&] { return near(position_of(hb), 8, 9); }));

  // The host takes it back with set_owner.
  host.net->set_owner(*hb, kHostPeer);
  ASSERT_TRUE(w.step_until([&] { return !joiner.net->is_authority(*jb); }));
  pose_of(hb)->set_position(1, 1);
  EXPECT_TRUE(w.step_until([&] { return near(position_of(jb), 1, 1); }));
}

TEST(NetSpawn, LateJoinerGetsRuntimeSpawnsParentFirst) {
  net_test_world w;
  auto& host = w.add("host");
  make_arena(w, {make_net_object("Box", 1, 2)});
  host.net->host(kTestPort, net_mode::client_server, "host");
  auto parent = make_net_object("Parent", 1, 1);
  spawn(host, parent);
  w.step();
  auto child = make_net_object("Child", 2, 2);
  spawn(host, child, parent.get()); // a separate, later spawn root
  w.step();
  const net_id child_id = host.net->id_of(*child);
  ASSERT_EQ(host.net->repl().find(child_id)->spawn_root, child_id) << "a spawn root of its own";

  auto& late = w.add("late");
  std::filesystem::copy_file(host.res / "arena.scene", late.res / "arena.scene");
  late.net->connect("host", kTestPort);
  ASSERT_TRUE(w.step_until([&] { return late.net->state() == net_state::connected; }));
  ASSERT_NE(late.find("Child"), nullptr);
  EXPECT_EQ(parent_of(late.find("Child")), late.find("Parent"));
  EXPECT_EQ(late.count("Child"), 1);
  EXPECT_EQ(late.net->id_of(*late.find("Child")), host.net->id_of(*child));
}

TEST(NetSpawn, LateJoinerSeesComponentChangesOfSceneFileObjects) {
  net_test_world w;
  auto& host = w.add("host");
  auto box = make_net_object("Box", 1, 2);
  auto text = dynamic::instantiate<text_component>("genie"_key, "TextComponent"_key);
  box->set_component("TextComponent"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(text)});
  make_arena(w, {box});
  host.net->host(kTestPort, net_mode::client_server, "host");
  w.step();
  // After hosting, before anyone joins: one component gone, one new.
  host.find("Box")->remove_component("TextComponent"_key);
  auto label = dynamic::instantiate<text_component>("genie"_key, "TextComponent"_key);
  (*label)["text"_key] = std::string{"late"};
  host.find("Box")->set_component("LabelText"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(label)});
  w.step();

  auto& late = w.add("late");
  std::filesystem::copy_file(host.res / "arena.scene", late.res / "arena.scene");
  late.net->connect("host", kTestPort);
  ASSERT_TRUE(w.step_until([&] { return late.net->state() == net_state::connected; }));
  ASSERT_TRUE(w.step_until([&] { return late.find("Box")->find_component("LabelText"_key) != nullptr; }));
  EXPECT_EQ(late.find("Box")->find_component("TextComponent"_key), nullptr) << "removed before the join";
  EXPECT_EQ(late.find("Box")->find_component("LabelText"_key)->get_as<std::string>("text"_key, ""), "late");
}
