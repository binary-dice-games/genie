// MIT License © 2026 Binary Dice Games
/**
 * @file file_commands.hpp
 * @brief Undoable writes of project source files (scripts, `genie.project`,
 *        the project guide), used by the MCP tools (spec/22_mcp_server).
 */
#pragma once

#include "src/editor/editor_command.hpp"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace bdg::genie {

/// @brief One file's text before and after; nullopt: the file does not exist.
struct file_change {
  std::filesystem::path file;
  std::optional<std::string> before;
  std::optional<std::string> after;
};

/// @brief The text of @p file, or nullopt if it cannot be read.
std::optional<std::string> read_text_file(const std::filesystem::path& file);

/**
 * @brief Writes (or deletes) a set of files; undo restores them. Failures are
 *        logged, like a failed rebake.
 */
class write_files_command : public editor_command {
 public:
  /// @param applied  Run after each write or restore, e.g. to rebake.
  write_files_command(std::vector<file_change> changes, std::string label, std::function<void(context&)> applied = {});

  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override { return label_text_; }
  history_kind kind() const override { return history_kind::property; }

 private:
  void apply(context& ctx, bool forward);
  std::vector<file_change> changes_;
  std::string label_text_;
  std::function<void(context&)> applied_;
};

} // namespace bdg::genie
