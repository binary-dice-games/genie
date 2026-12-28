// MIT License © 2026 Binary Dice Games
/**
 * @file test_example_chess.cpp
 * @brief The chess example (examples/chess): its rules module, tested by
 *        examples/chess/tests/test_rules.py in the engine's script VM, which
 *        is not CPython.
 */
#include "src/scripting/script_vm.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>

namespace fs = std::filesystem;
using bdg::genie::script_limits;
using bdg::genie::script_vm;

namespace {

const fs::path kProject = GENIE_CHESS_PROJECT_DIR;

std::optional<std::string> read(const fs::path& file) {
  std::ifstream in(file, std::ios::binary);
  if (!in)
    return std::nullopt;
  return std::string{std::istreambuf_iterator<char>(in), {}};
}

/// Resolves `scripts.chess.rules` in the project's assets.
std::optional<std::string> load_module(const std::string& dotted_path) {
  std::string path = dotted_path;
  for (char& c : path)
    if (c == '.')
      c = '/';
  if (fs::is_directory(kProject / "assets" / path))
    return std::string{}; // a package
  return read(kProject / "assets" / (path + ".py"));
}

} // namespace

TEST(ExampleChess, RulesModulePassesItsTests) {
  script_limits limits;
  limits.callback_ms = 20000; // whole move trees in one call
  limits.frame_ms = 60000;
  auto vm = script_vm::create(limits, load_module);
  const auto source = read(kProject / "tests" / "test_rules.py");
  ASSERT_TRUE(source);
  const auto loaded = vm->exec(*source, "test_rules.py");
  ASSERT_TRUE(loaded.ok) << loaded.error;
  std::string count;
  ASSERT_TRUE(vm->eval_str("len(TESTS)", count).ok);
  ASSERT_GT(std::stoi(count), 0);
  for (int i = 0; i < std::stoi(count); ++i) {
    const auto r = vm->exec("TESTS[" + std::to_string(i) + "]()", "<test>");
    EXPECT_TRUE(r.ok) << r.error;
  }
}
