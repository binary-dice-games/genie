// MIT License © 2026 Binary Dice Games
/// @file test_net_p2p.cpp
/// @brief Peer-to-peer routing over loopback: direct owner links, host
///        relay fallback (spec/39_networking/PLAN.md step 11).
#include "src/net/tests/net_test_harness.hpp"

using namespace bdg::bison;
using namespace bdg::genie;
using namespace bdg::genie::test;
namespace bison = bdg::bison;

namespace {

/// Host "host", owner "a" (owns Player), observer "c".
struct mesh {
  net_test_world w;
  net_test_app* host;
  net_test_app* a;
  net_test_app* c;

  explicit mesh(bool block_a_c) {
    host = &w.add("host");
    a = &w.add("a");
    c = &w.add("c");
    if (block_a_c)
      w.hub->block("a", "c");
    make_arena(w, {make_net_object("Player", 0, 0, true), make_net_object("Box", 1, 1)});
  }

  bool start(net_mode mode) {
    if (!start_session(w, mode))
      return false;
    host->net->set_owner(*host->find("Player"), a->net->local_peer());
    return w.step_until([&] { return a->net->is_owner(*a->find("Player")); });
  }

  /// A fixed sequence of writes by the owner and the host.
  /// @return Whether the host sent Player values to c meanwhile.
  bool run_moves() {
    bool relayed = false;
    for (int i = 1; i <= 20; ++i) {
      pose_of(a->find("Player"))->set_position(static_cast<float>(i), static_cast<float>(2 * i));
      if (i % 5 == 0)
        pose_of(host->find("Box"))->set_position(static_cast<float>(-i), 0);
      w.step();
      relayed = relayed || host_sending_player_to_c();
    }
    return relayed;
  }

  bool converged() {
    for (auto* app : {host, a, c})
      if (position_of(app->find("Player")) != std::vector<float>{20, 40, 0} ||
          position_of(app->find("Box")) != std::vector<float>{-20, 0, 0})
        return false;
    return true;
  }

  bool direct(net_test_app& from, net_test_app& to) {
    for (const auto& st : from.net->stats())
      if (st.peer == to.net->local_peer())
        return st.direct;
    return false;
  }

  /// Whether a state packet from the host to c in flight carries Player.
  bool host_sending_player_to_c() {
    peer_replication* rp = host->net->repl().find_peer(c->net->local_peer());
    if (!rp)
      return false;
    const net_id player = host->net->id_of(*host->find("Player"));
    for (const auto& [seq, fields] : rp->in_flight)
      for (const auto& f : fields)
        if (f.id == player)
          return true;
    return false;
  }
};

std::vector<std::vector<float>> end_state(mesh& m) {
  std::vector<std::vector<float>> out;
  for (auto* app : {m.host, m.a, m.c})
    for (const char* name : {"Player", "Box"})
      out.push_back(position_of(app->find(name)));
  return out;
}

} // namespace

TEST(NetP2P, OwnerStateReachesPeersDirectly) {
  mesh m(false);
  ASSERT_TRUE(m.start(net_mode::p2p));
  ASSERT_TRUE(m.w.step_until([&] { return m.direct(*m.c, *m.a) && m.direct(*m.a, *m.c); }));
  EXPECT_FALSE(m.run_moves()) << "the owner sends to c itself";
  ASSERT_TRUE(m.w.step_until([&] { return m.converged(); }));
  EXPECT_EQ(m.host->net->dropped_messages(), 0u);
  EXPECT_EQ(m.c->net->dropped_messages(), 0u);
}

TEST(NetP2P, ABlockedPairFallsBackToTheHostRelay) {
  mesh m(true);
  ASSERT_TRUE(m.start(net_mode::p2p));
  // Long enough for the direct attempt to time out.
  for (int i = 0; i < 150; ++i)
    m.w.step();
  EXPECT_FALSE(m.direct(*m.c, *m.a));
  EXPECT_TRUE(m.run_moves()) << "the host relays the owner's values";
  ASSERT_TRUE(m.w.step_until([&] { return m.converged(); }));
}

TEST(NetP2P, ClientServerAndP2PEndTheSame) {
  mesh cs(false);
  ASSERT_TRUE(cs.start(net_mode::client_server));
  cs.run_moves();
  ASSERT_TRUE(cs.w.step_until([&] { return cs.converged(); }));
  EXPECT_FALSE(cs.direct(*cs.c, *cs.a)) << "client-server opens no peer links";

  mesh p2p(false);
  ASSERT_TRUE(p2p.start(net_mode::p2p));
  p2p.run_moves();
  ASSERT_TRUE(p2p.w.step_until([&] { return p2p.converged(); }));
  EXPECT_EQ(end_state(cs), end_state(p2p));
}
