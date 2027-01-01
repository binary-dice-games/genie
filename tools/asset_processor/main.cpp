// MIT License © 2026 Binary Dice Games
/**
 * @file main.cpp
 * @brief genie-asset-processor -- CLI entry point for genie's build-time
 *        asset baking pipeline (spec/13_asset_toolchains/DESIGN.md): scans a
 *        source-asset tree for `.meta` files, bakes each stale one via its
 *        named toolchain (`src/toolchains/toolchain.hpp`) on a thread pool, and
 *        skips anything already up to date via a persisted cache. Before that
 *        it runs the stale `"import"` sections (spec/65_import_pipeline).
 *
 * Run automatically as part of a normal `cmake --build` (see the top-level
 * `CMakeLists.txt`'s `genie_assets` target); also runnable by hand while
 * iterating on asset content.
 */
#include "src/toolchains/asset_processor.hpp"
#include "src/toolchains/builtin_toolchains.hpp"
#include "src/toolchains/importer.hpp"
#include "src/toolchains/toolchain_registry.hpp"

#include <gflags/gflags.h>

#include <filesystem>
#include <iostream>

#ifdef _WIN32
#include <windows.h>
#endif

#ifndef GENIE_GLSLC_PATH
#define GENIE_GLSLC_PATH "glslc"
#endif

DEFINE_string(
    assets_dir,
    "assets",
    "Root directory of source assets to scan for .meta files");
DEFINE_string(
    output_dir,
    "resources",
    "Root directory to write baked assets into");
DEFINE_int32(jobs, 0, "Worker thread count (0 = hardware concurrency)");
DEFINE_bool(
    force,
    false,
    "Reprocess every asset, ignoring the up-to-date cache");
DEFINE_string(
    only_dir, "", "Only process .meta files under this folder (relative to --assets_dir)");
DEFINE_string(only_toolchain, "", "Only process .meta files naming this toolchain");
DEFINE_string(
    only_meta, "", "Only process this .meta file (relative to --assets_dir)");
DEFINE_string(
    glslc,
    GENIE_GLSLC_PATH,
    "Path to the glslc shader compiler (used by the shader toolchain)");
DEFINE_string(
    imports,
    "run",
    "What to do with out-of-date imports: \"run\" them, \"skip\" them with a "
    "warning, or \"check\", which fails (for CI)");
DEFINE_bool(
    force_imports, false, "Run the selected imports even if they are up to date");
DEFINE_bool(
    overwrite_edits,
    false,
    "Let the imports that run discard hand edits of the files they generated");
DEFINE_string(
    project_dir,
    "",
    "The project; imported files must lie in it (default: the parent of --assets_dir)");
DEFINE_string(
    importers_dir,
    "",
    "Directory of the importer scripts (default: genie's own tools/import)");
DEFINE_string(
    python,
    "",
    "Python to run importers with (default: $GENIE_PYTHON, else python3 or python)");

namespace {

/// The directory this program runs from; @p argv0 has none when it was found
/// on the PATH.
std::filesystem::path program_dir(const char* argv0) {
  std::error_code ec;
#ifdef _WIN32
  wchar_t path[32768];
  if (const DWORD size = GetModuleFileNameW(nullptr, path, 32768); size > 0 && size < 32768)
    return std::filesystem::path(path).parent_path();
#else
  if (const auto self = std::filesystem::read_symlink("/proc/self/exe", ec); !ec)
    return self.parent_path();
#endif
  return std::filesystem::absolute(argv0, ec).parent_path();
}

} // namespace

int main(int argc, char** argv) {
  gflags::SetUsageMessage(
      "Bakes genie's source assets (--assets_dir) into engine-ready resources (--output_dir).");
  gflags::ParseCommandLineFlags(&argc, &argv, true);

  namespace toolchains = bdg::genie::toolchains;

  toolchains::toolchain_registry registry;
  toolchains::register_builtin_toolchains(registry, FLAGS_glslc);

  toolchains::asset_processor_options options;
  options.assets_dir = std::filesystem::absolute(FLAGS_assets_dir);
  options.output_dir = std::filesystem::absolute(FLAGS_output_dir);
  options.force = FLAGS_force;
  options.only_dir = FLAGS_only_dir;
  options.only_toolchain = FLAGS_only_toolchain;
  if (FLAGS_jobs > 0)
    options.worker_count = static_cast<size_t>(FLAGS_jobs);

  using mode = toolchains::import_mode;
  if (FLAGS_imports != "run" && FLAGS_imports != "skip" && FLAGS_imports != "check") {
    std::cerr << "--imports must be run, skip or check\n";
    return 1;
  }
  options.imports.mode = FLAGS_imports == "run" ? mode::run : FLAGS_imports == "skip" ? mode::skip : mode::check;
  options.imports.force = FLAGS_force_imports;
  options.imports.overwrite_edits = FLAGS_overwrite_edits;
  options.imports.python = FLAGS_python;
  if (!FLAGS_project_dir.empty())
    options.imports.project_dir = std::filesystem::absolute(FLAGS_project_dir);
  // The project's external "folders" bake with its own assets.
  bdg::genie::source_tree sources;
  try {
    sources = bdg::genie::read_source_tree(options.assets_dir, options.imports.project_dir);
  } catch (const std::exception& e) {
    std::cerr << "[genie-asset-processor] " << e.what() << "\n";
    return 1;
  }
  options.folders = sources.folders();
  if (!FLAGS_only_meta.empty())
    options.only_meta = sources.resolve(FLAGS_only_meta);
  options.imports.importers_dir = FLAGS_importers_dir.empty()
      ? toolchains::find_importers_dir(program_dir(argv[0]))
      : std::filesystem::absolute(FLAGS_importers_dir);
  // Flushed by line: an import can take minutes, and the editor shows these.
  options.imports.log = [](const std::string& line) {
    std::cout << "[genie-asset-processor] | " << line << std::endl;
  };

  toolchains::asset_processor processor(std::move(options), registry);
  auto results = processor.run();

  int baked = 0, up_to_date = 0, failed = 0, waiting = 0, imported = 0, imports = 0;
  for (const auto& r : results) {
    for (const auto& warning : r.warnings)
      std::cout << "[genie-asset-processor] warning: " << warning << "\n";
    if (r.is_import) {
      ++imports;
      if (r.success) {
        imported += r.processed;
        if (r.processed)
          std::cout << "[genie-asset-processor] imported " << r.meta_path.string() << "\n";
        continue;
      }
    }
    if (!r.success) {
      ++failed;
      std::cerr << "[genie-asset-processor] FAILED " << r.meta_path.string()
                << ": " << r.error << "\n";
    } else if (r.waiting) {
      ++waiting;
    } else if (r.processed) {
      ++baked;
      std::cout << "[genie-asset-processor] baked " << r.meta_path.string()
                << "\n";
    } else {
      ++up_to_date;
    }
  }

  std::cout << "[genie-asset-processor] " << baked << " baked, " << up_to_date
            << " up-to-date, " << failed << " failed (" << results.size() - static_cast<size_t>(imports)
            << " total)\n";
  if (waiting)
    std::cout << "[genie-asset-processor] " << waiting << " waiting for an import\n";
  if (imports)
    std::cout << "[genie-asset-processor] " << imported << " of " << imports << " imports run\n";

  return failed == 0 ? 0 : 1;
}
