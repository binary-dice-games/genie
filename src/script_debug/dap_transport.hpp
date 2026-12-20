// MIT License © 2026 Binary Dice Games
/**
 * @file dap_transport.hpp
 * @brief Debug Adapter Protocol transport: a localhost TCP listener with one
 *        client and `Content-Length` message framing
 *        (spec/58_script_debugger/DESIGN.md section 3.1).
 *
 * Knows nothing about scripts or sessions: it delivers each received JSON
 * message to a handler on its own thread and sends messages posted from any
 * thread.
 */
#pragma once

#include <nlohmann/json.hpp>

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

namespace bdg::genie {

/**
 * @brief Splits a byte stream into DAP message bodies
 *        (`Content-Length: N\r\n\r\n` + N bytes of JSON).
 */
class dap_framer {
 public:
  /// @brief Largest accepted body; a bigger one is a framing error.
  static constexpr std::size_t kMaxBody = 16u << 20;

  /// @brief Append received bytes.
  void feed(std::string_view bytes);

  /**
   * @brief The next complete message body, or `nullopt` if more bytes are
   *        needed or the stream is broken (see error()).
   */
  std::optional<std::string> next();

  /// @brief True once a malformed header was seen; the stream is unusable.
  bool error() const {
    return error_;
  }

  /// @brief Frame @p body for sending.
  static std::string frame(std::string_view body);

 private:
  std::string buffer_;
  bool error_ = false;
};

/**
 * @brief TCP listener serving one DAP client at a time.
 *
 * listen() starts a background thread that accepts a client, reads and
 * frames its messages, and calls the message handler for each one (on that
 * thread). A second client connecting while one is attached is closed at
 * once. send() may be called from any thread; it numbers messages (`seq`)
 * and drops them when no client is connected.
 */
class dap_transport {
 public:
  /// @brief Receives each message from the client (transport thread).
  using message_handler = std::function<void(nlohmann::json message)>;
  /// @brief Told when a client connects (true) or goes away (false).
  using connection_handler = std::function<void(bool connected)>;

  dap_transport() = default;
  ~dap_transport();
  dap_transport(const dap_transport&) = delete;
  dap_transport& operator=(const dap_transport&) = delete;

  /// @brief Set the handlers. Call before listen().
  void set_handlers(message_handler on_message, connection_handler on_connection);

  /**
   * @brief Bind @p bind_address:@p port and start serving.
   * @param port 0 picks a free port (see port()).
   * @return false (with error() set) if the socket could not be bound.
   */
  bool listen(const std::string& bind_address, int port);

  /// @brief Close the client and the listener and join the thread.
  void stop();

  /// @brief The bound port (0 when not listening).
  int port() const {
    return port_.load();
  }
  bool listening() const {
    return listening_.load();
  }
  bool connected() const {
    return client_.load() >= 0;
  }
  /// @brief Why the last listen() failed.
  const std::string& error() const {
    return error_;
  }

  /**
   * @brief Send @p message to the client, adding its `seq`.
   * @return false when no client is connected or the write failed.
   */
  bool send(nlohmann::json message);

  /// @brief Close the current client, if any (it may reconnect).
  void drop_client();

 private:
  void run();
  void serve_client(std::intptr_t socket);

  message_handler on_message_;
  connection_handler on_connection_;
  std::thread thread_;
  std::atomic<bool> stopping_{false};
  std::atomic<bool> listening_{false};
  std::atomic<int> port_{0};
  std::intptr_t listener_ = -1;
  std::atomic<std::intptr_t> client_{-1};
  std::mutex send_mutex_;
  std::int64_t next_seq_ = 1;
  std::string error_;
};

} // namespace bdg::genie
