// MIT License © 2026 Binary Dice Games
/// @file test_curl_package_fetcher.cpp
/// @brief The native package_fetcher against a local HTTP server
///        (spec/36 section 4.5).
#include "src/packaging/package_fetcher.hpp"
#include "src/packaging/tests/scratch_dir.hpp"

#include <civetweb.h>
#include <gtest/gtest.h>

#include <chrono>
#include <fstream>
#include <string>
#include <thread>

using namespace bdg::genie;
using bdg::genie::testing::scratch_dir;

namespace {

/// @brief Wait for the download of @p file to leave `downloading`.
package_download finish(package_fetcher& fetcher, const std::filesystem::path& file) {
  package_download d = fetcher.status(file);
  for (int i = 0; i < 5000 && d.status == package_download::state::downloading; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    d = fetcher.status(file);
  }
  return d;
}

TEST(CurlPackageFetcher, DownloadsAFileAndReportsAMissingOne) {
  scratch_dir dir;
  std::filesystem::create_directories(dir.path / "site");
  const std::string content(300000, 'x');
  std::ofstream(dir.path / "site/level1.package", std::ios::binary) << content;

  const std::string root = (dir.path / "site").string();
  const char* options[] = {"document_root", root.c_str(), "listening_ports", "127.0.0.1:0", nullptr};
  mg_init_library(0);
  mg_context* server = mg_start(nullptr, nullptr, options);
  ASSERT_NE(server, nullptr);
  mg_server_port port{};
  ASSERT_GE(mg_get_server_ports(server, 1, &port), 1);
  const std::string base = "http://127.0.0.1:" + std::to_string(port.port) + "/";

  auto fetcher = make_platform_fetcher();
  ASSERT_TRUE(fetcher);
  const auto file = dir.path / "game/packages/level1.package";
  fetcher->start(base + "level1.package?build=1", file);
  EXPECT_EQ(finish(*fetcher, file).status, package_download::state::idle);
  EXPECT_EQ(dir.read("game/packages/level1.package"), content);

  const auto missing = dir.path / "game/packages/level2.package";
  fetcher->start(base + "level2.package", missing);
  const auto d = finish(*fetcher, missing);
  EXPECT_EQ(d.status, package_download::state::failed);
  EXPECT_NE(d.error.find("404"), std::string::npos) << d.error;
  EXPECT_FALSE(std::filesystem::exists(missing));
  EXPECT_FALSE(std::filesystem::exists(dir.path / "game/packages/level2.package.part"));

  // Only http(s): a manifest cannot make the player read local files.
  const auto local = dir.path / "game/packages/local.package";
  fetcher->start("file:///" + root + "/level1.package", local);
  EXPECT_EQ(finish(*fetcher, local).status, package_download::state::failed);

  fetcher.reset();
  mg_stop(server);
  mg_exit_library();
}

} // namespace
