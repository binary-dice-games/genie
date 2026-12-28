// MIT License © 2026 Binary Dice Games
/// @file rebake.cpp
#include "src/toolchains/rebake.hpp"
#include "src/toolchains/asset_processor.hpp"
#include "src/toolchains/json_write.hpp"
#include "src/toolchains/toolchain_registry.hpp"

#include <fstream>
#include <system_error>

namespace bdg::genie::toolchains {

bool write_meta_if_missing(
    const std::filesystem::path& meta,
    const std::string& toolchain,
    const std::string& role,
    const std::string& source) {
  if (std::filesystem::exists(meta))
    return true;
  std::error_code ec;
  std::filesystem::create_directories(meta.parent_path(), ec);
  std::ofstream out(meta, std::ios::trunc);
  out << "{\"toolchain\":" << json_string(toolchain) << ",\"sources\":[{\"role\":" << json_string(role)
      << ",\"path\":" << json_string(source) << "}]}\n";
  return static_cast<bool>(out);
}

bool rebake(
    const source_tree& sources,
    const std::filesystem::path& output_dir,
    const std::filesystem::path& meta,
    const toolchain_registrar& registrar,
    std::string& error) {
  toolchain_registry registry;
  registrar(registry);
  asset_processor_options options;
  options.assets_dir = sources.root();
  options.folders = sources.folders();
  options.output_dir = output_dir;
  options.only_meta = meta;
  options.worker_count = 1;
  options.force = true;
  bool ok = true;
  for (const auto& r : asset_processor{options, registry}.run()) {
    if (!r.success) {
      ok = false;
      error += (error.empty() ? "" : "; ") + r.error;
    }
  }
  return ok;
}

} // namespace bdg::genie::toolchains
