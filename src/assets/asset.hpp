// MIT License © 2026 Binary Dice Games
/**
 * @file asset.hpp
 * @brief genie::asset -- base class for loadable resources (textures,
 *        materials, ...), registered as "Asset" in the "genie" bison
 *        namespace.
 */
#pragma once

#include "src/bison/bison_object.hpp"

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
};

/**
 * @brief Register `asset` as `"Asset"` in the `"genie"` bison namespace.
 *
 * Safe to call more than once: `bison::dynamic::addClass` returns `false`
 * on a duplicate registration instead of throwing.
 */
void register_asset();

} // namespace bdg::genie
