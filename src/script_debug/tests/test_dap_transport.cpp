// MIT License © 2026 Binary Dice Games
// Tests for the DAP framing and TCP transport
// (spec/58_script_debugger/DESIGN.md sections 3.1 and 8).
#include "src/script_debug/dap_transport.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

using bdg::genie::dap_framer;
using bdg::genie::dap_transport;
using json = nlohmann::json;

namespace {

#if defined(_WIN32)
using socket_t = SOCKET;
void close_socket(socket_t s) {
  closesocket(s);
}
#else
using socket_t = int;
void close_socket(socket_t s) {
  ::close(s);
}
#endif

/// A minimal blocking DAP client for the tests.
struct test_client {
  socket_t s;
  dap_framer framer;

  explicit test_client(int port) {
    s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<std::uint16_t>(port));
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    connected = ::connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0;
  }
  ~test_client() {
    close_socket(s);
  }
  void send_raw(const std::string& bytes) {
    ::send(s, bytes.data(), static_cast<int>(bytes.size()), 0);
  }
  /// Next message body, or nullopt when the server closed the connection.
  std::optional<json> receive() {
    char buffer[4096];
    while (true) {
      if (auto body = framer.next()) {
        return json::parse(*body);
      }
      auto n = ::recv(s, buffer, sizeof(buffer), 0);
      if (n <= 0) {
        return std::nullopt;
      }
      framer.feed(std::string(buffer, static_cast<std::size_t>(n)));
    }
  }
  bool connected = false;
};

/// Collects what the transport delivers.
struct inbox {
  std::mutex m;
  std::condition_variable cv;
  std::deque<json> messages;
  int connects = 0;
  int disconnects = 0;

  void push(json j) {
    std::lock_guard lock(m);
    messages.push_back(std::move(j));
    cv.notify_all();
  }
  void connection(bool up) {
    std::lock_guard lock(m);
    (up ? connects : disconnects)++;
    cv.notify_all();
  }
  template <class Pred>
  bool wait(Pred pred) {
    std::unique_lock lock(m);
    return cv.wait_for(lock, std::chrono::seconds(5), pred);
  }
};

} // namespace

// ── Framing ──────────────────────────────────────────────────────────────────

TEST(DapFramer, SplitsCoalescedAndPartialMessages) {
  dap_framer f;
  std::string a = dap_framer::frame(R"({"a":1})");
  std::string b = dap_framer::frame(R"({"b":2})");
  std::string both = a + b;
  f.feed(both.substr(0, 10));
  EXPECT_FALSE(f.next().has_value());
  f.feed(both.substr(10));
  auto first = f.next();
  auto second = f.next();
  ASSERT_TRUE(first && second);
  EXPECT_EQ(*first, R"({"a":1})");
  EXPECT_EQ(*second, R"({"b":2})");
  EXPECT_FALSE(f.next().has_value());
  EXPECT_FALSE(f.error());
}

TEST(DapFramer, AcceptsExtraHeadersAndAnyCase) {
  dap_framer f;
  f.feed("content-length: 2\r\nContent-Type: application/json\r\n\r\n{}");
  auto body = f.next();
  ASSERT_TRUE(body.has_value());
  EXPECT_EQ(*body, "{}");
}

TEST(DapFramer, BadHeaderIsAnError) {
  dap_framer f;
  f.feed("Content-Length: abc\r\n\r\n{}");
  EXPECT_FALSE(f.next().has_value());
  EXPECT_TRUE(f.error());
  dap_framer g;
  g.feed("Nonsense\r\n\r\n");
  EXPECT_FALSE(g.next().has_value());
  EXPECT_TRUE(g.error());
}

// ── Transport ────────────────────────────────────────────────────────────────

TEST(DapTransport, DeliversRequestsAndSendsNumberedMessages) {
  inbox in;
  dap_transport t;
  t.set_handlers([&](json j) { in.push(std::move(j)); },
                 [&](bool up) { in.connection(up); });
  ASSERT_TRUE(t.listen("127.0.0.1", 0)) << t.error();
  ASSERT_GT(t.port(), 0);

  test_client c(t.port());
  ASSERT_TRUE(c.connected);
  ASSERT_TRUE(in.wait([&] { return in.connects == 1; }));
  c.send_raw(dap_framer::frame(R"({"seq":1,"type":"request","command":"initialize"})"));
  ASSERT_TRUE(in.wait([&] { return !in.messages.empty(); }));
  EXPECT_EQ(in.messages.front()["command"], "initialize");

  ASSERT_TRUE(t.send({{"type", "event"}, {"event", "initialized"}}));
  ASSERT_TRUE(t.send({{"type", "event"}, {"event", "output"}}));
  auto m1 = c.receive();
  auto m2 = c.receive();
  ASSERT_TRUE(m1 && m2);
  EXPECT_EQ((*m1)["seq"], 1);
  EXPECT_EQ((*m2)["seq"], 2);
  EXPECT_EQ((*m1)["event"], "initialized");
}

TEST(DapTransport, RefusesSecondClientAndReportsDisconnect) {
  inbox in;
  dap_transport t;
  t.set_handlers([&](json j) { in.push(std::move(j)); },
                 [&](bool up) { in.connection(up); });
  ASSERT_TRUE(t.listen("127.0.0.1", 0));
  auto first = std::make_unique<test_client>(t.port());
  ASSERT_TRUE(in.wait([&] { return in.connects == 1; }));

  test_client second(t.port());
  // The server closes the extra connection: recv sees end of stream.
  EXPECT_FALSE(second.receive().has_value());
  EXPECT_EQ(in.connects, 1);

  first.reset();
  ASSERT_TRUE(in.wait([&] { return in.disconnects == 1; }));
  EXPECT_FALSE(t.connected());
  EXPECT_FALSE(t.send({{"type", "event"}}));
}

TEST(DapTransport, ListenFailsOnBadAddress) {
  dap_transport t;
  EXPECT_FALSE(t.listen("not an address", 0));
  EXPECT_FALSE(t.error().empty());
  EXPECT_FALSE(t.listening());
}
