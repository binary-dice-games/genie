// MIT License © 2026 Binary Dice Games
/// @file test_udp_driver.cpp
/// @brief The ENet UDP driver on localhost, alone and under a session
///        (spec/39_networking/PLAN.md step 11).
#include "src/net/tests/net_test_harness.hpp"
#include "src/net/udp_driver.hpp"

#include <algorithm>
#include <chrono>
#include <functional>
#include <random>
#include <thread>

using namespace bdg::bison;
using namespace bdg::genie;
using namespace bdg::genie::test;
namespace bison = bdg::bison;

namespace {

/// Poll until @p done or about 5 s.
bool wait_for(const std::function<void()>& step, const std::function<bool()>& done) {
  for (int i = 0; i < 1000 && !done(); ++i) {
    step();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return done();
}

std::vector<std::byte> bytes(const std::string& s) {
  const auto* p = reinterpret_cast<const std::byte*>(s.data());
  return {p, p + s.size()};
}

} // namespace

TEST(UdpDriver, ConnectsSendsBothChannelsAndCloses) {
  udp_driver server;
  ASSERT_TRUE(server.listen(net_endpoint{"127.0.0.1", 0}));
  const uint16_t port = server.local_port();
  ASSERT_NE(port, 0);
  udp_driver client;
  const net_link_id link = client.connect(net_endpoint{"127.0.0.1", port});
  ASSERT_NE(link, 0u);

  std::vector<net_driver_event> sev, cev;
  net_link_id server_link = 0;
  bool client_up = false;
  auto pump = [&] {
    server.poll(sev);
    client.poll(cev);
    for (const auto& e : sev)
      if (e.type == net_driver_event::kind::connected)
        server_link = e.link;
    for (const auto& e : cev)
      if (e.type == net_driver_event::kind::connected)
        client_up = true;
  };
  ASSERT_TRUE(wait_for(pump, [&] { return server_link != 0 && client_up; }));

  sev.clear();
  ASSERT_TRUE(client.send(link, net_channel::reliable, bytes("hello")));
  ASSERT_TRUE(client.send(link, net_channel::unreliable, bytes("state")));
  EXPECT_FALSE(client.send(link, net_channel::unreliable, std::vector<std::byte>(2000)))
      << "unreliable payloads are never fragmented";
  std::vector<std::pair<net_channel, std::string>> got;
  ASSERT_TRUE(wait_for(pump, [&] {
    for (const auto& e : sev)
      if (e.type == net_driver_event::kind::received)
        got.emplace_back(e.channel, std::string(reinterpret_cast<const char*>(e.payload.data()), e.payload.size()));
    sev.clear();
    return got.size() >= 2;
  }));
  EXPECT_NE(std::find(got.begin(), got.end(), std::make_pair(net_channel::reliable, std::string{"hello"})), got.end());
  EXPECT_NE(std::find(got.begin(), got.end(), std::make_pair(net_channel::unreliable, std::string{"state"})), got.end());
  EXPECT_GT(client.stats(link).bytes_sent, 0u);

  client.close(link);
  bool server_down = false;
  ASSERT_TRUE(wait_for(
      [&] {
        client.poll(cev);
        server.poll(sev);
        for (const auto& e : sev)
          if (e.type == net_driver_event::kind::disconnected && e.link == server_link)
            server_down = true;
      },
      [&] { return server_down; }));
}

TEST(UdpDriver, TwoAppsReplicateOverLocalhost) {
  net_test_world w;
  auto udp = [] { return std::make_unique<udp_driver>(); };
  auto& host = w.add("host", udp);
  auto& joiner = w.add("joiner", udp);
  make_arena(w, {make_net_object("Box", 1, 2)});

  // A free port: retry a few random ones.
  std::mt19937 rng(std::random_device{}());
  uint16_t port = 0;
  for (int i = 0; i < 20 && port == 0; ++i) {
    const auto candidate = static_cast<uint16_t>(20000 + rng() % 30000);
    try {
      host.net->host(candidate, net_mode::client_server, "127.0.0.1");
      port = candidate;
    } catch (const std::exception&) {
    }
  }
  ASSERT_NE(port, 0);
  joiner.net->connect("127.0.0.1", port);
  auto step = [&] {
    host.net->debug_step();
    joiner.net->debug_step();
  };
  ASSERT_TRUE(wait_for(step, [&] { return joiner.net->state() == net_state::connected; }));

  pose_of(host.find("Box"))->set_position(7, 8);
  ASSERT_TRUE(wait_for(step, [&] { return position_of(joiner.find("Box")) == std::vector<float>{7, 8, 0}; }));
  EXPECT_GT(joiner.net->clock().best_rtt(), -1);

  joiner.net->disconnect();
  ASSERT_TRUE(wait_for(step, [&] { return host.net->peer_ids().size() == 1; }));
  EXPECT_EQ(joiner.net->state(), net_state::offline);
}
