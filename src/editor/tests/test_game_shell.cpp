// MIT License © 2026 Binary Dice Games
/**
 * @file test_game_shell.cpp
 * @brief The player's performance overlay (spec/38_performance_panel PLAN
 *        step 8).
 */
#include <gtest/gtest.h>

#include "src/config/config.hpp"
#include "src/editor/debug_window.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/game_shell.hpp"
#include "src/extensions/extension_host.hpp"
#include "src/input/input_manager.hpp"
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

  bdg::wish::ui_element_ptr shortcut(const std::string& name = "perf_key") {
    const std::string suffix = "." + name;
    for (const auto& [path, elem] : ctx_->ui_objects)
      if (path.size() > suffix.size() && path.compare(path.size() - suffix.size(), suffix.size(), suffix) == 0)
        return elem;
    return {};
  }

  void press(const std::string& name = "perf_key") {
    auto key = shortcut(name);
    ASSERT_TRUE(key);
    for (const auto& [k, h] : ctx_->top_level_handlers)
      if (h == shell_)
        return h->on_event((*key)["__wish_id"_key].as<bdg::bison::key_t>(), "pressed"_key, dynamic{});
  }

  /// Fires @p event on a widget of the Debug panel, found by its element path suffix.
  void fire_debug(const std::string& suffix, dynamic payload) {
    for (const auto& [path, elem] : ctx_->ui_objects) {
      if (path.size() <= suffix.size() || path.compare(path.size() - suffix.size(), suffix.size(), suffix) != 0 ||
          path.find("__form_debug_window_") == std::string::npos)
        continue;
      for (const auto& [k, h] : ctx_->top_level_handlers)
        if (dynamic_cast<genie::debug_window*>(h))
          return h->on_event((*elem)["__wish_id"_key].as<bdg::bison::key_t>(), "changed"_key, std::move(payload));
    }
    FAIL() << "no debug widget " << suffix;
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

TEST_F(GameShellTest, DebugKeyTogglesThePanelAndTheGameViewOptIn) {
  open();
  EXPECT_EQ(shortcut("debug_key")->get_as<std::string>("keys"_key, {}), "F4");
  EXPECT_FALSE(ctx_->editor_manager->game_debug_tools());
  press("debug_key");
  EXPECT_TRUE(shell_->debug_visible());
  EXPECT_TRUE(ctx_->editor_manager->game_debug_tools());
  press("debug_key");
  EXPECT_FALSE(shell_->debug_visible());
  EXPECT_FALSE(ctx_->editor_manager->game_debug_tools());
}

TEST_F(GameShellTest, DebugPanelSwitchesViewAndOverlaysAndClosingResetsThem) {
  open();
  press("debug_key");
  dynamic view;
  view["value"_key] = int32_t{3};
  fire_debug(".view", std::move(view));
  EXPECT_EQ(ctx_->editor_manager->current_debug_view(), genie::viewport_debug_view::normal_buffer);
  dynamic on;
  on["value"_key] = true;
  fire_debug(".nav", on);
  fire_debug(".collision", on);
  fire_debug(".grid", on);
  EXPECT_TRUE(ctx_->editor_manager->show_nav_overlay());
  EXPECT_TRUE(ctx_->editor_manager->show_physics_overlay());
  EXPECT_TRUE(ctx_->editor_manager->show_grid());
  press("debug_key");
  EXPECT_EQ(ctx_->editor_manager->current_debug_view(), genie::viewport_debug_view::normal);
  EXPECT_FALSE(ctx_->editor_manager->show_nav_overlay());
  EXPECT_FALSE(ctx_->editor_manager->show_physics_overlay());
  EXPECT_FALSE(ctx_->editor_manager->show_grid());
}

TEST_F(GameShellTest, LogKeyTogglesTheLogPanel) {
  open();
  EXPECT_EQ(shortcut("log_key")->get_as<std::string>("keys"_key, {}), "F5");
  EXPECT_FALSE(shell_->log_visible());
  press("log_key");
  EXPECT_TRUE(shell_->log_visible());
  press("log_key");
  EXPECT_FALSE(shell_->log_visible());
}

TEST_F(GameShellTest, OverlayKeyCapturesInputAndShowsTheMenuBar) {
  open();
  EXPECT_EQ(shortcut("overlay_key")->get_as<std::string>("keys"_key, {}), "F12");
  auto bar = [&]() -> bdg::wish::ui_element_ptr {
    for (const auto& [path, elem] : ctx_->ui_objects)
      if (path.size() > 4 && path.compare(path.size() - 4, 4, ".bar") == 0)
        return elem;
    return {};
  };
  ASSERT_TRUE(bar());
  EXPECT_FALSE(bar()->get_as<bool>("visible"_key, true));
  EXPECT_FALSE(ctx_->input_manager->captured());

  press("overlay_key");
  EXPECT_TRUE(shell_->overlay_active());
  EXPECT_TRUE(ctx_->input_manager->captured());
  EXPECT_TRUE(bar()->get_as<bool>("visible"_key, false));
  EXPECT_EQ(ctx_->simulation_now(), genie::context::simulation_state::running);

  press("overlay_key");
  EXPECT_FALSE(shell_->overlay_active());
  EXPECT_FALSE(ctx_->input_manager->captured());
  EXPECT_FALSE(bar()->get_as<bool>("visible"_key, true));
}

TEST_F(GameShellTest, PanelsStayVisibleButInertWhenTheOverlayCloses) {
  open();
  press("log_key");
  auto log_flags = [&]() {
    for (const auto& [path, elem] : ctx_->ui_objects)
      if (path.find('.') == std::string::npos && path.find("__form_log_window_") != std::string::npos)
        return elem->get_as<int32_t>("flags"_key, 0);
    return int32_t{-1};
  };
  constexpr int32_t kInert = 512 | 65536 | 131072;
  EXPECT_NE(log_flags() & kInert, 0); // visible, not interactive
  press("overlay_key");
  EXPECT_EQ(log_flags() & kInert, 0); // interactive in the overlay
  press("overlay_key");
  EXPECT_TRUE(shell_->log_visible());
  EXPECT_NE(log_flags() & kInert, 0);
}

TEST_F(GameShellTest, PauseWhileOpenPausesTheSimulationOnlyWhileTheOverlayIsOpen) {
  open();
  press("overlay_key");
  // The "Pause While Open" menu item.
  for (const auto& [path, elem] : ctx_->ui_objects) {
    const std::string suffix = ".bar.menu.game.pause";
    if (path.size() > suffix.size() && path.compare(path.size() - suffix.size(), suffix.size(), suffix) == 0) {
      for (const auto& [k, h] : ctx_->top_level_handlers)
        if (h == shell_)
          h->on_event((*elem)["__wish_id"_key].as<bdg::bison::key_t>(), "clicked"_key, dynamic{});
    }
  }
  EXPECT_TRUE(shell_->pause_on_overlay());
  EXPECT_EQ(ctx_->simulation_now(), genie::context::simulation_state::paused);
  press("overlay_key");
  EXPECT_EQ(ctx_->simulation_now(), genie::context::simulation_state::running);
}

TEST_F(GameShellTest, PerformanceMenuSwitchesBetweenCompactAndFull) {
  open();
  press("overlay_key");
  auto click = [&](const std::string& suffix) {
    for (const auto& [path, elem] : ctx_->ui_objects)
      if (path.size() > suffix.size() && path.compare(path.size() - suffix.size(), suffix.size(), suffix) == 0)
        for (const auto& [k, h] : ctx_->top_level_handlers)
          if (h == shell_)
            return h->on_event((*elem)["__wish_id"_key].as<bdg::bison::key_t>(), "clicked"_key, dynamic{});
    FAIL() << "no menu item " << suffix;
  };
  click(".perf.compact");
  EXPECT_EQ(shell_->performance_view(), view::compact);
  click(".perf.full");
  EXPECT_EQ(shell_->performance_view(), view::full);
  click(".perf.full"); // the active mode again hides the panel
  EXPECT_EQ(shell_->performance_view(), view::hidden);
}

TEST_F(GameShellTest, OverlayAllowFalseRemovesItsShortcut) {
  genie::config::load_layers({extensions::from_json(R"({"overlay": {"allow": false}})")});
  open();
  EXPECT_FALSE(shortcut("overlay_key"));
}

TEST_F(GameShellTest, DebugAndLogAllowFalseRemoveTheirShortcuts) {
  genie::config::load_layers({extensions::from_json(R"({"debug": {"allow": false}, "log": {"allow": false}})")});
  open();
  EXPECT_FALSE(shortcut("debug_key"));
  EXPECT_FALSE(shortcut("log_key"));
  EXPECT_TRUE(shortcut());
}

} // namespace
