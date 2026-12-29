// MIT License © 2026 Binary Dice Games
/// @file cursor_manager.cpp
#include "src/input/cursor_manager.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/scripting/script_attributes.hpp"

namespace bdg::genie {

using namespace bdg::bison;

cursor_manager_ptr cursor_manager::instantiate(std::shared_ptr<asset_manager> assets) {
  auto mgr = std::make_shared<cursor_manager>(dynamic::instantiate("genie"_key, "__GenieCursorManager"_key));
  mgr->assets_ = std::move(assets);
  return mgr;
}

cursor_manager::cursor_manager(dynamic&& base) : dynamic(std::move(base)) {}

void cursor_manager::set_cursor(const std::string& path) {
  if (path.empty()) {
    reset_cursor();
    return;
  }
  if (path == cursor())
    return;
  // Outside the lock: it may throw, and it takes the manager's own locks.
  auto asset = std::dynamic_pointer_cast<cursor_asset>(assets_->load(path, "CursorAsset"_key));
  std::lock_guard lock(mtx_);
  path_ = path;
  asset_ = std::move(asset);
  waiting_ = true;
}

void cursor_manager::reset_cursor() {
  std::lock_guard lock(mtx_);
  path_.clear();
  asset_.reset();
  shown_.reset();
  waiting_ = false;
}

std::string cursor_manager::cursor() const {
  std::lock_guard lock(mtx_);
  return path_;
}

void cursor_manager::set_visible(bool visible) {
  std::lock_guard lock(mtx_);
  visible_ = visible;
}

bool cursor_manager::visible() const {
  std::lock_guard lock(mtx_);
  return visible_;
}

void cursor_manager::reset() {
  reset_cursor();
  set_visible(true);
}

cursor_image cursor_manager::image(clock::time_point now) {
  std::lock_guard lock(mtx_);
  if (asset_) {
    // Read every frame: a rebaked cursor replaces the asset's content.
    if (auto data = asset_->data()) {
      shown_ = std::move(data);
      if (waiting_)
        started_ = now; // the first frame it shows starts its animation
      waiting_ = false;
    }
  }
  cursor_image out;
  out.data = shown_;
  out.visible = visible_;
  if (shown_)
    out.frame = shown_->frame_at(waiting_ ? 0.0 : std::chrono::duration<double>(now - started_).count());
  return out;
}

void register_cursor_manager() {
  auto proto = dynamic_ptr{"__GenieCursorManager"_rkey, {}};
  const auto self_of = [](dynamic& self) -> cursor_manager& { return static_cast<cursor_manager&>(self); };
  proto->addMethod("set_cursor"_rkey,
      method{[self_of](dynamic& self, const dynamic& p) -> dynamic {
               self_of(self).set_cursor(p.get_as<std::string>("path"_key, std::string{}));
               return dynamic{};
             },
          attr<DisplayName>("set_cursor"), attr<Scriptable>(), attr<ScriptArgs>(std::vector<std::string>{"path:str"}),
          attr<Description>("Show a .cursor asset as the mouse cursor over the game. Params: \"path\" (string; empty: "
                            "the system's cursor).")});
  proto->addMethod("cursor"_rkey,
      method{[self_of](dynamic& self, const dynamic&) -> dynamic {
               dynamic result;
               result["value"_key] = self_of(self).cursor();
               return result;
             },
          attr<DisplayName>("cursor"), attr<Scriptable>(),
          attr<Description>("Path of the cursor in use, empty for the system's.")});
  proto->addMethod("set_visible"_rkey,
      method{[self_of](dynamic& self, const dynamic& p) -> dynamic {
               self_of(self).set_visible(p.get_as<bool>("visible"_key, true));
               return dynamic{};
             },
          attr<DisplayName>("set_visible"), attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"visible:bool"}),
          attr<Description>("Hide or show the mouse cursor over the game. Params: \"visible\" (bool).")});
  proto->addMethod("visible"_rkey,
      method{[self_of](dynamic& self, const dynamic&) -> dynamic {
               dynamic result;
               result["value"_key] = self_of(self).visible();
               return result;
             },
          attr<DisplayName>("visible"), attr<Scriptable>(),
          attr<Description>("Whether the mouse cursor shows over the game.")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Cursor Manager"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("The mouse cursor the game shows (spec/12_input, \"Mouse cursors\")."));
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
