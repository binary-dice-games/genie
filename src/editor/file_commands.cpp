// MIT License © 2026 Binary Dice Games
/// @file file_commands.cpp
/// @brief Undoable writes of project source files.
#include "src/editor/file_commands.hpp"

#include "src/logging/genie_log.hpp"

#include <fstream>
#include <iterator>
#include <system_error>

namespace bdg::genie {

namespace fs = std::filesystem;

std::optional<std::string> read_text_file(const fs::path& file) {
  std::ifstream in(file, std::ios::binary);
  if (!in)
    return std::nullopt;
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

write_files_command::write_files_command(
    std::vector<file_change> changes, std::string label, std::function<void(context&)> applied)
    : changes_(std::move(changes)), label_text_(std::move(label)), applied_(std::move(applied)) {}

void write_files_command::redo(context& ctx) {
  apply(ctx, true);
}

void write_files_command::undo(context& ctx) {
  apply(ctx, false);
}

void write_files_command::apply(context& ctx, bool forward) {
  for (const auto& change : changes_) {
    const auto& text = forward ? change.after : change.before;
    std::error_code ec;
    if (!text) {
      fs::remove(change.file, ec);
      continue;
    }
    fs::create_directories(change.file.parent_path(), ec);
    std::ofstream out(change.file, std::ios::binary | std::ios::trunc);
    out << *text;
    if (!out)
      log_error(kLogAssets, "cannot write " + change.file.string());
  }
  if (applied_)
    applied_(ctx);
}

} // namespace bdg::genie
