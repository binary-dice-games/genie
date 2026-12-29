// MIT License © 2026 Binary Dice Games
/// @file cursor_asset.cpp
#include "src/assets/cursor_asset.hpp"

#include "src/editor/editor_icons.hpp"
#include "src/logging/genie_log.hpp"
#include "src/packaging/vfs.hpp"
#include "src/scripting/script_attributes.hpp"

namespace bdg::genie {

using namespace bdg::bison;

namespace {

/// 64 frames of the largest cursor.
constexpr uint64_t kMaxCursorBytes = 16u << 20;

} // namespace

bool cursor_asset::load_contents(const std::filesystem::path& resolved_path) {
  auto reader = vfs::open(resolved_path);
  if (!reader || reader->size() > kMaxCursorBytes)
    return false;
  std::vector<uint8_t> bytes(static_cast<size_t>(reader->size()));
  if (reader->read(bytes.data(), bytes.size()) != bytes.size())
    return false;
  std::shared_ptr<const baked::cursor_data> next;
  try {
    next = std::make_shared<const baked::cursor_data>(baked::decode_cursor(bytes.data(), bytes.size()));
  } catch (const std::runtime_error& e) {
    log_error(kLogAssets, resolved_path.string() + ": " + e.what());
    return false;
  }
  (*this)["size"_key] = std::vector<float>{static_cast<float>(next->width), static_cast<float>(next->height)};
  (*this)["hotspot"_key] =
      std::vector<float>{static_cast<float>(next->hotspot_x), static_cast<float>(next->hotspot_y)};
  (*this)["frame_count"_key] = static_cast<int32_t>(next->frames.size());
  (*this)["frame_rate"_key] = next->frame_rate;
  (*this)["loop"_key] = next->loop;
  std::lock_guard lock(data_mutex_);
  data_ = std::move(next);
  return true;
}

std::shared_ptr<const baked::cursor_data> cursor_asset::data() const {
  std::lock_guard lock(data_mutex_);
  return data_;
}

void register_cursor_asset() {
  auto proto = dynamic_ptr{"CursorAsset"_rkey, {}};
  proto->addField("path"_rkey,
      field{std::string{""}, attr<DisplayName>("Path"),
          attr<Description>("Resource-relative path of the baked .cursor file."), attr<Category>("Content"),
          attr<Required>()});
  const auto read_only = [&](key_t key, field value, const char* name, const char* help) {
    value.addAttribute(attr<DisplayName>(name));
    value.addAttribute(attr<Description>(help));
    value.addAttribute(attr<Category>("Content"));
    value.addAttribute(attr<ScriptReadOnly>());
    proto->addField(key, std::move(value));
  };
  read_only("size"_rkey, field{std::vector<float>{0.0f, 0.0f}}, "Size", "Width and height in pixels.");
  read_only("hotspot"_rkey, field{std::vector<float>{0.0f, 0.0f}}, "Hotspot",
      "The pixel that points, from the top left corner.");
  read_only("frame_count"_rkey, field{int32_t{0}}, "Frame Count", "More than 1: an animated cursor.");
  read_only("frame_rate"_rkey, field{float{0.0f}}, "Frame Rate", "Frames per second.");
  read_only("loop"_rkey, field{true}, "Loop", "Off: the animation stops at its last frame.");
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Cursor Asset"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("cursor")));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("A mouse cursor: an image or an animation, and the pixel of it that points."));
  dynamic::addClass("genie"_key, std::move(proto), "Asset"_key,
      dynamic::make_factory<cursor_asset>("genie"_key, "CursorAsset"_key));
}

} // namespace bdg::genie
