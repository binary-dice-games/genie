// MIT License © 2026 Binary Dice Games
/**
 * @file genie_standalone_test_fixture.hpp
 * @brief Shared gtest fixture driving genie purely in-process through
 *        `genie::standalone` -- no RMI transport, no client/proxy pair.
 *
 * Replaces the old pattern (a `tracking_server : genie::server` plus a real
 * `bison::rmi::client`/`proxy::dynamic` connected over a
 * `memory_server_transport`) with genie's actual supported architecture:
 * `genie::standalone`'s `instantiate()`/`set()`/`call()` still return the
 * same `proxy::dynamic` futures as before (see `bison::rmi::standalone`,
 * which `wish::standalone`/`genie::standalone` build on) -- only the
 * transport/session-lookup machinery around them goes away
 * (MIGRATION_PLAN.md step 9).
 */
#pragma once

#include "src/server/genie_context.hpp"
#include "src/standalone/genie_standalone.hpp"

#include <server/renderer.hpp>

#include <gtest/gtest.h>

#include <memory>
#include <string>

namespace bdg::genie::test {

/**
 * @brief `genie::standalone` subclass that captures the session's
 *        `genie::context*` as soon as it's created.
 *
 * Mirrors the old `test_genie_context.cpp`'s `tracking_server`, simplified
 * for standalone's single-session model -- `wish::standalone`'s own class
 * doc: "There is exactly one session for the lifetime of the object" (unlike
 * `genie::server`'s map of one session per connection, which is why the old
 * multi-session RMI tests don't have a standalone equivalent).
 */
class tracking_standalone : public genie::standalone {
 public:
  using genie::standalone::standalone;

  genie::context* ctx = nullptr;

 protected:
  void on_session_created(bdg::wish::context& s) override {
    // Per genie::standalone's class doc: a further override must call the
    // base implementation first to keep the asset/scene/event/... manager
    // attachment.
    genie::standalone::on_session_created(s);
    ctx = &static_cast<genie::context&>(s);
  }
};

/**
 * @brief Base gtest fixture: starts a `tracking_standalone` before each test
 *        and stops it after, exposing the resulting `genie::context` via
 *        `ctx_`.
 *
 * A derived fixture builds on this to load a scene and instantiate the
 * specific window/UI element under test -- see `HierarchyWindowTest` in
 * `src/editor/tests/test_hierarchy_window.cpp` for the pattern every other
 * editor/imgui test fixture follows.
 */
class GenieStandaloneTest : public ::testing::Test {
 protected:
  void SetUp() override {
    sa_ = std::make_unique<tracking_standalone>(std::make_unique<bdg::wish::null_renderer>());
    sa_->start();
    ASSERT_NE(sa_->ctx, nullptr);
    ctx_ = sa_->ctx;
  }

  void TearDown() override {
    sa_->stop();
    sa_.reset();
  }

  std::unique_ptr<tracking_standalone> sa_;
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
