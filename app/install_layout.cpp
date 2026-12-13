// MIT License © 2026 Binary Dice Games
/// @file install_layout.cpp
#include "app/install_layout.hpp"

#include <system_error>

namespace bdg::genie::app {

namespace {

/// @p built if it exists, else @p beside if @p exe_dir is known and it
/// exists, else empty.
std::filesystem::path pick(const std::filesystem::path& built, const std::filesystem::path& exe_dir,
    const std::filesystem::path& beside) {
  std::error_code ec;
  if (!built.empty() && std::filesystem::exists(built, ec))
    return built;
  if (exe_dir.empty())
    return {};
  const auto candidate = exe_dir / beside;
  return std::filesystem::exists(candidate, ec) ? candidate : std::filesystem::path{};
}

} // namespace

std::string asset_processor_name() {
#if defined(_WIN32)
  return "genie_asset_processor.exe";
#else
  return "genie_asset_processor";
#endif
}

install_layout resolve_install_layout(const std::filesystem::path& exe_dir, const install_layout& built) {
  install_layout out;
  out.asset_processor = pick(built.asset_processor, exe_dir, asset_processor_name());
  out.default_project = pick(built.default_project, exe_dir, std::filesystem::path("projects") / "demo");
  out.sketch_dir = pick(built.sketch_dir, exe_dir, std::filesystem::path("resources") / "sketch");
  return out;
}

} // namespace bdg::genie::app
