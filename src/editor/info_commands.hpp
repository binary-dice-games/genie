// MIT License © 2026 Binary Dice Games
/**
 * @file info_commands.hpp
 * @brief Undoable write of an asset's `.info` sidecar
 *        (spec/31_agent_metadata/DESIGN.md section 6.2).
 */
#pragma once

#include "src/editor/editor_command.hpp"

#include <filesystem>
#include <optional>
#include <string>

namespace bdg::genie {

/// @brief Replaces the contents of one sidecar file. Undo restores the exact
///        previous bytes, or deletes a file the command created.
class set_asset_info_command : public editor_command {
 public:
  /// Event channel: a sidecar was written, undone or removed.
  static constexpr bison::key_t kInfoChannel{"on_asset_info_changed"};

  /// @param file     The sidecar path (see `metadata::resolve_info_path`).
  /// @param new_text New file contents; an empty string removes the file.
  /// @param label    The asset address shown in the history label.
  set_asset_info_command(std::filesystem::path file, std::string new_text, std::string label);

  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override { return "Describe \"" + label_text_ + "\""; }
  history_kind kind() const override { return history_kind::property; }
  bool try_merge(editor_command& next) override;

 private:
  void write(context& ctx, const std::optional<std::string>& text);
  std::filesystem::path file_;
  std::string new_text_;
  std::string label_text_;
  std::optional<std::string> previous_; ///< nullopt: the file did not exist.
  bool captured_ = false;
};

} // namespace bdg::genie
