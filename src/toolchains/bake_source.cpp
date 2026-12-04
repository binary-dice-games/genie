// MIT License © 2026 Binary Dice Games
/// @file bake_source.cpp
/// @brief `bake_source_text()`: a separate translation unit because it uses
///        every built-in toolchain (see rebake.hpp).
#include "src/toolchains/asset_processor.hpp"
#include "src/toolchains/builtin_toolchains.hpp"
#include "src/toolchains/rebake.hpp"

#include <atomic>
#include <chrono>
#include <fstream>
#include <system_error>

namespace bdg::genie::toolchains {

bool bake_source_text(
    const std::string& toolchain,
    const std::string& role,
    const std::string& source_ext,
    const std::string& text,
    const std::filesystem::path& output_dir,
    const std::string& name,
    std::string& error) {
  static std::atomic<uint64_t> counter{0};
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto scratch = std::filesystem::temp_directory_path() /
      ("genie_bake_" + std::to_string(stamp) + "_" + std::to_string(counter++));
  const std::filesystem::path rel{name};
  const auto source = scratch / rel.parent_path() / (rel.filename().string() + source_ext);
  const auto meta = scratch / rel.parent_path() / (rel.filename().string() + ".meta");
  std::error_code ec;
  std::filesystem::create_directories(source.parent_path(), ec);
  {
    std::ofstream out(source, std::ios::binary | std::ios::trunc);
    out << text;
  }
  bool ok = write_meta_if_missing(meta, toolchain, role, source.filename().string());
  // A private output root so the scratch bake's cache file never lands in
  // (or reads stale state from) the caller's output directory.
  const auto out_root = scratch / ".out";
  ok = ok && rebake(scratch, out_root, meta, [](toolchain_registry& r) { register_builtin_toolchains(r); }, error);
  if (ok) {
    for (const auto& entry : std::filesystem::recursive_directory_iterator(out_root)) {
      if (!entry.is_regular_file() || entry.path().filename() == kAssetCacheFileName)
        continue;
      const auto target = output_dir / std::filesystem::relative(entry.path(), out_root);
      std::filesystem::create_directories(target.parent_path(), ec);
      std::filesystem::copy_file(entry.path(), target, std::filesystem::copy_options::overwrite_existing, ec);
      if (ec) {
        error = "cannot copy " + target.string() + ": " + ec.message();
        ok = false;
        break;
      }
    }
  } else if (error.empty()) {
    error = "bake failed";
  }
  std::filesystem::remove_all(scratch, ec);
  return ok;
}

} // namespace bdg::genie::toolchains
