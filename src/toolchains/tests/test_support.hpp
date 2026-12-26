// MIT License © 2026 Binary Dice Games
/**
 * @file test_support.hpp
 * @brief Shared test-only helpers for `src/toolchains/tests/`: a fake
 *        `toolchain` (so `asset_processor`/`toolchain_registry` tests don't
 *        need a real `glslc`) and a unique-per-test scratch directory.
 */
#pragma once

#include "src/toolchains/toolchain.hpp"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>

namespace bdg::genie::toolchains::test {

/// @brief A `toolchain` that writes a small marker file and counts how many
///        times it ran, so tests can assert whether/how many times
///        processing actually happened without a real backend like
///        `glslc`.
class fake_toolchain : public toolchain {
 public:
  explicit fake_toolchain(std::string toolchain_name = "fake")
      : name_(std::move(toolchain_name)) {}

  std::string name() const override {
    return name_;
  }

  bool process(
      const toolchain_input& input,
      std::vector<std::filesystem::path>& outputs,
      std::string& error) const override {
    call_count_.fetch_add(1, std::memory_order_relaxed);
    if (fail_) {
      error = "fake_toolchain configured to fail";
      return false;
    }
    std::filesystem::path out =
        input.output_dir / (input.output_name + ".fake");
    std::ofstream f(out, std::ios::trunc);
    f << "processed";
    outputs.push_back(out);
    return true;
  }

  /// @brief Number of `process()` calls so far. Safe to read concurrently
  ///        with `process()` running on another thread.
  int call_count() const {
    return call_count_.load(std::memory_order_relaxed);
  }

  /// @brief Makes every subsequent `process()` call fail. Only safe to
  ///        call before dispatching any work that might call `process()`
  ///        concurrently -- tests only ever set this up-front.
  void set_fail(bool fail) {
    fail_ = fail;
  }

 private:
  std::string name_;
  mutable std::atomic<int> call_count_{0};
  bool fail_ = false;
};

/// @brief Creates (and returns) a fresh, empty directory under the system
///        temp directory, unique to @p label -- distinct across tests
///        (label is expected to be the test's own name) and across
///        repeated calls with the same label within one process.
inline std::filesystem::path make_temp_dir(const std::string& label) {
  static std::atomic<uint64_t> counter{0};
  // Unique per process too: ctest runs each test in its own process, in
  // parallel, so a per-process counter alone would collide.
  static const uint64_t process_tag = std::random_device{}();
  auto dir = std::filesystem::temp_directory_path() /
      ("genie_toolchains_test_" + label + "_" + std::to_string(process_tag) + "_" +
       std::to_string(counter.fetch_add(1)));
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
  std::filesystem::create_directories(dir);
  return dir;
}

/// @brief Writes @p text to @p file, creating its folders.
inline void write_file(const std::filesystem::path& file, const std::string& text) {
  std::filesystem::create_directories(file.parent_path());
  std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
}

/// @brief The bytes of @p file; empty if there is none.
inline std::string read_file(const std::filesystem::path& file) {
  std::ifstream in(file, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

} // namespace bdg::genie::toolchains::test
