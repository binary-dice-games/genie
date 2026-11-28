// MIT License © 2026 Binary Dice Games
/**
 * @file main.cpp
 * @brief genie-asset-processor -- CLI entry point for genie's build-time
 *        asset baking pipeline (spec/13_asset_toolchains/DESIGN.md): scans a
 *        source-asset tree for `.meta` files, bakes each stale one via its
 *        named toolchain (`src/toolchains/toolchain.hpp`) on a thread pool, and
 *        skips anything already up to date via a persisted cache.
 *
 * Run automatically as part of a normal `cmake --build` (see the top-level
 * `CMakeLists.txt`'s `genie_assets` target); also runnable by hand while
 * iterating on asset content.
 */
#include "src/toolchains/asset_processor.hpp"
#include "src/toolchains/copy_toolchain.hpp"
#include "src/toolchains/font_toolchain.hpp"
#include "src/toolchains/material_toolchain.hpp"
#include "src/toolchains/script_toolchain.hpp"
#include "src/toolchains/shader_toolchain.hpp"
#include "src/toolchains/texture_atlas_toolchain.hpp"
#include "src/toolchains/toolchain_registry.hpp"

#include <gflags/gflags.h>

#include <filesystem>
#include <iostream>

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

int main(int argc, char** argv) {
  gflags::SetUsageMessage(
      "Bakes genie's source assets (--assets_dir) into engine-ready resources (--output_dir).");
  gflags::ParseCommandLineFlags(&argc, &argv, true);

  namespace toolchains = bdg::genie::toolchains;

  toolchains::toolchain_registry registry;
  toolchains::register_shader_toolchain(registry, FLAGS_glslc);
  toolchains::register_texture_atlas_toolchain(registry);
  toolchains::register_material_toolchain(registry);
  toolchains::register_font_toolchain(registry);
  toolchains::register_script_toolchain(registry);
  toolchains::register_copy_toolchain(registry);

  toolchains::asset_processor_options options;
  options.assets_dir = std::filesystem::absolute(FLAGS_assets_dir);
  options.output_dir = std::filesystem::absolute(FLAGS_output_dir);
  options.force = FLAGS_force;
  options.only_dir = FLAGS_only_dir;
  options.only_toolchain = FLAGS_only_toolchain;
  if (!FLAGS_only_meta.empty())
    options.only_meta = options.assets_dir / FLAGS_only_meta;
  if (FLAGS_jobs > 0)
    options.worker_count = static_cast<size_t>(FLAGS_jobs);

  toolchains::asset_processor processor(std::move(options), registry);
  auto results = processor.run();

  int baked = 0, up_to_date = 0, failed = 0;
  for (const auto& r : results) {
    if (!r.success) {
      ++failed;
      std::cerr << "[genie-asset-processor] FAILED " << r.meta_path.string()
                << ": " << r.error << "\n";
    } else if (r.processed) {
      ++baked;
      std::cout << "[genie-asset-processor] baked " << r.meta_path.string()
                << "\n";
    } else {
      ++up_to_date;
    }
  }

  std::cout << "[genie-asset-processor] " << baked << " baked, " << up_to_date
            << " up-to-date, " << failed << " failed (" << results.size()
            << " total)\n";

  return failed == 0 ? 0 : 1;
}
