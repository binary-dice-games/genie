// MIT License © 2026 Binary Dice Games
/// @file mcp_http.cpp
/// @brief Streamable-HTTP transport for the MCP server: `POST /mcp` on
///        civetweb, answered with `application/json`. Localhost-only by
///        default; rejects foreign `Origin`s (DNS-rebinding guard) and, if a
///        token is configured, requests without the matching bearer token.
#include "src/mcp/mcp_service.hpp"

#include "src/logging/genie_log.hpp"

#ifdef GENIE_MCP_HTTP
#include <civetweb.h>
#endif

#include <stdexcept>
#include <string>

namespace bdg::genie::mcp {

#ifdef GENIE_MCP_HTTP

struct mcp_service::http {
  mg_context* ctx = nullptr;
  mcp_service* owner = nullptr;
  int port = 0;
};

namespace {

constexpr size_t kMaxBody = 4u * 1024u * 1024u;

void reply(mg_connection* conn, int status, const char* text, const std::string& body, const char* extra = nullptr) {
  mg_printf(conn,
            "HTTP/1.1 %d %s\r\nContent-Type: application/json\r\nContent-Length: %zu\r\n"
            "Cache-Control: no-store\r\n%sConnection: close\r\n\r\n",
            status, text, body.size(), extra ? extra : "");
  if (!body.empty())
    mg_write(conn, body.data(), body.size());
}

bool origin_allowed(const char* origin) {
  if (!origin || !*origin)
    return true; // not a browser request
  const std::string o = origin;
  for (const char* ok : {"http://localhost", "http://127.0.0.1", "http://[::1]", "https://localhost", "https://127.0.0.1"})
    if (o.rfind(ok, 0) == 0 && (o.size() == std::string(ok).size() || o[std::string(ok).size()] == ':'))
      return true;
  return false;
}

int handler(mg_connection* conn, void* user) {
  auto* self = static_cast<mcp_service*>(user);
  const mg_request_info* ri = mg_get_request_info(conn);
  try {
    if (std::string(ri->request_method) != "POST") {
      reply(conn, 405, "Method Not Allowed", "", "Allow: POST\r\n");
      return 405;
    }
    if (!origin_allowed(mg_get_header(conn, "Origin"))) {
      reply(conn, 403, "Forbidden", R"({"error":"origin not allowed"})");
      return 403;
    }
    if (!self->config().token.empty()) {
      const char* auth = mg_get_header(conn, "Authorization");
      if (!auth || std::string(auth) != "Bearer " + self->config().token) {
        reply(conn, 401, "Unauthorized", R"({"error":"missing or wrong bearer token"})", "WWW-Authenticate: Bearer\r\n");
        return 401;
      }
    }
    if (ri->content_length > static_cast<long long>(kMaxBody)) {
      reply(conn, 413, "Payload Too Large", R"({"error":"request too large"})");
      return 413;
    }
    std::string body;
    char buf[8192];
    int n;
    while ((n = mg_read(conn, buf, sizeof buf)) > 0) {
      body.append(buf, static_cast<size_t>(n));
      if (body.size() > kMaxBody) {
        reply(conn, 413, "Payload Too Large", R"({"error":"request too large"})");
        return 413;
      }
    }
    const std::string out = self->handle(body);
    if (out.empty()) {
      mg_printf(conn, "HTTP/1.1 202 Accepted\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
      return 202;
    }
    reply(conn, 200, "OK", out);
    return 200;
  } catch (const std::exception& e) {
    log_error("mcp", std::string("http handler: ") + e.what());
    reply(conn, 500, "Internal Server Error", R"({"error":"internal"})");
    return 500;
  }
}

} // namespace

void mcp_service::start() {
  if (http_)
    return;
  auto h = std::make_unique<http>();
  h->owner = this;
  mg_init_library(0);
  const std::string listen = cfg_.bind + ":" + std::to_string(cfg_.port);
  const char* opts[] = {"listening_ports", listen.c_str(), "num_threads", "4", nullptr};
  h->ctx = mg_start(nullptr, nullptr, opts);
  if (!h->ctx)
    throw std::runtime_error("genie mcp: cannot listen on " + listen);
  mg_set_request_handler(h->ctx, "/mcp", handler, this);
  mg_server_port ports[4];
  if (mg_get_server_ports(h->ctx, 4, ports) > 0)
    h->port = ports[0].port;
  http_ = std::move(h);
  log_info("mcp", "listening on http://" + cfg_.bind + ":" + std::to_string(http_->port) + "/mcp");
}

void mcp_service::stop() {
  if (!http_)
    return;
  mg_stop(http_->ctx);
  http_.reset();
}

int mcp_service::port() const {
  return http_ ? http_->port : 0;
}

#else // !GENIE_MCP_HTTP

struct mcp_service::http {};

void mcp_service::start() {
  throw std::runtime_error("genie mcp: built without the HTTP transport");
}
void mcp_service::stop() {}
int mcp_service::port() const {
  return 0;
}

#endif

// Defined here, where `http` is a complete type.
mcp_service::mcp_service(session_provider provider, mcp_config cfg)
    : provider_(std::move(provider)), cfg_(std::move(cfg)) {
  register_read_tools(tools_);
  register_write_tools(tools_);
}

mcp_service::~mcp_service() {
  stop();
}

} // namespace bdg::genie::mcp
