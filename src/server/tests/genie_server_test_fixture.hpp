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

  void SetUp() override {
    server_ = std::make_unique<tracking_server>(
        transport_, std::make_unique<wish::null_renderer>());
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

} // namespace bdg::genie::test
