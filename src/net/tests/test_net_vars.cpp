// MIT License © 2026 Binary Dice Games
/// @file test_net_vars.cpp
/// @brief NetVars and remote calls over loopback
///        (spec/39_networking/PLAN.md step 10).
#include "src/net/tests/net_script_harness.hpp"

using namespace bdg::bison;
using namespace bdg::genie;
using namespace bdg::genie::test;
namespace bison = bdg::bison;

namespace {

const std::map<std::string, std::string> kScripts = {
    // A host-authority and an owner-authority NetVar on one object.
    {"vitals.py",
     "import genie\n"
     "class Vitals(genie.ServerBehaviour):\n"
     "    health: int = genie.NetVar(100)\n"},
    {"keys.py",
     "import genie\n"
     "class Keys(genie.OwnerBehaviour):\n"
     "    has_key: bool = genie.NetVar(False)\n"},
    {"record.py",
     "import genie\n"
     "class Record(genie.ServerBehaviour):\n"
     "    text: str = genie.NetVar('')\n"},
    // Runs everywhere: tries both writes once when asked.
    {"probe.py",
     "import genie\n"
     "class Probe(genie.Behaviour):\n"
     "    def run(self):\n"
     "        for name, value in (('health', 50), ('has_key', True)):\n"
     "            try:\n"
     "                setattr(self.object.net, name, value)\n"
     "                genie.publish('write', what=name + ':ok')\n"
     "            except PermissionError:\n"
     "                genie.publish('write', what=name + ':denied')\n"
     "    def on_net_changed(self, name, old, new):\n"
     "        genie.publish('changed', what=name + ':' + str(old) + '>' + str(new))\n"},
    // The key-and-door example of DESIGN 12.4.
    {"door.py",
     "import genie\n"
     "class Door(genie.ServerBehaviour):\n"
     "    is_open: bool = genie.NetVar(False)\n"
     "    opener: object = genie.NetVar()\n"
     "    @genie.rpc\n"
     "    def try_open(self, key_id=0, who=None):\n"
     "        genie.publish('try', what=str(genie.multiplayer.sender))\n"
     "        if key_id == 42:\n"
     "            self.net.is_open = True\n"
     "            self.net.opener = who\n"
     "    def not_rpc(self):\n"
     "        genie.publish('leak', what='leak')\n"
     "    def on_tick(self, dt):\n"
     "        if self.net.is_open and not getattr(self, 'flashed', False):\n"
     "            self.flashed = True\n"
     "            genie.multiplayer.broadcast(self.object, 'flash', 3)\n"},
    {"fx.py",
     "import genie\n"
     "class Fx(genie.Behaviour):\n"
     "    @genie.rpc\n"
     "    def flash(self, n=0):\n"
     "        genie.publish('flash', what=str(n) + '@' + str(genie.multiplayer.sender))\n"
     "    def on_net_changed(self, name, old, new):\n"
     "        if name == 'opener' and new is not None:\n"
     "            genie.publish('opener', what=new.name)\n"},
    {"player.py",
     "import genie\n"
     "class Player(genie.OwnerBehaviour):\n"
     "    def on_tick(self, dt):\n"
     "        if getattr(self, 'done', False):\n"
     "            return\n"
     "        self.done = True\n"
     "        door = genie.scene.find('Door')\n"
     "        try:\n"
     "            genie.send(door, 'try_open', key_id=[1, 2, 3, 4])\n"
     "        except TypeError:\n"
     "            genie.publish('bad', what='list')\n"
     "        try:\n"
     "            genie.multiplayer.broadcast(door, 'flash', 9)\n"
     "        except PermissionError:\n"
     "            genie.publish('bad', what='broadcast')\n"
     "        genie.send(door, 'not_rpc')\n"
     "        genie.send(door, 'try_open', key_id=42, who=self.object)\n"},
};

struct session3 {
  net_test_world w;
  net_test_app* host;
  net_test_app* owner;
  net_test_app* third;
  std::vector<std::unique_ptr<app_scripts>> scripts;

  explicit session3(const std::vector<std::shared_ptr<object>>& objects) {
    host = &w.add("host");
    owner = &w.add("owner");
    third = &w.add("third");
    write_scripts(w, kScripts);
    make_arena(w, objects);
  }

  bool start() {
    if (!start_session(w))
      return false;
    host->net->set_owner(*host->find("Player"), owner->net->local_peer());
    if (!w.step_until([&] { return owner->net->is_owner(*owner->find("Player")); }))
      return false;
    for (auto* app : {host, owner, third})
      scripts.push_back(std::make_unique<app_scripts>(*app));
    return true;
  }

  void frames(int n) {
    for (int i = 0; i < n; ++i)
      frame(w, scripts);
  }

};

int32_t int_of(const bison::field* f) {
  return f && f->is<int32_t>() ? f->as<int32_t>() : -1;
}

bool bool_of(const bison::field* f) {
  return f && f->is<bool>() && f->as<bool>();
}

} // namespace

// ── Per-variable authority ─────────────────────────────────────────────────

TEST(NetVars, EachVariableIsWritableOnlyByItsAuthority) {
  session3 s({scripted(make_net_object("Player", 0, 0, true), {"vitals.py", "keys.py", "probe.py"})});
  ASSERT_TRUE(s.start());
  s.frames(2);
  auto host_w = s.host->record("write");
  auto owner_w = s.owner->record("write");
  auto third_w = s.third->record("write");
  for (size_t i = 0; i < s.scripts.size(); ++i) {
    net_test_app* app = i == 0 ? s.host : i == 1 ? s.owner : s.third;
    s.scripts[i]->scripts->runtime()->queue_message(app->find("Player")->id().id, "run", dynamic_ptr{nullptr});
  }
  s.frames(1);
  EXPECT_EQ(strings_of(host_w, "what"_key), (std::vector<std::string>{"health:ok", "has_key:denied"}));
  EXPECT_EQ(strings_of(owner_w, "what"_key), (std::vector<std::string>{"health:denied", "has_key:ok"}));
  EXPECT_EQ(strings_of(third_w, "what"_key), (std::vector<std::string>{"health:denied", "has_key:denied"}));

  ASSERT_TRUE(s.w.step_until([&] {
    s.frames(1);
    for (auto* app : {s.host, s.owner, s.third})
      if (int_of(netvar(app->find("Player"), "health")) != 50 || !bool_of(netvar(app->find("Player"), "has_key")))
        return false;
    return true;
  }));
  EXPECT_EQ(s.host->net->dropped_messages(), 0u);
}

// A value over one datagram travels on the reliable channel, once per change.
TEST(NetVars, AValueLargerThanADatagramArrives) {
  session3 s({scripted(make_net_object("Player", 0, 0, true), {"record.py"})});
  ASSERT_TRUE(s.start());
  loopback_impairment lossy;
  lossy.loss = 0.2;
  s.w.hub->set_impairment(lossy);
  s.frames(2);
  auto set = [&](const std::string& text) {
    const_cast<bison::field&>(*netvar(s.host->find("Player"), "text")) = text;
  };
  auto arrived = [&](const std::string& text) {
    return s.w.step_until([&] {
      s.frames(1);
      for (auto* app : {s.owner, s.third}) {
        const auto* f = netvar(app->find("Player"), "text");
        if (!f || !f->is<std::string>() || f->as<std::string>() != text)
          return false;
      }
      return true;
    });
  };
  set(std::string(5000, 'a'));
  EXPECT_TRUE(arrived(std::string(5000, 'a')));
  // Changing faster than the acknowledgements return: the last one arrives.
  for (char c : {'b', 'c', 'd'}) {
    set(std::string(3000, c));
    s.frames(1);
  }
  EXPECT_TRUE(arrived(std::string(3000, 'd')));
  s.w.hub->set_impairment({});
  s.frames(60);
  auto bytes_out = [&] {
    uint64_t n = 0;
    for (const auto& st : s.host->net->stats())
      n += st.bytes_out;
    return n;
  };
  const auto before = bytes_out();
  s.frames(60);
  EXPECT_LT(bytes_out() - before, 6000u) << "an acknowledged value is not sent again";
}

TEST(NetVars, AJoinerGetsCurrentValuesAndChangesFireOnce) {
  net_test_world w;
  auto& host = w.add("host");
  auto& joiner = w.add("joiner");
  write_scripts(w, kScripts);
  make_arena(w, {scripted(make_net_object("Player", 0, 0), {"vitals.py", "probe.py"})});
  std::vector<std::unique_ptr<app_scripts>> scripts;
  scripts.push_back(std::make_unique<app_scripts>(host));
  host.net->host(kTestPort, net_mode::client_server, "host");
  frame(w, scripts);
  // The host changes the value before anyone joins.
  auto* map_value = [&] { return netvar(host.find("Player"), "health"); }();
  ASSERT_NE(map_value, nullptr);
  const_cast<bison::field&>(*map_value) = int32_t{7};
  frame(w, scripts);

  scripts.push_back(std::make_unique<app_scripts>(joiner));
  joiner.net->connect("host", kTestPort);
  ASSERT_TRUE(w.step_until([&] {
    frame(w, scripts);
    return joiner.net->state() == net_state::connected;
  }));
  for (int i = 0; i < 5; ++i)
    frame(w, scripts);
  EXPECT_EQ(int_of(netvar(joiner.find("Player"), "health")), 7) << "current value, not the default";

  auto changed = joiner.record("changed");
  for (int v : {8, 9, 10}) {
    const_cast<bison::field&>(*netvar(host.find("Player"), "health")) = int32_t{v};
    for (int i = 0; i < 4; ++i)
      frame(w, scripts);
  }
  EXPECT_EQ(strings_of(changed, "what"_key),
      (std::vector<std::string>{"health:7>8", "health:8>9", "health:9>10"}));
}

TEST(NetVars, ScriptStateIncludesTheNetMap) {
  net_test_world w;
  auto& app = w.add("solo");
  write_scripts(w, kScripts);
  make_arena(w, {scripted(make_net_object("Player", 0, 0), {"vitals.py"})});
  app_scripts scripts(app);
  scripts.scripts->debug_step(kDt);
  auto state = scripts.scripts->runtime()->script_state(app.find("Player")->id().id, 0);
  ASSERT_TRUE(state);
  auto* net = state->findField<dynamic_ptr>("net"_key);
  ASSERT_TRUE(net && *net);
  EXPECT_EQ((*net)->get_as<int32_t>(bison::key_t{"health"}, 0), 100);
}

TEST(NetVars, TwoSlotsDeclaringOneNameIsAnError) {
  net_test_world w;
  auto& app = w.add("solo");
  write_scripts(w, {{"a.py", "import genie\nclass A(genie.Behaviour):\n    hp: int = genie.NetVar(1)\n"},
                       {"b.py", "import genie\nclass B(genie.Behaviour):\n    hp: int = genie.NetVar(2)\n"}});
  make_arena(w, {scripted(make_net_object("Player", 0, 0), {"a.py", "b.py"})});
  app_scripts scripts(app);
  scripts.scripts->debug_step(kDt);
  auto status = scripts.scripts->runtime()->status();
  ASSERT_EQ(status.size(), 2u);
  EXPECT_EQ(status[0].state == "ok" ? status[1].state : status[0].state, "compile_error");
  EXPECT_EQ(int_of(netvar(app.find("Player"), "hp")), 1);
}

// ── Remote calls ───────────────────────────────────────────────────────────

TEST(NetRpc, KeyAndDoorOpensEverywhere) {
  session3 s({scripted(make_net_object("Player", 0, 0, true), {"player.py"}),
      scripted(make_net_object("Door", 5, 0), {"door.py", "fx.py"})});
  ASSERT_TRUE(s.start());
  auto host_try = s.host->record("try");
  auto host_leak = s.host->record("leak");
  auto owner_bad = s.owner->record("bad");
  std::vector<std::shared_ptr<std::vector<dynamic_ptr>>> flashes;
  std::vector<std::shared_ptr<std::vector<dynamic_ptr>>> openers;
  for (auto* app : {s.host, s.owner, s.third})
    flashes.push_back(app->record("flash"));
  // on_net_changed fires for remote changes: not on the host, which wrote.
  for (auto* app : {s.owner, s.third})
    openers.push_back(app->record("opener"));
  ASSERT_TRUE(s.w.step_until([&] {
    s.frames(1);
    for (auto* app : {s.host, s.owner, s.third})
      if (!bool_of(netvar(app->find("Door"), "is_open")))
        return false;
    for (const auto& f : flashes)
      if (f->empty())
        return false;
    for (const auto& o : openers)
      if (o->empty())
        return false;
    return true;
  }));

  // Invalid arguments and a non-authority broadcast raise before sending.
  EXPECT_EQ(strings_of(owner_bad, "what"_key), (std::vector<std::string>{"list", "broadcast"}));
  // Only the valid call arrived, from the owner; the non-@rpc method never ran.
  EXPECT_EQ(strings_of(host_try, "what"_key),
      (std::vector<std::string>{std::to_string(s.owner->net->local_peer())}));
  EXPECT_TRUE(host_leak->empty());
  // The host's broadcast ran on every app, with the host as sender.
  for (const auto& f : flashes)
    EXPECT_EQ(strings_of(f, "what"_key), (std::vector<std::string>{"3@1"}));
  // The object reference crossed the wire both ways (argument and NetVar).
  for (const auto& o : openers)
    EXPECT_EQ(strings_of(o, "what"_key), (std::vector<std::string>{"Player"}));
  EXPECT_EQ(s.host->net->dropped_messages(), 0u);
}

TEST(NetRpc, AForgedSenderIsDroppedAndCounted) {
  net_test_world w;
  auto& host = w.add("host");
  make_arena(w, {make_net_object("Door", 0, 0)});
  host.net->host(kTestPort, net_mode::client_server, "host");
  int calls = 0;
  host.net->set_rpc_handler([&](object&, const std::string&, dynamic_ptr, uint8_t) { ++calls; });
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

  msg_rpc m;
  m.target = host.net->id_of(*host.find("Door"));
  m.dest = 1;
  m.sender = 9; // not the raw peer
  m.name = "try_open";
  m.args = dynamic_ptr{bison::key_t{0U}, {}};
  const uint64_t before = host.net->dropped_messages();
  raw.send(link, net_channel::reliable, encode(m));
  w.step();
  w.step();
  EXPECT_EQ(calls, 0);
  EXPECT_GT(host.net->dropped_messages(), before);
}
