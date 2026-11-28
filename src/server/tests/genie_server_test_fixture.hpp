// MIT License © 2026 Binary Dice Games
/**
 * @file genie_server_test_fixture.hpp
 * @brief Shared gtest fixture running a headless `genie::server` behind an
 *        in-memory transport, for tests that drive it through a real
 *        `genie::client` -- the same layout the `genie` app uses.
 */
#pragma once

#include "src/client/genie_client.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/genie_server.hpp"

#include <server/renderer.hpp>

#include "src/rmi/transport/memory_transport.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace bdg::genie::test {

/**
 * @brief `genie::server` that records the most recently created session, so
 *        a test can inspect its `genie::context` directly.
 */
class tracking_server : public genie::server {
 public:
  using genie::server::server;

  /// @brief Wait until a session exists and return its synchronized wrapper.
  /// @return `nullptr` if no session appeared within @p timeout.
  wish::sync_context_ptr wait_for_session(
      std::chrono::milliseconds timeout = std::chrono::seconds{5}) {
    std::unique_lock<std::mutex> lk{mtx_};
    cv_.wait_for(lk, timeout, [this] { return session_ != nullptr; });
    return session_;
  }

 protected:
  void on_session_created(wish::context& s) override {
    genie::server::on_session_created(s);
    wish::sync_context_ptr sync_ctx;
    {
      auto lp = session_contexts().rlock();
      auto it = lp->find(s.session_id.id);
      if (it != lp->end())
        sync_ctx = it->second;
    }
    {
      std::lock_guard<std::mutex> lk{mtx_};
      session_ = std::move(sync_ctx);
    }
    cv_.notify_all();
  }

 private:
  std::mutex mtx_;
  std::condition_variable cv_;
  wish::sync_context_ptr session_;
};

/**
 * @brief A headless server plus one connected client, for tests that only
 *        need a live session's `genie::context` (`ctx`) outside a fixture.
 *
 * The editor event pump is off, as in `GenieSessionTest`.
 */
class session_host {
 public:
  explicit session_host(std::unique_ptr<wish::renderer> r)
      : server_(std::make_unique<tracking_server>(transport_, std::move(r))) {
    server_->set_editor_event_pump(false);
  }

  ~session_host() {
    stop();
  }

  /// @brief Start the server, connect the client, and set `ctx`.
  void start() {
    server_->start();
    client_ = std::make_unique<genie::client>(transport_.connect());
    client_->connect();
    if (auto sync = server_->wait_for_session()) {
      auto sess = wish::context_wlock{*sync};
      ctx = &static_cast<genie::context&>(*sess);
    }
  }

  /// @brief Disconnect the client and stop the server. Idempotent.
  void stop() {
    if (client_) {
      client_->disconnect();
      client_.reset();
    }
    if (server_)
      server_->stop();
    ctx = nullptr;
  }

  genie::context* ctx = nullptr;

 private:
  bison::rmi::transport::memory_server_transport transport_;
  std::unique_ptr<tracking_server> server_;
  std::unique_ptr<genie::client> client_;
};

/**
 * @brief Base fixture: a `tracking_server` with a `null_renderer` on a
 *        `memory_server_transport`, plus a connected `genie::client`.
 *
 * `with_context()` runs a callback under the session's write lock -- the
 * render loop and the editor event pump touch the same state from their own
 * threads, so tests must not read `genie::context` unlocked.
 */
class GenieServerTest : public ::testing::Test {
 protected:
  /// @brief Construct the client under test; override for a subclass.
  virtual std::unique_ptr<genie::client> make_client(
      bison::rmi::transport::memory_client_transport transport) {
    return std::make_unique<genie::client>(std::move(transport));
  }

  /// @brief Whether the server runs its editor event pump thread.
  virtual bool editor_event_pump() const {
    return true;
  }

  /// @brief Configure the server before `start()` (e.g. `set_project()`).
  virtual void configure_server(genie::server&) {}

  void SetUp() override {
    server_ = std::make_unique<tracking_server>(
        transport_, std::make_unique<wish::null_renderer>());
    server_->set_editor_event_pump(editor_event_pump());
    configure_server(*server_);
    server_->start();
    client_ = make_client(transport_.connect());
    bison::dynamic params;
    params[bison::key_t{"anonymous"}] = true;
    client_->connect(std::move(params));
    session_ = server_->wait_for_session();
    ASSERT_NE(session_, nullptr);
  }

  void TearDown() override {
    if (client_)
      client_->disconnect();
    client_.reset();
    server_->stop();
    server_.reset();
  }

  /// @brief Run @p fn on the session's `genie::context` under its write lock.
  void with_context(const std::function<void(genie::context&)>& fn) {
    auto sess = wish::context_wlock{*session_};
    fn(static_cast<genie::context&>(*sess));
  }

  /// @brief Poll @p pred (under the session lock) until it holds or
  ///        @p timeout expires. @return whether it held.
  bool wait_until(
      const std::function<bool(genie::context&)>& pred,
      std::chrono::milliseconds timeout = std::chrono::seconds{5}) {
    auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
      bool ok = false;
      with_context([&](genie::context& gs) { ok = pred(gs); });
      if (ok)
        return true;
      std::this_thread::sleep_for(std::chrono::milliseconds{5});
    }
    return false;
  }

  bison::rmi::transport::memory_server_transport transport_;
  std::unique_ptr<tracking_server> server_;
  std::unique_ptr<genie::client> client_;
  wish::sync_context_ptr session_;
};

/**
 * @brief Fixture for tests that drive server-side widgets/managers directly:
 *        the same headless server + client, with the editor event pump off
 *        and the session's `genie::context` exposed as `ctx_`.
 *
 * Tests instantiate the window/element under test through `client_` (as an
 * application would) and then inspect or poke `ctx_` directly; they deliver
 * editor events explicitly with `server_->pump_editor_events()`. With the
 * pump off and a `null_renderer`, nothing else mutates the session between
 * a test's own RMI calls, so `ctx_` may be read without the session lock
 * once each call's future has resolved. See `HierarchyWindowTest` in
 * `src/editor/tests/test_hierarchy_window.cpp` for the pattern.
 */
class GenieSessionTest : public GenieServerTest {
 protected:
  bool editor_event_pump() const override {
    return false;
  }

  void SetUp() override {
    GenieServerTest::SetUp();
    if (session_)
      with_context([this](genie::context& gs) { ctx_ = &gs; });
  }

  genie::context* ctx_ = nullptr;
};

/**
 * @brief Finds the `"__form_..."` top-level root key in a session's
 *        `ui_objects` map (no dot -- mirrors wish's own
 *        `tests/test_file_dialog.cpp` helper).
 */
inline std::string find_form_root(const auto& objects) {
  for (const auto& [k, _] : objects) {
    if (k.rfind("__form_", 0) == 0 && k.find('.') == std::string::npos)
      return k;
  }
  return {};
}

} // namespace bdg::genie::test
