// MIT License © 2026 Binary Dice Games
/**
 * @file test_performance_window.cpp
 * @brief The performance panel over injected samples
 *        (spec/38_performance_panel PLAN step 6).
 */
#include <gtest/gtest.h>

#include "src/editor/performance_window.hpp"
#include "src/events/event_manager.hpp"
#include "src/perf/perf_monitor.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"
#include "src/editor/editor_manager.hpp"
#include "tests/bake_fixture.hpp"

#include <ui/ui_element.hpp>

#include "src/rmi/rmi.hpp"

#include <chrono>
#include <algorithm>
#include <optional>
#include <string>
#include <thread>
#include <vector>

using namespace bdg::bison;
using namespace bdg::bison::rmi;

namespace genie = bdg::genie;
namespace perf = bdg::genie::perf;
namespace test = bdg::genie::test;
namespace wish = bdg::wish;

namespace {

void sample(int draw_calls) {
  perf::monitor& m = perf::monitor::instance();
  m.begin_frame();
  m.begin_view(perf::kGameViewKey);
  {
    GENIE_PERF_SCOPE(lighting);
    std::this_thread::sleep_for(std::chrono::milliseconds{2});
  }
  m.add(perf::counter_id::draw_calls, draw_calls);
  m.end_view();
  {
    GENIE_PERF_SCOPE(physics);
    std::this_thread::sleep_for(std::chrono::milliseconds{1});
  }
  m.end_frame();
}

class PerformanceWindowTest : public test::GenieSessionTest {
 protected:
  void SetUp() override {
    test::GenieSessionTest::SetUp();
    proxy_.emplace(client_->instantiate("genie"_key, "PerformanceWindow"_key).get());
    ASSERT_TRUE(proxy_->valid());
    root_ = test::find_form_root(ctx_->ui_objects);
    ASSERT_FALSE(root_.empty());
  }
  void TearDown() override {
    fire("", "closed"_key);
    proxy_.reset();
    test::GenieSessionTest::TearDown();
  }

  wish::ui_element_ptr widget(const std::string& path) {
    auto it = ctx_->ui_objects.find(path.empty() ? root_ : root_ + "." + path);
    return it == ctx_->ui_objects.end() ? wish::ui_element_ptr{} : it->second;
  }

  void fire(const std::string& path, bdg::bison::key_t event_name, dynamic payload = dynamic{}) {
    auto w = widget(path);
    auto h = ctx_->top_level_handlers.find(root_);
    if (!w || h == ctx_->top_level_handlers.end())
      return;
    h->second->on_event((*w)["__wish_id"_key].as<bdg::bison::key_t>(), event_name, std::move(payload));
  }

  template <typename T>
  void change(const std::string& path, T value) {
    dynamic p;
    p["value"_key] = value;
    fire(path, "changed"_key, std::move(p));
  }

  /// What the server pump does after new frames.
  void notify() {
    ctx_->event_manager->send(genie::performance_window::kPerfEventChannel, bdg::bison::key_t{0U}, nullptr);
    ctx_->event_manager->dispatch({genie::performance_window::kPerfEventChannel});
  }

  std::string text(const std::string& path) {
    auto w = widget(path);
    return w ? w->get_as<std::string>("text"_key, std::string{}) : std::string{"<missing>"};
  }

  std::vector<float> series(const std::string& name) {
    auto w = widget("vbox.graph." + name);
    return w ? w->get_as<std::vector<float>>("ys"_key, {}) : std::vector<float>{};
  }

  std::optional<proxy::dynamic> proxy_;
  std::string root_;
};

// ── Contents ─────────────────────────────────────────────────────────────────

TEST_F(PerformanceWindowTest, HoldsCollectionWhileOpen) {
  EXPECT_TRUE(perf::monitor::instance().enabled());
  EXPECT_EQ(text("vbox.headline"), "Waiting for frames");
  fire("", "closed"_key);
  EXPECT_FALSE(perf::monitor::instance().enabled());
}

TEST_F(PerformanceWindowTest, FillsTableSectionsAndCumulativeGraph) {
  sample(7);
  sample(9);
  notify();
  EXPECT_NE(text("vbox.headline").find("FPS"), std::string::npos);
  EXPECT_NE(text("vbox.draw.text").find("Draw calls: 9"), std::string::npos);
  EXPECT_NE(text("vbox.advice.text").find("Collecting"), std::string::npos);

  bool found_physics = false;
  for (int r = 0; r < 40; ++r)
    found_physics |= text("vbox.table.r" + std::to_string(r) + ".c0") == "  Physics";
  EXPECT_TRUE(found_physics);

  std::vector<float> below(2, 0.0f);
  for (size_t g = 0; g < perf::kGroupCount; ++g) {
    const auto ys = series(perf::group_name(static_cast<perf::group_id>(g)));
    ASSERT_EQ(ys.size(), 2u);
    for (size_t f = 0; f < ys.size(); ++f)
      EXPECT_GE(ys[f], below[f]);
    below = ys;
  }
  EXPECT_GT(below[0], 2.0f); // the whole stack: both scopes
  EXPECT_EQ(series("budget").size(), 2u);
}

// ── Controls ─────────────────────────────────────────────────────────────────

TEST_F(PerformanceWindowTest, PauseFreezesTheDisplay) {
  sample(7);
  notify();
  change("vbox.toolbar.pause", true);
  sample(11);
  notify();
  EXPECT_NE(text("vbox.draw.text").find("Draw calls: 7"), std::string::npos);
  change("vbox.toolbar.pause", false);
  EXPECT_NE(text("vbox.draw.text").find("Draw calls: 11"), std::string::npos);
}

TEST_F(PerformanceWindowTest, WindowViewAndBudgetControls) {
  for (int i = 0; i < 130; ++i) {
    perf::monitor::instance().begin_frame();
    perf::monitor::instance().end_frame();
  }
  sample(3);
  notify();
  EXPECT_EQ(series("render").size(), 131u);
  change("vbox.toolbar.window", int32_t{0});
  EXPECT_EQ(series("render").size(), 120u);

  EXPECT_GT(series("render").back(), 1.0f);
  change("vbox.toolbar.view", int32_t{1}); // Scene: this frame had a Game view only
  EXPECT_LT(series("render").back() - series("particles").back(), 1.0f);

  change("vbox.toolbar.budget", 5.0f);
  EXPECT_EQ(series("budget"), (std::vector<float>{5.0f, 5.0f}));
}

TEST_F(PerformanceWindowTest, AClosedSectionIsFilledWhenItOpens) {
  sample(7);
  notify();
  (*widget("vbox.draw"))["open"_key] = false;
  sample(9);
  notify();
  EXPECT_NE(text("vbox.draw.text").find("Draw calls: 7"), std::string::npos);
  (*widget("vbox.draw"))["open"_key] = true;
  fire("vbox.draw", "toggled"_key);
  EXPECT_NE(text("vbox.draw.text").find("Draw calls: 9"), std::string::npos);
}

TEST_F(PerformanceWindowTest, ALongWindowIsPlottedWithFewerPointsAndKeepsSpikes) {
  for (int i = 0; i < 1500; ++i) {
    perf::monitor::instance().begin_frame();
    perf::monitor::instance().end_frame();
  }
  sample(3); // the only costly frame
  for (int i = 0; i < 1000; ++i) {
    perf::monitor::instance().begin_frame();
    perf::monitor::instance().end_frame();
  }
  change("vbox.toolbar.window", int32_t{2});
  notify();
  const auto render = series("render");
  EXPECT_GT(render.size(), 100u);
  EXPECT_LE(render.size(), 600u);
  EXPECT_GT(*std::max_element(render.begin(), render.end()), 1.0f);
}

TEST_F(PerformanceWindowTest, PanelUpdatesAreListedAsBackgroundWork) {
  sample(7);
  notify(); // this refresh is background work of the next frame
  sample(7);
  const auto snap = perf::monitor::instance().take_snapshot(1);
  ASSERT_EQ(snap.frames.size(), 1u);
  EXPECT_GT(snap.frames[0].background[static_cast<size_t>(perf::background_id::editor_panels)], 0.0f);
}

TEST_F(PerformanceWindowTest, NoRefreshWithoutNewFrames) {
  sample(7);
  notify();
  (*widget("vbox.draw.text"))["text"_key] = std::string{"untouched"};
  notify();
  EXPECT_EQ(text("vbox.draw.text"), "untouched");
}

TEST_F(PerformanceWindowTest, CaptureWithoutProfilingReportsTheError) {
  fire("vbox.toolbar.capture", "clicked"_key);
  EXPECT_NE(text("vbox.headline").find("Capture failed"), std::string::npos);
}

} // namespace

// ── Atlas coverage ───────────────────────────────────────────────────────────

TEST_F(PerformanceWindowTest, ListsAtlasesByUnusedSpaceAfterARescan) {
  const auto dir = std::filesystem::temp_directory_path() / "genie_perf_atlases";
  std::filesystem::remove_all(dir);
  ctx_->resource_dir = dir;
  auto atlas = [](int page, int side) {
    return R"({"page_size": )" + std::to_string(page) + R"(, "channels": {"albedo": 1},
        "images": [{"name": "a", "page": 0, "x": 1, "y": 1, "w": )" + std::to_string(side) +
        R"(, "h": )" + std::to_string(side) + "}]}";
  };
  test::write_baked_atlas(dir / "textures/full.atlas", atlas(64, 62));
  test::write_baked_atlas(dir / "textures/empty.atlas", atlas(1024, 16));
  fire("vbox.atlases.rescan", "clicked"_key);

  EXPECT_EQ(widget("vbox.atlases.items.r0.c0")->get_as<std::string>("label"_key, ""), "textures/empty.atlas");
  EXPECT_EQ(text("vbox.atlases.items.r0.c1"), "1024 x 1024, 1");
  EXPECT_EQ(widget("vbox.atlases.items.r0.c2")->get_as<std::string>("label"_key, ""), "0.0%");
  EXPECT_EQ(widget("vbox.atlases.items.r1.c0")->get_as<std::string>("label"_key, ""), "textures/full.atlas");
  EXPECT_EQ(widget("vbox.atlases.items.r1.c2")->get_as<std::string>("label"_key, ""), "93.8%");
  EXPECT_NE(text("vbox.atlases.total").find("2 atlases"), std::string::npos);

  change("vbox.atlases.items.r0.c0", true);
  ASSERT_TRUE(ctx_->editor_manager->current_asset());
  EXPECT_EQ(ctx_->editor_manager->current_asset()->second, "textures/empty.atlas#a");
  std::filesystem::remove_all(dir);
}

// ── Memory usage ─────────────────────────────────────────────────────────────

TEST_F(PerformanceWindowTest, ClickingAMemoryCategoryListsItsLargestConsumers) {
  using perf::memory_category;
  std::vector<perf::memory_item> items;
  for (int i = 1; i <= 17; ++i)
    items.push_back({perf::memory_domain::gpu, memory_category::textures, "tex" + std::to_string(i), "",
        static_cast<uint64_t>(i) << 20});
  items.push_back({perf::memory_domain::gpu, memory_category::fonts, "UI font atlas", "", 2ull << 20});
  perf::memory_monitor::instance().publish(std::move(items));
  sample(1);
  notify();

  // The GPU textures are selected at first: the 15 largest, then the rest.
  EXPECT_EQ(text("vbox.usage.title"), "GPU / Textures: 153.0 MB in 17 items");
  EXPECT_EQ(text("vbox.usage.items.r0.c0"), "tex17");
  EXPECT_EQ(text("vbox.usage.items.r0.c2"), "17.0 MB");
  EXPECT_EQ(text("vbox.usage.items.r15.c0"), "2 more");
  EXPECT_EQ(text("vbox.usage.items.r15.c2"), "3.0 MB");

  change("vbox.usage.gpu", int32_t{static_cast<int32_t>(memory_category::fonts)});
  EXPECT_EQ(text("vbox.usage.title"), "GPU / Fonts: 2.0 MB in 1 item");
  EXPECT_EQ(text("vbox.usage.items.r0.c0"), "UI font atlas");

  // The system bar accounts for the whole process.
  change("vbox.usage.system", int32_t{static_cast<int32_t>(memory_category::other)});
  EXPECT_EQ(text("vbox.usage.items.r0.c0"), "Not tracked");
}
