// MIT License © 2026 Binary Dice Games
/**
 * @file test_game_shell.cpp
 * @brief The player's performance overlay (spec/38_performance_panel PLAN
 *        step 8).
 */
#include <gtest/gtest.h>

#include "src/config/config.hpp"
#include "src/editor/game_shell.hpp"
#include "src/editor/performance_window.hpp"
#include "src/perf/perf_monitor.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include "src/rmi/rmi.hpp"

#include <ui/ui_element.hpp>

#include <optional>
#include <string>

using namespace bdg::bison;
using namespace bdg::bison::rmi;

namespace genie = bdg::genie;
namespace perf = bdg::genie::perf;
namespace test = bdg::genie::test;
using view = genie::game_shell::perf_view;

namespace {

class GameShellTest : public test::GenieSessionTest {
 protected:
  void TearDown() override {
    cycle_to(view::hidden);
    proxy_.reset();
    test::GenieSessionTest::TearDown();
    genie::config::load_layers({});
  }

  void open(const std::string& perf_field = {}) {
    proxy_.emplace(client_->instantiate("genie"_key, "GameShell"_key).get());
    if (!perf_field.empty()) {
      dynamic params;
      params["perf"_key] = perf_field;
      proxy_->set(std::move(params)).get();
    }
    for (const auto& [k, h] : ctx_->top_level_handlers)
      if (auto* shell = dynamic_cast<genie::game_shell*>(h))
        shell_ = shell;
    ASSERT_NE(shell_, nullptr);
  }

  bdg::wish::ui_element_ptr shortcut() {
    for (const auto& [path, elem] : ctx_->ui_objects)
      if (path.size() > 9 && path.compare(path.size() - 9, 9, ".perf_key") == 0)
        return elem;
    return {};
  }

  void press() {
    auto key = shortcut();
    ASSERT_TRUE(key);
    for (const auto& [k, h] : ctx_->top_level_handlers)
      if (h == shell_)
        return h->on_event((*key)["__wish_id"_key].as<bdg::bison::key_t>(), "pressed"_key, dynamic{});
  }

  void cycle_to(view target) {
    for (int i = 0; shell_ && shortcut() && shell_->performance_view() != target && i < 3; ++i)
      press();
  }

  std::optional<proxy::dynamic> proxy_;
  genie::game_shell* shell_ = nullptr;
};

TEST_F(GameShellTest, ShortcutCyclesHiddenCompactFull) {
  open();
  EXPECT_EQ(shortcut()->get_as<std::string>("keys"_key, {}), "F3");
  EXPECT_EQ(shell_->performance(), nullptr);
  EXPECT_FALSE(perf::monitor::instance().enabled());
  press();
  EXPECT_EQ(shell_->performance_view(), view::compact);
  EXPECT_TRUE(perf::monitor::instance().enabled());
  press();
  EXPECT_EQ(shell_->performance_view(), view::full);
  press();
  EXPECT_EQ(shell_->performance_view(), view::hidden);
  EXPECT_FALSE(perf::monitor::instance().enabled());
}

TEST_F(GameShellTest, PerfFieldStartsCompactAndTheKeyIsConfigurable) {
  genie::config::load_layers({extensions::from_json(R"({"perf": {"key": "F9"}})")});
  open("compact");
  EXPECT_EQ(shell_->performance_view(), view::compact);
  EXPECT_EQ(shortcut()->get_as<std::string>("keys"_key, {}), "F9");
  EXPECT_TRUE(perf::monitor::instance().enabled());
}

TEST_F(GameShellTest, PerfAllowFalseDisablesTheShortcutAndTheField) {
  genie::config::load_layers({extensions::from_json(R"({"perf": {"allow": false}})")});
  open("compact");
  EXPECT_FALSE(shortcut());
  EXPECT_EQ(shell_->performance_view(), view::hidden);
  EXPECT_FALSE(perf::monitor::instance().enabled());
}

} // namespace
