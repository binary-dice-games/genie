// MIT License © 2026 Binary Dice Games
/// @file info_commands.cpp
#include "src/editor/info_commands.hpp"

#include "src/events/event_manager.hpp"
#include "src/server/genie_context.hpp"

#include <fstream>
#include <sstream>

namespace bdg::genie {

namespace fs = std::filesystem;

set_asset_info_command::set_asset_info_command(fs::path file, std::string new_text, std::string label)
    : file_(std::move(file)), new_text_(std::move(new_text)), label_text_(std::move(label)) {}

void set_asset_info_command::write(context& ctx, const std::optional<std::string>& text) {
  if (ctx.event_manager)
    ctx.event_manager->send(kInfoChannel, bison::key_t{0U}, nullptr);
  std::error_code ec;
  if (!text || text->empty()) {
    fs::remove(file_, ec);
    return;
  }
  fs::create_directories(file_.parent_path(), ec);
  const fs::path tmp = file_.string() + ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    out << *text;
  }
  fs::rename(tmp, file_, ec);
  if (ec) {
    fs::remove(file_, ec);
    fs::rename(tmp, file_, ec);
  }
}

void set_asset_info_command::redo(context& ctx) {
  if (!captured_) {
    std::error_code ec;
    if (fs::is_regular_file(file_, ec)) {
      std::ifstream in(file_, std::ios::binary);
      std::stringstream ss;
      ss << in.rdbuf();
      previous_ = ss.str();
    }
    captured_ = true;
  }
  write(ctx, new_text_);
}

bool set_asset_info_command::try_merge(editor_command& next) {
  auto* other = dynamic_cast<set_asset_info_command*>(&next);
  if (!other || other->file_ != file_)
    return false;
  new_text_ = other->new_text_; // the first one keeps what undo restores
  return true;
}

void set_asset_info_command::undo(context& ctx) {
  write(ctx, previous_);
}

} // namespace bdg::genie
