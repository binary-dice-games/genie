// MIT License © 2026 Binary Dice Games
// Loopback tests for the MCP HTTP transport: POST /mcp, the Origin and bearer
// token checks, and 405 for other methods (spec/22_mcp_server/DESIGN.md).
#include <gtest/gtest.h>

#include "src/mcp/mcp_service.hpp"

#include <civetweb.h>

#include <string>

namespace mcp = bdg::genie::mcp;
using mcp::json;

namespace {

struct reply {
  int status = 0;
  std::string body;
};

/// @brief One raw HTTP request to 127.0.0.1:@p port through civetweb's client.
reply http(int port, const std::string& method, const std::string& extra_headers, const std::string& body) {
  char err[256] = {0};
  const std::string req = method + " /mcp HTTP/1.0\r\nHost: 127.0.0.1\r\nContent-Type: application/json\r\n" +
                          extra_headers + "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
  mg_connection* c = mg_download("127.0.0.1", port, 0, err, sizeof err, "%s", req.c_str());
  reply r;
  if (!c)
    return r;
  r.status = mg_get_response_info(c)->status_code;
  char buf[4096];
  int n;
  while ((n = mg_read(c, buf, sizeof buf)) > 0)
    r.body.append(buf, static_cast<size_t>(n));
  mg_close_connection(c);
  return r;
}

const char* kPing = R"({"jsonrpc":"2.0","id":7,"method":"ping"})";

TEST(McpHttpTest, PostIsAnsweredAndNotificationsGet202) {
  mcp::mcp_config cfg;
  mcp::mcp_service svc{[] { return nullptr; }, cfg};
  svc.start();
  ASSERT_NE(svc.port(), 0);

  auto r = http(svc.port(), "POST", "", kPing);
  EXPECT_EQ(r.status, 200);
  EXPECT_EQ(json::parse(r.body)["id"], 7);

  r = http(svc.port(), "POST", "", R"({"jsonrpc":"2.0","method":"notifications/initialized"})");
  EXPECT_EQ(r.status, 202);

  // Tool calls without a session are reported as tool errors, not HTTP errors.
  r = http(svc.port(), "POST", "", R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"get_editor_state"}})");
  EXPECT_EQ(r.status, 200);
  EXPECT_TRUE(json::parse(r.body)["result"]["isError"].get<bool>());

  EXPECT_EQ(http(svc.port(), "GET", "", "").status, 405);
  svc.stop();
  EXPECT_EQ(svc.port(), 0);
}

TEST(McpHttpTest, ForeignOriginIsRejected) {
  mcp::mcp_service svc{[] { return nullptr; }, mcp::mcp_config{}};
  svc.start();
  EXPECT_EQ(http(svc.port(), "POST", "Origin: https://evil.example\r\n", kPing).status, 403);
  EXPECT_EQ(http(svc.port(), "POST", "Origin: http://localhost:3000\r\n", kPing).status, 200);
  EXPECT_EQ(http(svc.port(), "POST", "Origin: http://localhost.evil.example\r\n", kPing).status, 403);
}

TEST(McpHttpTest, BearerTokenIsRequiredWhenConfigured) {
  mcp::mcp_config cfg;
  cfg.token = "s3cret";
  mcp::mcp_service svc{[] { return nullptr; }, cfg};
  svc.start();
  EXPECT_EQ(http(svc.port(), "POST", "", kPing).status, 401);
  EXPECT_EQ(http(svc.port(), "POST", "Authorization: Bearer wrong\r\n", kPing).status, 401);
  EXPECT_EQ(http(svc.port(), "POST", "Authorization: Bearer s3cret\r\n", kPing).status, 200);
}

} // namespace
