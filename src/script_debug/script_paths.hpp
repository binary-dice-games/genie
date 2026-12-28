// MIT License © 2026 Binary Dice Games
/**
 * @file script_paths.hpp
 * @brief genie::project_script_paths -- maps script asset paths to the
 *        files a debugger client opens, and back
 *        (spec/58_script_debugger/DESIGN.md section 4.4).
 *
 * Built only with `GENIE_ENABLE_SCRIPT_DEBUGGER`.
 */
#pragma once

#include "src/source_tree/source_tree.hpp"
#include "src/scripting/script_debugger.hpp"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>

namespace bdg::genie {

/**
 * @brief Maps asset paths to a project's files (DESIGN 4.4): a script's
 *        source under the project's assets folder, else its baked copy,
 *        else a `sourceReference` served from memory.
 */
class project_script_paths : public script_debug_paths {
 public:
  /// @param sources      The project's source assets (may be empty).
  /// @param resource_dir The session's baked resource folder (may be empty).
  /// @param read_source  Returns a script's text by asset path (for
  ///                     sources with no file).
  project_script_paths(
      source_tree sources,
      std::filesystem::path resource_dir,
      std::function<std::optional<std::string>(const std::string&)> read_source);

  /// @brief Client-side project folder (`projectRoot` of attach/launch);
  ///        its `assets/` replaces the engine's in paths sent and received.
  void set_client_root(std::filesystem::path root);

  nlohmann::json to_source(const std::string& asset_path) override;
  std::optional<std::string> to_asset(const nlohmann::json& source) override;
  std::optional<std::string> source_text(int reference) override;

 private:
  std::optional<std::string> relative_to(const std::filesystem::path& root,
                                         const std::string& path) const;

  std::mutex mutex_;
  source_tree sources_;
  std::filesystem::path resource_dir_;
  std::filesystem::path client_assets_;
  std::function<std::optional<std::string>(const std::string&)> read_source_;
  std::map<std::string, int> references_;
  std::map<int, std::string> reference_paths_;
};

} // namespace bdg::genie
