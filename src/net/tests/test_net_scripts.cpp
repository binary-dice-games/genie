// MIT License © 2026 Binary Dice Games
/// @file test_net_scripts.cpp
/// @brief Script roles and `genie.multiplayer` over loopback
///        (spec/39_networking/PLAN.md step 9).
#include "src/net/tests/net_script_harness.hpp"

#include "src/net/prediction.hpp"

#include <chrono>
#include <map>
#include <thread>

using namespace bdg::bison;
using namespace bdg::genie;
using namespace bdg::genie::test;
namespace bison = bdg::bison;

namespace {

/// Scripts used by every test, written into every app's sandbox.
const std::map<std::string, std::string> kScripts = {
    {"any.py",
     "import genie\n"
     "class Any(genie.Behaviour):\n"
     "    def on_create(self):\n"
     "        genie.publish('made', what='any')\n"},
    {"rules.py",
     "import genie\n"
     "class Rules(genie.ServerBehaviour):\n"
     "    def on_create(self):\n"
     "        genie.publish('made', what='rules')\n"},
    {"ctl.py",
     "import genie\n"
     "class Ctl(genie.OwnerBehaviour):\n"
     "    def on_create(self):\n"
     "        genie.publish('made', what='ctl')\n"
     "    def on_destroy(self):\n"
     "        genie.publish('gone', what='ctl')\n"},
    {"spawner.py",
     "import genie\n"
     "class Spawner(genie.Behaviour):\n"
     "    target: int = 0\n"
     "    def on_tick(self, dt):\n"
     "        if self.target == 0 or getattr(self, 'done', False):\n"
     "            return\n"
     "        self.done = True\n"
     "        mp = genie.multiplayer\n"
     "        genie.publish('info', host=mp.is_host, peer=mp.local_peer,\n"
     "                      peers=len(mp.peers()), active=mp.active)\n"
     "        try:\n"
     "            genie.scene.spawn('Pawn', components={'NetworkComponent':\n"
     "                {'authority': 'Owner'}}, owner=self.target)\n"
     "            genie.publish('spawn', result='ok')\n"
     "        except PermissionError:\n"
     "            genie.publish('spawn', result='denied')\n"},
    {"lobby.py",
     "import genie\n"
     "class Lobby(genie.ServerBehaviour):\n"
     "    def on_create(self):\n"
     "        self.subscribe('peer_joined', self.on_join)\n"
     "    def on_join(self, event):\n"
     "        genie.scene.spawn('Avatar', components={'NetworkComponent':\n"
     "            {'authority': 'Owner'}}, owner=event['params']['peer'])\n"},
};

void write_scripts(net_test_world& w) {
  write_scripts(w, kScripts);
}

std::vector<std::string> whats(const std::shared_ptr<std::vector<dynamic_ptr>>& events) {
  std::vector<std::string> out;
  for (const auto& e : *events)
    out.push_back(e->get_as<std::string>("what"_key, std::string{}));
  return out;
}

const std::vector<std::string> kAll = {"any.py", "ctl.py", "rules.py"};

} // namespace

// ── Roles ──────────────────────────────────────────────────────────────────

TEST(NetScripts, HostOwnerAndThirdPeerRunTheirRoles) {
  net_test_world w;
  auto& host = w.add("host");
  auto& owner = w.add("owner");
  auto& third = w.add("third");
  write_scripts(w);
  make_arena(w, {scripted(make_net_object("Player", 0, 0, true), kAll)});
  ASSERT_TRUE(start_session(w));
  host.net->set_owner(*host.find("Player"), owner.net->local_peer());
  ASSERT_TRUE(w.step_until([&] { return owner.net->is_owner(*owner.find("Player")); }));

  std::vector<std::unique_ptr<app_scripts>> scripts;
  for (auto* app : {&host, &owner, &third})
    scripts.push_back(std::make_unique<app_scripts>(*app));
  for (int i = 0; i < 3; ++i)
    frame(w, scripts);

  EXPECT_EQ(scripts[0]->classes(), (std::vector<std::string>{"any.py", "rules.py"}));
  EXPECT_EQ(scripts[1]->classes(), (std::vector<std::string>{"any.py", "ctl.py"}));
  EXPECT_EQ(scripts[2]->classes(), (std::vector<std::string>{"any.py"}));
}

TEST(NetScripts, OwnershipTransferMovesOwnerBehaviours) {
  net_test_world w;
  auto& host = w.add("host");
  auto& a = w.add("a");
  auto& b = w.add("b");
  write_scripts(w);
  make_arena(w, {scripted(make_net_object("Player", 0, 0, true), {"ctl.py"})});
  ASSERT_TRUE(start_session(w));
  host.net->set_owner(*host.find("Player"), a.net->local_peer());
  ASSERT_TRUE(w.step_until([&] { return a.net->is_owner(*a.find("Player")); }));

  std::vector<std::unique_ptr<app_scripts>> scripts;
  for (auto* app : {&host, &a, &b})
    scripts.push_back(std::make_unique<app_scripts>(*app));
  auto a_made = a.record("made");
  auto a_gone = a.record("gone");
  auto b_made = b.record("made");
  for (int i = 0; i < 3; ++i)
    frame(w, scripts);
  EXPECT_EQ(whats(a_made), (std::vector<std::string>{"ctl"}));
  EXPECT_TRUE(b_made->empty());

  host.net->set_owner(*host.find("Player"), b.net->local_peer());
  ASSERT_TRUE(w.step_until([&] {
    frame(w, scripts);
    return !b_made->empty();
  }));
  frame(w, scripts);
  EXPECT_EQ(whats(a_gone), (std::vector<std::string>{"ctl"})) << "on_destroy ran on the old owner";
  EXPECT_EQ(whats(b_made), (std::vector<std::string>{"ctl"}));
  EXPECT_TRUE(scripts[1]->classes().empty());
  EXPECT_EQ(scripts[2]->classes(), (std::vector<std::string>{"ctl.py"}));
  EXPECT_TRUE(scripts[0]->classes().empty());
}

TEST(NetScripts, OfflineEveryRoleRuns) {
  net_test_world w;
  auto& app = w.add("solo");
  write_scripts(w);
  make_arena(w, {scripted(make_net_object("Player", 0, 0, true, 5), kAll)});
  app_scripts scripts(app);
  scripts.scripts->debug_step(kDt);
  EXPECT_EQ(scripts.classes(), kAll);
}

TEST(NetScripts, NonNetworkedObjectRunsOwnerBehaviourEverywhere) {
  net_test_world w;
  auto& host = w.add("host");
  auto& joiner = w.add("joiner");
  write_scripts(w);
  auto plain = object::create("Plain");
  make_arena(w, {scripted(plain, kAll)});
  ASSERT_TRUE(start_session(w));
  std::vector<std::unique_ptr<app_scripts>> scripts;
  scripts.push_back(std::make_unique<app_scripts>(host));
  scripts.push_back(std::make_unique<app_scripts>(joiner));
  frame(w, scripts);
  EXPECT_EQ(scripts[0]->classes(), kAll);
  EXPECT_EQ(scripts[1]->classes(), (std::vector<std::string>{"any.py", "ctl.py"}));
}

// ── Prediction ─────────────────────────────────────────────────────────────

namespace {

/// The least a simulation can be: it only marks its objects predictable.
struct still_simulation : predicted_simulation {
  bison::key_t component_class() const override { return "PoseComponent"_key; }
  void sample_input(object&, std::vector<std::byte>&) override {}
  void clear_presses(std::vector<std::byte>&) const override {}
  void step(object&, std::span<const std::byte>, const sim_step&) override {}
  void save(const object&, std::vector<std::byte>&) const override {}
  void load(object&, std::span<const std::byte>) override {}
  float error(std::span<const std::byte>, std::span<const std::byte>) const override { return 0.0f; }
  bool owns_field(bison::key_t, bison::key_t) const override { return false; }
};

} // namespace

TEST(NetScripts, PredictedIsTrueOnlyOnTheOwner) {
  net_test_world w;
  auto& host = w.add("host");
  auto& owner = w.add("owner");
  auto& third = w.add("third");
  for (auto* app : {&host, &owner, &third})
    app->net->register_simulation(std::make_shared<still_simulation>());
  write_scripts(w, {{"ask.py",
                       "import genie\n"
                       "class Ask(genie.Behaviour):\n"
                       "    def on_tick(self, dt):\n"
                       "        genie.publish('asked', value=genie.multiplayer.predicted(self.object))\n"}});
  auto player = make_net_object("Player", 0, 0);
  (*player->find_component("NetworkComponent"_key))["authority"_key] = "Predicted"_key;
  make_arena(w, {scripted(player, {"ask.py"})});
  ASSERT_TRUE(start_session(w));
  host.net->set_owner(*host.find("Player"), owner.net->local_peer());
  ASSERT_TRUE(w.step_until([&] { return owner.net->predicts(*owner.find("Player")); }));

  std::vector<std::unique_ptr<app_scripts>> scripts;
  std::vector<std::shared_ptr<std::vector<dynamic_ptr>>> asked;
  for (auto* app : {&host, &owner, &third}) {
    asked.push_back(app->record("asked"));
    scripts.push_back(std::make_unique<app_scripts>(*app));
  }
  for (int i = 0; i < 3; ++i)
    frame(w, scripts);

  for (size_t i = 0; i < 3; ++i) {
    ASSERT_FALSE(asked[i]->empty()) << i;
    EXPECT_EQ(asked[i]->back()->get_as<bool>("value"_key, i != 1), i == 1) << i;
  }
}

// ── genie.multiplayer and owner= ───────────────────────────────────────────

TEST(NetScripts, HostAssignsOwnerOnSpawnAndPeersCannot) {
  net_test_world w;
  auto& host = w.add("host");
  auto& joiner = w.add("joiner");
  write_scripts(w);
  make_arena(w, {});
  ASSERT_TRUE(start_session(w));
  const auto joiner_peer = static_cast<int32_t>(joiner.net->local_peer());

  // Both apps run a Spawner targeting the joiner (a local, non-networked
  // object on each app, so each runs its own copy).
  for (auto* app : {&host, &joiner}) {
    auto spawner = scripted(object::create("Spawner"), {"spawner.py"});
    auto* sc = dynamic_cast<script_component*>(spawner->find_component("ScriptComponent"_key));
    dynamic_ptr params{bison::key_t{0U}, {}};
    (*params)["target"_key] = joiner_peer;
    (*sc->slot(0))["params"_key] = params;
    app->sc()->for_each_layer_ordered([&](bison::key_t, layer& lyr) {
      lyr.add_object("Spawner"_key, dynamic_ptr{std::static_pointer_cast<dynamic>(spawner)});
    });
  }
  std::vector<std::unique_ptr<app_scripts>> scripts;
  scripts.push_back(std::make_unique<app_scripts>(host));
  scripts.push_back(std::make_unique<app_scripts>(joiner));
  auto host_spawn = host.record("spawn");
  auto joiner_spawn = joiner.record("spawn");
  auto host_info = host.record("info");
  auto joiner_info = joiner.record("info");
  for (auto& sc : scripts)
    sc->scripts->debug_step(kDt);

  ASSERT_EQ(host_spawn->size(), 1u);
  EXPECT_EQ(host_spawn->front()->get_as<std::string>("result"_key, std::string{}), "ok");
  ASSERT_EQ(joiner_spawn->size(), 1u);
  EXPECT_EQ(joiner_spawn->front()->get_as<std::string>("result"_key, std::string{}), "denied");
  EXPECT_EQ(host.count("Pawn"), 1);
  EXPECT_EQ(joiner.count("Pawn"), 0) << "the denied spawn created nothing";

  ASSERT_EQ(host_info->size(), 1u);
  EXPECT_TRUE(host_info->front()->get_as<bool>("host"_key, false));
  EXPECT_TRUE(host_info->front()->get_as<bool>("active"_key, false));
  EXPECT_EQ(host_info->front()->get_as<int32_t>("peer"_key, 0), 1);
  EXPECT_EQ(host_info->front()->get_as<int32_t>("peers"_key, 0), 2);
  ASSERT_EQ(joiner_info->size(), 1u);
  EXPECT_FALSE(joiner_info->front()->get_as<bool>("host"_key, true));
  EXPECT_EQ(joiner_info->front()->get_as<int32_t>("peer"_key, 0), joiner_peer);

  // The spawn reaches the joiner, which owns it.
  ASSERT_TRUE(w.step_until([&] { return joiner.find("Pawn") != nullptr; }));
  EXPECT_TRUE(joiner.net->is_owner(*joiner.find("Pawn")));
  EXPECT_TRUE(joiner.net->is_authority(*joiner.find("Pawn")));
  EXPECT_FALSE(host.net->is_authority(*host.find("Pawn")));
}

TEST(NetScripts, HostingMayTakeLongerThanAScriptsTimeLimit) {
  // Opening the port and reading the scene's file is the engine's time.
  net_test_world w;
  auto& host = w.add("host", [hub = w.hub]() -> std::unique_ptr<net_driver> {
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    return std::make_unique<loopback_driver>(hub, "host");
  });
  write_scripts(w, {{"opens.py",
      "import genie\n"
      "class Opens(genie.Behaviour):\n"
      "  def on_start(self):\n"
      "    genie.multiplayer.host(7777)\n"}});
  make_arena(w, {scripted(object::create("Menu"), {"opens.py"})});
  std::vector<std::unique_ptr<app_scripts>> scripts;
  scripts.push_back(std::make_unique<app_scripts>(host, /*callback_ms=*/250));
  frame(w, scripts);
  EXPECT_TRUE(host.net->active());
  EXPECT_EQ(scripts[0]->classes(), std::vector<std::string>{"opens.py"}) << "the script goes on";
}

TEST(NetScripts, ServerBehaviourSpawnsAnAvatarForEachJoiner) {
  net_test_world w;
  auto& host = w.add("host");
  auto& joiner = w.add("joiner");
  write_scripts(w);
  make_arena(w, {scripted(object::create("Rules"), {"lobby.py"})});
  std::vector<std::unique_ptr<app_scripts>> scripts;
  scripts.push_back(std::make_unique<app_scripts>(host));
  scripts.push_back(std::make_unique<app_scripts>(joiner));
  frame(w, scripts); // Lobby subscribes on the (offline) host
  host.net->host(kTestPort, net_mode::client_server, "host");
  joiner.net->connect("host", kTestPort);
  // No manual dispatch: the manager delivers peer_joined itself.
  ASSERT_TRUE(w.step_until([&] {
    frame(w, scripts);
    return joiner.find("Avatar") != nullptr;
  }));
  EXPECT_EQ(host.count("Avatar"), 1);
  EXPECT_TRUE(joiner.net->is_owner(*joiner.find("Avatar")));
}
