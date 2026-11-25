// MIT License © 2026 Binary Dice Games
/**
 * @file toolchain_registry.hpp
 * @brief genie::toolchains::toolchain_registry -- name -> `toolchain`
 *        lookup used by `asset_processor` (spec/13_asset_toolchains/DESIGN.md).
 */
#pragma once

#include "src/toolchains/toolchain.hpp"

#include <string>
#include <unordered_map>

namespace bdg::genie::toolchains {

/**
 * @brief Maps a `.meta` file's `"toolchain"` name to the `toolchain`
 *        instance that bakes it.
 *
 * Not internally synchronized: callers register every toolchain up front,
 * single-threaded, before handing the registry to an `asset_processor` --
 * `find()` is only ever called from `asset_processor::run()`'s own
 * single-threaded scanning loop, never concurrently from its thread pool
 * (the thread pool only calls `toolchain::process()`, which is itself
 * required to be concurrency-safe -- see `toolchain`'s doc comment), so a
 * plain `std::unordered_map` needs no lock of its own here.
 */
class toolchain_registry {
 public:
  /// @brief Registers @p tc under `tc->name()`, replacing any previous
  ///        registration of the same name.
  void register_toolchain(toolchain_ptr tc);

  /// @brief Look up a previously registered toolchain by name.
  /// @return The registered `toolchain`, or `nullptr` if @p name was never
  ///         registered.
  toolchain_ptr find(const std::string& name) const;

 private:
  std::unordered_map<std::string, toolchain_ptr> toolchains_;
};

} // namespace bdg::genie::toolchains
