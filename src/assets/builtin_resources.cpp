// MIT License © 2026 Binary Dice Games
/// @file builtin_resources.cpp
/// @brief Implements `genie:` resource resolution
///        (spec/34_post_processing/DESIGN.md section 9).
#include "src/assets/builtin_resources.hpp"

#include <cstdlib>
#include <cstring>
#include <mutex>

namespace bdg::genie {

namespace {

std::mutex& dir_mutex() {
  static std::mutex m;
  return m;
}

std::filesystem::path& dir_override() {
  static std::filesystem::path p;
  return p;
}

} // namespace

bool is_builtin_path(const std::string& path) {
  return path.rfind(kBuiltinPrefix, 0) == 0;
}

std::filesystem::path builtin_resources_dir() {
  std::lock_guard<std::mutex> lock(dir_mutex());
  if (!dir_override().empty())
    return dir_override();
  if (const char* env = std::getenv("GENIE_BUILTIN_DIR"))
    return env;
#ifdef GENIE_BUILTIN_DEFAULT_DIR
  return GENIE_BUILTIN_DEFAULT_DIR;
#else
  return {};
#endif
}

void set_builtin_resources_dir(std::filesystem::path dir) {
  std::lock_guard<std::mutex> lock(dir_mutex());
  dir_override() = std::move(dir);
}

std::filesystem::path resolve_builtin_path(const std::string& path, const std::filesystem::path& project_dir) {
  if (!is_builtin_path(path))
    return {};
  const std::filesystem::path rest{path.substr(std::strlen(kBuiltinPrefix))};
  if (rest.empty() || rest.is_absolute() || rest.has_root_name())
    return {};
  for (const auto& part : rest) {
    if (part == "..")
      return {};
  }
  std::error_code ec;
  if (!project_dir.empty() && std::filesystem::is_regular_file(project_dir / rest, ec))
    return (project_dir / rest).lexically_normal();
  const std::filesystem::path root = builtin_resources_dir();
  if (root.empty())
    return {};
  return (root / rest).lexically_normal();
}

} // namespace bdg::genie
