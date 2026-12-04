// MIT License © 2026 Binary Dice Games
// loopback_driver: delivery guarantees and seeded impairment
// (spec/39_networking/PLAN.md step 2).
#include "src/net/loopback_driver.hpp"

#include <gtest/gtest.h>

#include <cstring>

namespace genie = bdg::genie;
using genie::net_channel;
using genie::net_driver_event;

namespace {

std::vector<std::byte> bytes_of(uint32_t value) {
  std::vector<std::byte> out(4);
  std::memcpy(out.data(), &value, 4);
  return out;
}

uint32_t value_of(const std::vector<std::byte>& payload) {
  uint32_t v = 0;
  std::memcpy(&v, payload.data(), 4);
  return v;
}

struct Pair {
  genie::loopback_hub_ptr hub = std::make_shared<genie::loopback_hub>(true);
  genie::loopback_driver host{hub, "host"};
  genie::loopback_driver client{hub, "client"};
  genie::net_link_id host_link = 0;
  genie::net_link_id client_link = 0;

  explicit Pair(const genie::loopback_impairment& imp = {}) {
    hub->set_impairment(imp);
    EXPECT_TRUE(host.listen({"host", 1}));
    client_link = client.connect({"host", 1});
  }

  /// Advance time in 1 ms steps, collecting both sides' events.
  void run(int ms, std::vector<net_driver_event>& at_host, std::vector<net_driver_event>& at_client) {
    for (int i = 0; i < ms; ++i) {
      hub->advance(1);
      host.poll(at_host);
      client.poll(at_client);
    }
    for (auto& e : at_host)
      if (e.type == net_driver_event::kind::connected)
        host_link = e.link;
  }
};

} // namespace

TEST(LoopbackDriver, ConnectAndDisconnectEventsOnBothEnds) {
  genie::loopback_impairment imp;
  imp.latency_ms = 10;
  Pair p{imp};
  std::vector<net_driver_event> h, c;
  p.run(5, h, c);
  EXPECT_TRUE(h.empty());
  p.run(30, h, c);
  ASSERT_EQ(h.size(), 1u);
  EXPECT_EQ(h[0].type, net_driver_event::kind::connected);
  ASSERT_EQ(c.size(), 1u);
  EXPECT_EQ(c[0].type, net_driver_event::kind::connected);
  EXPECT_EQ(c[0].link, p.client_link);
  h.clear();
  c.clear();
  p.client.close(p.client_link);
  p.run(30, h, c);
  ASSERT_EQ(h.size(), 1u);
  EXPECT_EQ(h[0].type, net_driver_event::kind::disconnected);
  EXPECT_EQ(h[0].link, p.host_link);
}

TEST(LoopbackDriver, ConnectingToNobodyFails) {
  auto hub = std::make_shared<genie::loopback_hub>(true);
  genie::loopback_driver d{hub, "lonely"};
  auto link = d.connect({"nobody", 1});
  std::vector<net_driver_event> out;
  hub->advance(5);
  d.poll(out);
  ASSERT_EQ(out.size(), 1u);
  EXPECT_EQ(out[0].type, net_driver_event::kind::disconnected);
  EXPECT_EQ(out[0].link, link);
}

TEST(LoopbackDriver, BlockedLinkNeverConnects) {
  auto hub = std::make_shared<genie::loopback_hub>(true);
  hub->block("a", "b");
  genie::loopback_driver a{hub, "a"};
  genie::loopback_driver b{hub, "b"};
  ASSERT_TRUE(b.listen({"b", 2}));
  auto link = a.connect({"b", 2});
  std::vector<net_driver_event> ea, eb;
  for (int i = 0; i < 1000; ++i) {
    hub->advance(10);
    a.poll(ea);
    b.poll(eb);
  }
  EXPECT_TRUE(ea.empty());
  EXPECT_TRUE(eb.empty());
  EXPECT_FALSE(a.send(link, net_channel::reliable, bytes_of(1)));
}

TEST(LoopbackDriver, ReliableArrivesOnceAndInOrderUnderImpairment) {
  genie::loopback_impairment imp;
  imp.latency_ms = 20;
  imp.jitter_ms = 30;
  imp.loss = 0.4;
  imp.duplicate = 0.3;
  imp.reorder = 0.3;
  imp.seed = 77;
  Pair p{imp};
  std::vector<net_driver_event> h, c;
  p.run(60, h, c);
  for (uint32_t i = 0; i < 200; ++i) {
    ASSERT_TRUE(p.client.send(p.client_link, net_channel::reliable, bytes_of(i)));
    // Unreliable traffic interleaved must not disturb the reliable stream.
    p.client.send(p.client_link, net_channel::unreliable, bytes_of(10000 + i));
    if (i % 7 == 0)
      p.run(1, h, c);
  }
  p.run(200, h, c);
  std::vector<uint32_t> got;
  for (auto& e : h)
    if (e.type == net_driver_event::kind::received && e.channel == net_channel::reliable)
      got.push_back(value_of(e.payload));
  ASSERT_EQ(got.size(), 200u);
  for (uint32_t i = 0; i < 200; ++i)
    EXPECT_EQ(got[i], i);
}

TEST(LoopbackDriver, UnreliableImpairmentMatchesConfiguredRates) {
  genie::loopback_impairment imp;
  imp.latency_ms = 5;
  imp.jitter_ms = 20;
  imp.loss = 0.2;
  imp.duplicate = 0.1;
  imp.reorder = 0.2;
  imp.seed = 1234;
  Pair p{imp};
  std::vector<net_driver_event> h, c;
  p.run(20, h, c);
  h.clear();
  constexpr uint32_t kCount = 5000;
  for (uint32_t i = 0; i < kCount; ++i) {
    p.client.send(p.client_link, net_channel::unreliable, bytes_of(i));
    p.run(1, h, c);
  }
  p.run(200, h, c);
  std::vector<int> seen(kCount, 0);
  size_t received = 0;
  size_t out_of_order = 0;
  uint32_t last = 0;
  for (auto& e : h) {
    if (e.type != net_driver_event::kind::received)
      continue;
    const uint32_t v = value_of(e.payload);
    ++seen[v];
    ++received;
    if (v < last)
      ++out_of_order;
    last = std::max(last, v);
  }
  size_t unique = 0;
  size_t duplicates = 0;
  for (int n : seen) {
    unique += n > 0 ? 1 : 0;
    duplicates += n > 1 ? static_cast<size_t>(n - 1) : 0;
  }
  const double loss = 1.0 - static_cast<double>(unique) / kCount;
  EXPECT_NEAR(loss, 0.2 * (1.0 - 0.0), 0.03);
  EXPECT_NEAR(static_cast<double>(duplicates) / (kCount * 0.8), 0.1, 0.03);
  EXPECT_GT(out_of_order, 0u);
  EXPECT_EQ(received, unique + duplicates);
  // Same seed, same outcome.
  EXPECT_EQ(p.hub->unreliable_sent(), kCount);
}

TEST(LoopbackDriver, SameSeedSameDeliveries) {
  auto run_once = [] {
    genie::loopback_impairment imp;
    imp.latency_ms = 3;
    imp.jitter_ms = 9;
    imp.loss = 0.3;
    imp.duplicate = 0.2;
    imp.seed = 99;
    Pair p{imp};
    std::vector<net_driver_event> h, c;
    p.run(10, h, c);
    h.clear();
    for (uint32_t i = 0; i < 300; ++i) {
      p.client.send(p.client_link, net_channel::unreliable, bytes_of(i));
      p.run(1, h, c);
    }
    p.run(50, h, c);
    std::vector<uint32_t> v;
    for (auto& e : h)
      v.push_back(value_of(e.payload));
    return v;
  };
  EXPECT_EQ(run_once(), run_once());
}

TEST(LoopbackDriver, OversizedUnreliablePayloadIsRejected) {
  Pair p;
  std::vector<net_driver_event> h, c;
  p.run(2, h, c);
  std::vector<std::byte> big(p.client.max_unreliable_payload() + 1);
  EXPECT_FALSE(p.client.send(p.client_link, net_channel::unreliable, big));
  std::vector<std::byte> ok(p.client.max_unreliable_payload());
  EXPECT_TRUE(p.client.send(p.client_link, net_channel::unreliable, ok));
  // Reliable payloads may be larger (fragmented by real drivers).
  EXPECT_TRUE(p.client.send(p.client_link, net_channel::reliable, big));
}
