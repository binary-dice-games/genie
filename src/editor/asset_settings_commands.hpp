// MIT License © 2026 Binary Dice Games
/**
 * @file asset_settings_commands.hpp
 * @brief Undoable edits of an asset's own settings, made from the Inspector
 *        with the asset selected (spec/09_editor/DESIGN.md "Asset settings"):
 *        post-effect parameter defaults, and the `.meta` settings of texture
 *        atlases and shaders.
 */
#pragma once

#include "src/editor/editor_command.hpp"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace bdg::genie {

/// @brief The files behind asset address @p path in the session's project.
struct asset_files {
  std::filesystem::path baked; ///< Under the resource directory.
  std::filesystem::path meta;  ///< Source `.meta`; empty if there is none.
};

/// @brief Resolves @p path ("dir/name.ext" or "x.atlas#image"). `baked` is
///        empty if the project has no such file.
asset_files find_asset_files(context& ctx, const std::string& path);

/// @brief The parsed JSON object in @p file, or `std::nullopt`.
std::optional<nlohmann::ordered_json> read_json_file(const std::filesystem::path& file);

/**
 * @brief Replaces the text of some of an asset's files, then makes the engine
 *        pick them up by reloading @p reload. With a @p rebake_meta nothing is
 *        baked: the asset (baked file @p reload) is listed in
 *        `editor_manager::unbaked_assets()` until the user rebuilds it. Undo
 *        restores the previous text. Consecutive edits of the same setting
 *        merge.
 */
class set_asset_files_command : public editor_command {
 public:
  struct change {
    std::filesystem::path file;
    std::string text;
    std::string previous;
  };

  set_asset_files_command(std::string asset, std::string setting, std::vector<change> changes,
      std::filesystem::path reload, std::filesystem::path rebake_meta);

  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override { return "Set " + setting_ + " of \"" + asset_ + "\""; }
  history_kind kind() const override { return history_kind::property; }
  bool try_merge(editor_command& next) override;

 private:
  void apply(context& ctx, bool forward);
  std::string asset_;
  std::string setting_;
  std::vector<change> changes_;
  std::filesystem::path reload_;
  std::filesystem::path rebake_meta_;
};

/**
 * @brief An edit of post effect @p path's default for parameter @p name (or of
 *        a preset's value for it), written to the source and baked manifest.
 * @return Null if the effect is not editable or the parameter is unknown.
 */
std::unique_ptr<editor_command> make_effect_param_command(
    context& ctx, const std::string& path, const std::string& name, const std::vector<float>& values);

/// @brief `make_effect_param_command()` for texture @p name's asset path.
std::unique_ptr<editor_command> make_effect_texture_command(
    context& ctx, const std::string& path, const std::string& name, const std::string& texture);

/**
 * @brief An edit of `.meta` key @p key (a shader parameter's default when
 *        @p shader_param) of asset @p path; takes effect at the next rebuild.
 * @return Null if the asset has no `.meta`.
 */
std::unique_ptr<editor_command> make_meta_setting_command(context& ctx, const std::string& path,
    const std::string& key, const nlohmann::ordered_json& value, bool shader_param = false);

} // namespace bdg::genie
