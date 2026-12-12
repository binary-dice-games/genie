// MIT License © 2026 Binary Dice Games
/**
 * @file test_performance_manager.cpp
 * @brief `__GeniePerformance` over RMI: collection, report and capture
 *        (spec/38_performance_panel PLAN step 5).
 */
#include <gtest/gtest.h>

#include "src/config/config.hpp"
#include "src/extensions/extension_host.hpp"
#include "src/perf/perf_monitor.hpp"
#include "src/server/performance_manager.hpp"
#include "src/server/tests/genie_server_test_fixture.hpp"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace bdg::bison;
namespace genie = bdg::genie;
namespace perf = bdg::genie::perf;

namespace {

void measured_frame() {
  perf::monitor& m = perf::monitor::instance();
  m.begin_frame();
  { GENIE_PERF_SCOPE(physics); }
  m.add(perf::counter_id::draw_calls, 7);
  m.end_frame();
}

class PerformanceManagerTest : public genie::test::GenieSessionTest {
 protected:
  void SetUp() override {
    std::filesystem::remove_all(trace_dir_);
    ASSERT_FALSE(perf::monitor::instance().enabled()) << "a reference leaked from an earlier test";
    genie::test::GenieSessionTest::SetUp();
  }
  void TearDown() override {
    if (ctx_ && ctx_->performance_manager)
      ctx_->performance_manager->stop();
    genie::test::GenieSessionTest::TearDown();
    std::filesystem::remove_all(trace_dir_);
  }
  const std::filesystem::path trace_dir_ = std::filesystem::temp_directory_path() / "genie_perf_trace_test";
};

TEST(PerformanceConfigTest, ThresholdsAndBudgetFollowTheConfig) {
  genie::config::load_layers({extensions::from_json(
      R"({"render": {"fps": 50}, "perf": {"texture_budget_mb": 64, "advice": {"overdraw": 2.5}}})")});
  const auto t = genie::performance_thresholds();
  EXPECT_DOUBLE_EQ(t.texture_budget_mb, 64);
  EXPECT_DOUBLE_EQ(t.overdraw, 2.5);
  EXPECT_DOUBLE_EQ(t.draw_calls, 200);
  EXPECT_DOUBLE_EQ(genie::performance_budget_ms(), 20);
  genie::config::load_layers({});
}

class CapturingPerformanceTest : public PerformanceManagerTest {
 protected:
  void configure_server(genie::server& server) override { server.enable_trace_capture(trace_dir_); }
};

TEST_F(PerformanceManagerTest, StartCollectsAndGetStatsReportsTheFrames) {
  auto p = client_->find_manager("performance").get();
  ASSERT_TRUE(p.valid());
  EXPECT_FALSE(perf::monitor::instance().enabled());
  p.call("start"_key, dynamic{}).get();
  p.call("start"_key, dynamic{}).get(); // idempotent
  measured_frame();
  measured_frame();

  dynamic params;
  params["window"_key] = int32_t{10};
  const dynamic stats = p.call("get_stats"_key, std::move(params)).get();
  for (const char* field : {"frame", "systems", "groups", "counters", "background", "layers", "attribution", "advice"})
    EXPECT_NE(stats.findField<dynamic_ptr>(bdg::bison::key_t{field}), nullptr) << field;

  p.call("stop"_key, dynamic{}).get();
  EXPECT_FALSE(perf::monitor::instance().enabled());
}

TEST_F(PerformanceManagerTest, ReportNamesSystemsAndCounters) {
  ctx_->performance_manager->start();
  measured_frame();
  const auto report = ctx_->performance_manager->report(10);
  EXPECT_EQ(report["frame"]["frames"], 1);
  EXPECT_EQ(report["counters"]["draw_calls"]["last"], 7);
  EXPECT_TRUE(report["systems"]["physics"].contains("p90"));
}

// A disconnected session's context, and with it this object, is destroyed.
TEST_F(PerformanceManagerTest, DestroyingTheObjectReleasesCollection) {
  auto p = genie::performance_manager::instantiate();
  p->start();
  EXPECT_TRUE(perf::monitor::instance().enabled());
  p.reset();
  EXPECT_FALSE(perf::monitor::instance().enabled());
}

TEST_F(PerformanceManagerTest, DisconnectingReleasesCollection) {
  client_->find_manager("performance").get().call("start"_key, dynamic{}).get();
  EXPECT_TRUE(perf::monitor::instance().enabled());
  client_->disconnect();
  client_.reset();
  for (int i = 0; i < 500 && perf::monitor::instance().enabled(); ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds{5});
  EXPECT_FALSE(perf::monitor::instance().enabled());
}

TEST_F(PerformanceManagerTest, CaptureWithoutProfilingFails) {
  auto p = client_->find_manager("performance").get();
  EXPECT_ANY_THROW(p.call("start_capture"_key, dynamic{}).get());
}

TEST_F(CapturingPerformanceTest, CaptureWritesATraceNamingTheSystem) {
  auto p = client_->find_manager("performance").get();
  p.call("start"_key, dynamic{}).get();
  dynamic params;
  params["label"_key] = std::string{"../level 1"};
  const dynamic started = p.call("start_capture"_key, std::move(params)).get();
  measured_frame();
  const dynamic stopped = p.call("stop_capture"_key, dynamic{}).get();

  const std::filesystem::path path = stopped.get_as<std::string>("path"_key, std::string{});
  EXPECT_EQ(path.string(), started.get_as<std::string>("path"_key, std::string{}));
  EXPECT_EQ(path.parent_path(), trace_dir_);
  std::ifstream in(path, std::ios::binary);
  const std::string bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  EXPECT_NE(bytes.find("physics"), std::string::npos) << path << " holds " << bytes.size() << " bytes";
}

} // namespace
