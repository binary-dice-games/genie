// MIT License © 2026 Binary Dice Games
/**
 * @file test_temp_dir.cpp
 * @brief Gives each test process a temporary directory of its own.
 *
 * Compiled into every test executable (tests/CMakeLists.txt). ctest runs each
 * test in its own process, many at once, and the fixtures use fixed names
 * under `std::filesystem::temp_directory_path()`, as wish sessions do
 * (`wish_<id>`): in one shared directory they delete each other's files.
 * Child processes (the genie app) inherit the directory. It is removed when
 * the test process exits normally.
 */
#include <cstdlib>
#include <filesystem>
#include <random>
#include <string>
#include <system_error>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace {

namespace fs = std::filesystem;

long process_id() {
#ifdef _WIN32
  return static_cast<long>(_getpid());
#else
  return static_cast<long>(getpid());
#endif
}

void set_env(const char* name, const std::string& value) {
#ifdef _WIN32
  _putenv_s(name, value.c_str());
#else
  setenv(name, value.c_str(), /*overwrite=*/1);
#endif
}

class process_temp_dir {
 public:
  process_temp_dir() {
    std::error_code ec;
    const fs::path base = fs::temp_directory_path(ec);
    if (ec)
      return;
    const fs::path dir = base / ("genie_test_" + std::to_string(owner_) + "_" + std::to_string(std::random_device{}()));
    if (!fs::create_directories(dir, ec) || ec)
      return; // keep the shared one
    dir_ = dir;
#ifdef _WIN32
    set_env("TMP", dir_.string());
    set_env("TEMP", dir_.string());
#else
    set_env("TMPDIR", dir_.string());
#endif
  }

  ~process_temp_dir() {
    // A forked child (a death test) shares the directory but does not own it.
    if (dir_.empty() || process_id() != owner_)
      return;
    std::error_code ec;
    fs::remove_all(dir_, ec);
  }

 private:
  long owner_ = process_id();
  fs::path dir_;
};

const process_temp_dir temp_dir;

} // namespace
