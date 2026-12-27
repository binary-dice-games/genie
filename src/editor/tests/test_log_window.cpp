// MIT License © 2026 Binary Dice Games

#include <gtest/gtest.h>

#include "src/editor/log_window.hpp"
#include "src/events/event_manager.hpp"
#include "src/logging/genie_log.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <ui/ui_element.hpp>

#include "src/rmi/rmi.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

using namespace bdg::bison;
using namespace bdg::bison::rmi;

namespace genie = bdg::genie;
namespace wish = bdg::wish;
namespace bison = bdg::bison;
namespace test = bdg::genie::test;

namespace {

// A LogWindow instantiated over RMI against a headless genie::server, like
// AssetWindowTest. The log is process-wide, so every test clears it first.
class LogWindowTest : public test::GenieSessionTest {
  using proxy_t = bison::rmi::proxy::dynamic;

 protected:
  void SetUp() override {
    genie::log_clear();
    test::GenieSessionTest::SetUp();
  }
  void TearDown() override {
    proxy_.reset();
    test::GenieSessionTest::TearDown();
  }

  void instantiate_window() {
    proxy_.emplace(client_->instantiate("genie"_key, "LogWindow"_key).get());
    ASSERT_TRUE(proxy_->valid());
    root_ = test::find_form_root(ctx_->ui_objects);
    ASSERT_FALSE(root_.empty());
  }

  bison::key_t widget_id(const std::string& path) const {
    auto it = ctx_->ui_objects.find(root_ + "." + path);
    if (it == ctx_->ui_objects.end() || !it->second)
      return bison::key_t{};
    return (*it->second)["__wish_id"_key].as<bison::key_t>();
  }

  void fire(const std::string& widget_path, bison::key_t event_name,
            dynamic payload = dynamic{}) {
    auto id = widget_id(widget_path);
    auto h = ctx_->top_level_handlers.find(root_);
    ASSERT_NE(h, ctx_->top_level_handlers.end());
    h->second->on_event(id, event_name, std::move(payload));
  }

  // Asks the panel to pick up new log entries, as the server pump does.
  void notify_log() {
    ctx_->event_manager->send(genie::log_window::kLogEventChannel,
                              bison::key_t{0U}, nullptr);
    ctx_->event_manager->dispatch({genie::log_window::kLogEventChannel});
  }

  // Message texts of the rows currently shown, in table order.
  std::vector<std::string> shown_messages() const {
    std::vector<std::pair<size_t, std::string>> rows;
    const std::string prefix = root_ + ".vbox.table.r";
    const std::string suffix = ".c3";
    for (const auto& [path, elem] : ctx_->ui_objects) {
      if (!elem || path.rfind(prefix, 0) != 0 ||
          path.size() < suffix.size() ||
          path.compare(path.size() - suffix.size(), suffix.size(), suffix) !=
              0)
        continue;
      size_t index = std::stoul(path.substr(
          prefix.size(), path.size() - prefix.size() - suffix.size()));
      rows.emplace_back(index, elem->get_as<std::string>("text"_key, ""));
    }
    std::sort(rows.begin(), rows.end());
    std::vector<std::string> out;
    for (auto& r : rows)
      out.push_back(r.second);
    return out;
  }

  std::optional<proxy_t> proxy_;
  std::string root_;
};

} // namespace

TEST_F(LogWindowTest, ShowsExistingEntriesAtInfoAndAbove) {
  genie::log_debug("physics", "hidden debug");
  genie::log_info("physics", "visible info");
  genie::log_error("assets", "visible error");
  instantiate_window();
  EXPECT_EQ(shown_messages(),
            (std::vector<std::string>{"visible info", "visible error"}));
}

TEST_F(LogWindowTest, NewEntriesAppearAfterTheLogEvent) {
  instantiate_window();
  ASSERT_TRUE(shown_messages().empty());
  genie::log_warning("rendering", "late warning");
  notify_log();
  EXPECT_EQ(shown_messages(), std::vector<std::string>{"late warning"});
}

TEST_F(LogWindowTest, LevelComboFiltersByMinimumLevel) {
  genie::log_debug("physics", "d");
  genie::log_warning("physics", "w");
  instantiate_window();
  dynamic payload;
  payload["value"_key] = int32_t{0}; // Debug
  fire("vbox.toolbar.level", "changed"_key, std::move(payload));
  EXPECT_EQ(shown_messages().size(), 2u);
  dynamic errors;
  errors["value"_key] = int32_t{3}; // Error
  fire("vbox.toolbar.level", "changed"_key, std::move(errors));
  EXPECT_TRUE(shown_messages().empty());
}

TEST_F(LogWindowTest, ComponentComboFiltersByComponent) {
  genie::log_info("physics", "p");
  genie::log_info("assets", "a");
  instantiate_window();
  // Items are "All" then the sorted components: assets, physics.
  dynamic payload;
  payload["value"_key] = int32_t{2};
  fire("vbox.toolbar.component", "changed"_key, std::move(payload));
  EXPECT_EQ(shown_messages(), std::vector<std::string>{"p"});
}

TEST_F(LogWindowTest, SearchFiltersByMessageText) {
  genie::log_info("scene", "saved level1");
  genie::log_info("scene", "opened level2");
  instantiate_window();
  dynamic payload;
  payload["value"_key] = std::string{"OPENED"};
  fire("vbox.toolbar.search", "changed"_key, std::move(payload));
  EXPECT_EQ(shown_messages(), std::vector<std::string>{"opened level2"});
}

TEST_F(LogWindowTest, ClearButtonEmptiesTheLogAndTheTable) {
  genie::log_info("scene", "x");
  instantiate_window();
  ASSERT_EQ(shown_messages().size(), 1u);
  fire("vbox.toolbar.btn_clear", "clicked"_key);
  EXPECT_TRUE(shown_messages().empty());
  EXPECT_TRUE(genie::log_snapshot({}).empty());
}

TEST_F(LogWindowTest, FollowCheckboxTogglesTableAutoScroll) {
  instantiate_window();
  dynamic payload;
  payload["value"_key] = false;
  fire("vbox.toolbar.follow", "changed"_key, std::move(payload));
  auto it = ctx_->ui_objects.find(root_ + ".vbox.table");
  ASSERT_NE(it, ctx_->ui_objects.end());
  EXPECT_FALSE(it->second->get_as<bool>("auto_scroll"_key, true));
}

TEST_F(LogWindowTest, OnlyTheNewestRowsAreKept) {
  for (size_t i = 0; i < genie::log_window::kMaxRows + 20; ++i)
    genie::log_info("scene", std::to_string(i));
  instantiate_window();
  auto shown = shown_messages();
  ASSERT_EQ(shown.size(), genie::log_window::kMaxRows);
  EXPECT_EQ(shown.back(), std::to_string(genie::log_window::kMaxRows + 19));
}

// ── Saving ───────────────────────────────────────────────────────────────────

TEST_F(LogWindowTest, NewEntriesKeepTheExistingRows) {
  for (size_t i = 0; i < genie::log_window::kMaxRows; ++i)
    genie::log_info("test", "line " + std::to_string(i));
  instantiate_window();
  auto row_of = [&](const std::string& message) -> wish::ui_element* {
    for (const auto& [path, elem] : ctx_->ui_objects)
      if (elem && path.rfind(root_ + ".vbox.table.r", 0) == 0 && elem->get_as<std::string>("text"_key, "") == message)
        return elem.get();
    return nullptr;
  };
  auto* kept = row_of("line 5");
  ASSERT_NE(kept, nullptr);
  const size_t objects = ctx_->ui_objects.size();
  for (int i = 0; i < 3; ++i)
    genie::log_info("test", "late " + std::to_string(i));
  notify_log();
  EXPECT_EQ(row_of("line 5"), kept);
  EXPECT_EQ(row_of("line 2"), nullptr); // fell off the top
  EXPECT_EQ(ctx_->ui_objects.size(), objects);
  const auto shown = shown_messages();
  ASSERT_EQ(shown.size(), genie::log_window::kMaxRows);
  EXPECT_EQ(shown.front(), "line 3");
  EXPECT_EQ(shown.back(), "late 2");
  EXPECT_EQ(ctx_->ui_objects.at(root_ + ".vbox.table")->resolved_child_count(), genie::log_window::kMaxRows + 4);
}

TEST_F(LogWindowTest, AHiddenPanelWaitsUntilItIsShown) {
  genie::log_info("test", "before");
  instantiate_window();
  auto window = ctx_->ui_objects.at(root_);
  (*window)["visible"_key] = false;
  genie::log_info("test", "while hidden");
  notify_log();
  EXPECT_EQ(shown_messages().back(), "before");
  (*window)["visible"_key] = true;
  notify_log(); // the shell sends this when it shows the panel
  EXPECT_EQ(shown_messages().back(), "while hidden");
}

TEST(SaveLogFileTest, WritesEveryEntryToANewFile) {
  genie::log_clear();
  genie::log_debug("scene", "first");
  genie::log_error("audio", "second");
  const auto dir = std::filesystem::temp_directory_path() / "genie_save_log_test";
  std::filesystem::remove_all(dir);

  std::string error;
  const auto file = genie::save_log_file(dir, error);
  ASSERT_FALSE(file.empty()) << error;
  std::ifstream in{file};
  const std::string text{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
  EXPECT_NE(text.find("[debug] scene: first"), std::string::npos) << text;
  EXPECT_LT(text.find("first"), text.find("second"));
  in.close();
  std::filesystem::remove_all(dir);
}

TEST(SaveLogFileTest, ReportsAFolderItCannotWriteTo) {
  const auto blocker = std::filesystem::temp_directory_path() / "genie_save_log_blocker";
  std::ofstream(blocker) << "a file where the folder should be";
  std::string error;
  EXPECT_TRUE(genie::save_log_file(blocker, error).empty());
  EXPECT_FALSE(error.empty());
  std::filesystem::remove(blocker);
}
