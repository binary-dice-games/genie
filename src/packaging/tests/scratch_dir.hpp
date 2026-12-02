// MIT License © 2026 Binary Dice Games
/// @file scratch_dir.hpp
/// @brief Per-test temporary directory for packaging tests.
#pragma once

#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

namespace bdg::genie::testing {

/// @brief A temporary directory named after the current test (unique per
///        process and instance), removed on destruction.
struct scratch_dir {
  std::filesystem::path path;

  scratch_dir() {
    const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
    path = std::filesystem::temp_directory_path() /
        (std::string("genie_pkg_") + info->test_suite_name() + "_" + info->name() + "_" +
         std::to_string(reinterpret_cast<std::uintptr_t>(this)));
    std::filesystem::remove_all(path);
    std::filesystem::create_directories(path);
  }
  ~scratch_dir() {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
  }
  scratch_dir(const scratch_dir&) = delete;
  scratch_dir& operator=(const scratch_dir&) = delete;

  /// @brief Write @p text to @p rel, creating directories.
  void write(const std::string& rel, const std::string& text) const {
    auto p = path / rel;
    std::filesystem::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
  }
  /// @brief Read @p rel, or empty.
  std::string read(const std::string& rel) const {
    std::ifstream in(path / rel, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  }
};

} // namespace bdg::genie::testing
