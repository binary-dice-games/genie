// MIT License © 2026 Binary Dice Games
/// @file dap_transport.cpp
/// @brief DAP framing and the TCP transport (spec/58_script_debugger section 3.1).
#include "src/script_debug/dap_transport.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace bdg::genie {

namespace {

#if defined(_WIN32)
using socket_t = SOCKET;
constexpr socket_t kNoSocket = INVALID_SOCKET;

void close_socket(socket_t s) {
  closesocket(s);
}

struct winsock_init {
  winsock_init() {
    WSADATA data;
    WSAStartup(MAKEWORD(2, 2), &data);
  }
  ~winsock_init() {
    WSACleanup();
  }
};

void ensure_sockets() {
  static winsock_init init;
}
#else
using socket_t = int;
constexpr socket_t kNoSocket = -1;

void close_socket(socket_t s) {
  ::close(s);
}

void ensure_sockets() {}
#endif

#if defined(MSG_NOSIGNAL)
constexpr int kSendFlags = MSG_NOSIGNAL;
#else
constexpr int kSendFlags = 0;
#endif

std::intptr_t to_handle(socket_t s) {
  return s == kNoSocket ? -1 : static_cast<std::intptr_t>(s);
}

socket_t from_handle(std::intptr_t h) {
  return h < 0 ? kNoSocket : static_cast<socket_t>(h);
}

/// Wait up to @p ms for @p s to become readable.
bool readable(socket_t s, int ms) {
  fd_set set;
  FD_ZERO(&set);
  FD_SET(s, &set);
  timeval tv{ms / 1000, (ms % 1000) * 1000};
  return select(static_cast<int>(s) + 1, &set, nullptr, nullptr, &tv) > 0;
}

void set_nosigpipe(socket_t s) {
#if defined(SO_NOSIGPIPE)
  int one = 1;
  setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#else
  (void)s;
#endif
}

bool send_all(socket_t s, const std::string& data) {
  std::size_t sent = 0;
  while (sent < data.size()) {
    auto n = ::send(
        s,
        data.data() + sent,
        static_cast<int>(data.size() - sent),
        kSendFlags);
    if (n <= 0) {
      return false;
    }
    sent += static_cast<std::size_t>(n);
  }
  return true;
}

} // namespace

// ── dap_framer ───────────────────────────────────────────────────────────────

void dap_framer::feed(std::string_view bytes) {
  buffer_.append(bytes);
}

std::optional<std::string> dap_framer::next() {
  if (error_) {
    return std::nullopt;
  }
  std::size_t header_end = buffer_.find("\r\n\r\n");
  if (header_end == std::string::npos) {
    if (buffer_.size() > 4096) {
      error_ = true; // no header terminator in a reasonable size
    }
    return std::nullopt;
  }
  // Headers are "Name: value" lines; only Content-Length matters.
  std::optional<std::size_t> length;
  std::size_t pos = 0;
  while (pos < header_end) {
    std::size_t eol = buffer_.find("\r\n", pos);
    if (eol == std::string::npos || eol > header_end) {
      eol = header_end;
    }
    std::string line = buffer_.substr(pos, eol - pos);
    pos = eol + 2;
    std::size_t colon = line.find(':');
    if (colon == std::string::npos) {
      error_ = true;
      return std::nullopt;
    }
    std::string name = line.substr(0, colon);
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) {
      return static_cast<char>(std::tolower(c));
    });
    if (name == "content-length") {
      std::string value = line.substr(colon + 1);
      std::size_t n = 0;
      bool digits = false;
      for (char c : value) {
        if (c == ' ' || c == '\t') {
          continue;
        }
        if (c < '0' || c > '9' || n > kMaxBody) {
          error_ = true;
          return std::nullopt;
        }
        n = n * 10 + static_cast<std::size_t>(c - '0');
        digits = true;
      }
      if (!digits || n > kMaxBody) {
        error_ = true;
        return std::nullopt;
      }
      length = n;
    }
  }
  if (!length) {
    error_ = true;
    return std::nullopt;
  }
  std::size_t body_start = header_end + 4;
  if (buffer_.size() < body_start + *length) {
    return std::nullopt;
  }
  std::string body = buffer_.substr(body_start, *length);
  buffer_.erase(0, body_start + *length);
  return body;
}

std::string dap_framer::frame(std::string_view body) {
  std::string out = "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n";
  out.append(body);
  return out;
}

// ── dap_transport ────────────────────────────────────────────────────────────

dap_transport::~dap_transport() {
  stop();
}

void dap_transport::set_handlers(
    message_handler on_message,
    connection_handler on_connection) {
  on_message_ = std::move(on_message);
  on_connection_ = std::move(on_connection);
}

bool dap_transport::listen(const std::string& bind_address, int port) {
  stop();
  ensure_sockets();
  error_.clear();
  socket_t s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s == kNoSocket) {
    error_ = "cannot create a socket";
    return false;
  }
  int one = 1;
  setsockopt(
      s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&one), sizeof(one));
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(static_cast<std::uint16_t>(port));
  if (inet_pton(AF_INET, bind_address.c_str(), &addr.sin_addr) != 1) {
    close_socket(s);
    error_ = "invalid bind address '" + bind_address + "'";
    return false;
  }
  if (::bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
      ::listen(s, 2) != 0) {
    close_socket(s);
    error_ = "cannot listen on " + bind_address + ":" + std::to_string(port);
    return false;
  }
  socklen_t len = sizeof(addr);
  getsockname(s, reinterpret_cast<sockaddr*>(&addr), &len);
  port_ = ntohs(addr.sin_port);
  listener_ = to_handle(s);
  stopping_ = false;
  listening_ = true;
  thread_ = std::thread([this] { run(); });
  return true;
}

void dap_transport::stop() {
  stopping_ = true;
  if (thread_.joinable()) {
    thread_.join();
  }
  if (listener_ >= 0) {
    close_socket(from_handle(listener_));
    listener_ = -1;
  }
  listening_ = false;
  port_ = 0;
}

void dap_transport::drop_client() {
  std::lock_guard lock(send_mutex_);
  std::intptr_t c = client_.load();
  if (c >= 0) {
    // Shut down only: the transport thread notices and closes it.
    ::shutdown(from_handle(c), 2);
  }
}

bool dap_transport::send(nlohmann::json message) {
  std::lock_guard lock(send_mutex_);
  std::intptr_t c = client_.load();
  if (c < 0) {
    return false;
  }
  message["seq"] = next_seq_++;
  return send_all(from_handle(c), dap_framer::frame(message.dump(-1, ' ', false,
      nlohmann::json::error_handler_t::replace)));
}

void dap_transport::run() {
  socket_t listener = from_handle(listener_);
  while (!stopping_) {
    if (!readable(listener, 100)) {
      continue;
    }
    socket_t c = ::accept(listener, nullptr, nullptr);
    if (c == kNoSocket) {
      continue;
    }
    set_nosigpipe(c);
    int one = 1;
    setsockopt(c, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&one), sizeof(one));
    serve_client(to_handle(c));
  }
}

void dap_transport::serve_client(std::intptr_t handle) {
  socket_t c = from_handle(handle);
  {
    std::lock_guard lock(send_mutex_);
    client_ = handle;
    next_seq_ = 1;
  }
  if (on_connection_) {
    on_connection_(true);
  }
  socket_t listener = from_handle(listener_);
  dap_framer framer;
  char buffer[8192];
  while (!stopping_) {
    // Refuse extra clients while this one is attached.
    if (readable(listener, 0)) {
      socket_t extra = ::accept(listener, nullptr, nullptr);
      if (extra != kNoSocket) {
        close_socket(extra);
      }
    }
    if (!readable(c, 50)) {
      continue;
    }
    auto n = ::recv(c, buffer, sizeof(buffer), 0);
    if (n <= 0) {
      break;
    }
    framer.feed(std::string_view(buffer, static_cast<std::size_t>(n)));
    while (auto body = framer.next()) {
      nlohmann::json message =
          nlohmann::json::parse(*body, nullptr, /*allow_exceptions=*/false);
      if (message.is_discarded() || !message.is_object()) {
        continue; // not JSON: ignored, the stream itself is still fine
      }
      if (on_message_) {
        on_message_(std::move(message));
      }
    }
    if (framer.error()) {
      break;
    }
  }
  {
    std::lock_guard lock(send_mutex_);
    client_ = -1;
  }
  close_socket(c);
  if (on_connection_) {
    on_connection_(false);
  }
}

} // namespace bdg::genie
