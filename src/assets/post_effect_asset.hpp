// MIT License © 2026 Binary Dice Games
/**
 * @file post_effect_asset.hpp
 * @brief genie::post_effect_asset -- a post-processing effect, registered as
 *        "PostEffectAsset" in the "genie" bison namespace
 *        (spec/34_post_processing/DESIGN.md section 3.1), plus its
 *        "PostPassDesc"/"PostTextureDesc" records.
 */
#pragma once

#include "src/assets/asset.hpp"
#include "src/render/post_chain.hpp"

#include <memory>
#include <string>

namespace bdg::genie {

class asset_manager;

/// @brief One pass of an effect (a plain data record, mirrors `post::pass_def`).
class post_pass_desc : public bison::cloneable_dynamic<post_pass_desc> {
 public:
  explicit post_pass_desc(bison::dynamic&& base) : cloneable_dynamic(std::move(base)) {}
};

/// @brief One declared texture of an effect (mirrors `post::texture_def`).
class post_texture_desc : public bison::cloneable_dynamic<post_texture_desc> {
 public:
  explicit post_texture_desc(bison::dynamic&& base) : cloneable_dynamic(std::move(base)) {}
};

/**
 * @brief A post-processing effect, loaded from the binary `<name>.postfx`
 *        manifest the `postfx` toolchain writes (spec/34 section 5.3,
 *        spec/40_binary_baked_assets).
 *
 * Fields (registered by `register_post_effect_asset()`), all set by
 * `load_contents()` for reflection, the Inspector and MCP:
 *  - `"display_name"`, `"description"`, `"category"` (`std::string`).
 *  - `"stage"` (`int32_t`, `Scene`/`Final`), `"history"` (`int32_t`, 0-4),
 *    `"feedback"` (`bool`).
 *  - `"params"` (numeric-indexed `"ShaderParamDesc"` children),
 *    `"textures"` (`"PostTextureDesc"`), `"passes"` (`"PostPassDesc"`,
 *    whose `"inputs"` is a comma-separated list, bison having no string
 *    vector field).
 *  - `"base"` (`std::string`): set on a preset; its own passes are then
 *    empty and `resolved_definition()` merges it onto the base effect.
 *
 * The renderer reads the immutable `post::effect_definition` instead of the
 * fields (`definition()`/`resolved_definition()`), which also carries the
 * loaded shader code. `load_contents()` fails (asset state `"failed"`) on a
 * file that is not a current baked `.postfx`, a prelude-version mismatch,
 * an unreadable shader file or any declaration that breaks section 3.1's
 * invariants.
 */
class post_effect_asset : public asset {
 public:
  explicit post_effect_asset(bison::dynamic&& base) : asset(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<post_effect_asset>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  bool load_contents(const std::filesystem::path& resolved_path) override;

  /// @brief This file's own definition (a preset's is null); null until loaded.
  std::shared_ptr<const post::effect_definition> definition() const;

  /// @brief Whether this is a preset (`"base"` set).
  bool is_preset() const;

  /// @brief The base effect's path of a preset, else empty.
  std::string base_path() const;

  /**
   * @brief The effective definition: this effect's own, or for a preset the
   *        base effect's with the preset's values applied. The base is
   *        requested from @p manager on first use (asynchronously); null
   *        until both are loaded, or if the base failed or is itself a
   *        preset (one level of `"base"` only). Render thread.
   */
  std::shared_ptr<const post::effect_definition> resolved_definition(asset_manager& manager);

 private:
  std::shared_ptr<const post::effect_definition> definition_;
  post::preset_values preset_;
  std::string base_;
  std::string preset_display_name_, preset_description_, preset_category_;
  // resolved_definition() cache.
  std::shared_ptr<asset> base_asset_;
  std::shared_ptr<const post::effect_definition> merged_;
  const post::effect_definition* merged_from_ = nullptr;
};

/// @brief Register `"PostPassDesc"`, `"PostTextureDesc"` and
///        `"PostEffectAsset"` (parent `"Asset"`). Safe to call more than once.
void register_post_effect_asset();

} // namespace bdg::genie
