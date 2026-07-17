// MIT License © 2026 Binary Dice Games
/**
 * @file asset.hpp
 * @brief genie::asset -- base class for loadable resources (textures,
 *        materials, ...), registered as "Asset" in the "genie" bison
 *        namespace.
 */
#pragma once

#include "src/bison/bison_object.hpp"

#include <filesystem>
#include <memory>

namespace bdg::genie {

/**
 * @brief Base class for loadable resources.
 *
 * Fields (registered by `register_asset()`):
 *  - `"name"` (`key_t`) -- unique lookup name, assigned by whatever creates
 *    the asset (e.g. `asset_manager::load()` in Step 5).
 *  - `"state"` (`key_t`) -- one of `"unloaded"_key`/`"loading"_key`/
 *    `"loaded"_key`/`"failed"_key`, defaulting to `"unloaded"_key`.
 *
 * Inherits `bison::cloneable_dynamic<asset>` so `clone_ptr()` on a plain
 * `asset` instance preserves its concrete type. Subclasses (`texture_asset`,
 * `material_asset`) provide their own `clone_ptr()` override so cloning
 * preserves *their* concrete type too -- see `bison::cloneable_dynamic`'s
 * doc comment on multi-level hierarchies.
 */
class asset : public bison::cloneable_dynamic<asset> {
 public:
  explicit asset(bison::dynamic&& base) : cloneable_dynamic(std::move(base)) {}

  /**
   * @brief Synchronously load/validate this asset's contents from its
   *        already-resolved, sandbox-checked path.
   *
   * Called by `asset_manager` from a background worker (dispatched via
   * `std::async`) -- never from the thread that called
   * `asset_manager::load()`. Each concrete asset kind implements whatever
   * decode/validation work is appropriate for itself here (`texture_asset`
   * decodes the image via `stb_image`; a future `sound_asset`/
   * `shader_asset`/`mesh_asset` would decode its own format) --
   * `asset_manager` itself has no per-type loading knowledge.
   *
   * @param resolved_path  Absolute, already sandbox-resolved path to load
   *                       from (see `wish::file_service::resolve_path()`).
   * @return `true` if the contents loaded/validated successfully.
   */
  virtual bool load_contents(const std::filesystem::path& resolved_path) {
    return false;
  }
};

/// @brief Convenience alias, mirroring `file_service_ptr`/`style_service_ptr`.
using asset_ptr = std::shared_ptr<asset>;

/**
 * @brief Register `asset` as `"Asset"` in the `"genie"` bison namespace.
 *
 * Safe to call more than once: `bison::dynamic::addClass` returns `false`
 * on a duplicate registration instead of throwing.
 */
void register_asset();

} // namespace bdg::genie
