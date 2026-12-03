// MIT License © 2026 Binary Dice Games
/// @file animation_asset.cpp
#include "src/assets/animation_asset.hpp"

#include "src/editor/editor_icons.hpp"
#include "src/logging/genie_log.hpp"
#include "src/packaging/vfs.hpp"
#include "src/scripting/script_attributes.hpp"

#include <fstream>
#include <sstream>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

constexpr size_t kMaxAnimationBytes = 16u << 20;

std::vector<std::string> split_target(const std::string& text) {
  std::vector<std::string> out;
  std::stringstream stream(text);
  for (std::string part; std::getline(stream, part, '/');)
    out.push_back(part);
  return out;
}

/// @brief Apply @p edit to a copy of the content; publish it if it succeeded.
template <typename Edit>
dynamic edit_asset(dynamic& self, Edit&& edit) {
  auto& asset = static_cast<animation_asset&>(self);
  animation_data data = *asset.data();
  const bool ok = edit(data);
  if (ok)
    asset.set_data(std::move(data));
  dynamic result;
  result["ok"_key] = ok;
  return result;
}

std::string text_param(const dynamic& p, key_t key) {
  return p.get_as<std::string>(key, std::string{});
}

} // namespace

bool animation_asset::load_contents(const std::filesystem::path& resolved_path) {
  auto reader = vfs::open(resolved_path);
  if (!reader || reader->size() > kMaxAnimationBytes)
    return false;
  std::vector<uint8_t> bytes(static_cast<size_t>(reader->size()));
  if (reader->read(bytes.data(), bytes.size()) != bytes.size())
    return false;
  try {
    publish(animation_from_binary(bytes.data(), bytes.size()));
  } catch (const std::runtime_error& e) {
    log_error(kLogAssets, resolved_path.string() + ": " + e.what());
    return false;
  }
  return true;
}

std::shared_ptr<const animation_data> animation_asset::data() const {
  std::lock_guard lock(data_mutex_);
  return data_;
}

void animation_asset::set_data(animation_data data) {
  auto lock = write_lock();
  publish(std::move(data));
}

void animation_asset::publish(animation_data data) {
  auto tree = animation_to_dynamic(data);
  {
    std::lock_guard lock(data_mutex_);
    data_ = std::make_shared<const animation_data>(std::move(data));
  }
  as<dynamic_ptr>("animations"_key) = tree->get_as<dynamic_ptr>("animations"_key, dynamic_ptr{});
  as<int32_t>("revision"_key) = get_as<int32_t>("revision"_key, 0) + 1;
}

int32_t animation_asset::revision() const {
  auto lock = read_lock();
  return get_as<int32_t>("revision"_key, 0);
}

bool save_animation_binary(const animation_data& data, const std::filesystem::path& path) {
  const std::vector<uint8_t> bytes = animation_to_binary(data);
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  return static_cast<bool>(out);
}

void register_animation_asset() {
  register_animation_data_classes();
  auto proto = dynamic_ptr{"AnimationAsset"_rkey, {}};
  proto->addField(
      "path"_rkey,
      field{std::string{""}, attr<DisplayName>("Path"),
          attr<Description>("Resource-relative path of the baked .anim file."), attr<Category>("Content")});
  proto->addField(
      "revision"_rkey,
      field{int32_t{0}, attr<DisplayName>("Revision"), attr<Description>("Bumped on every content change."),
          attr<Category>("Content"), attr<ScriptReadOnly>()});
  proto->addField(
      "animations"_rkey,
      field{dynamic_ptr{key_t{0U}, {}}, attr<DisplayName>("Animations"),
          attr<Description>("The animations: \"count\" and entries \"i0\", \"i1\", ..."), attr<Category>("Content"),
          attr<Hidden>(), attr<ScriptReadOnly>()});

  auto method_of = [&](key_t key, const char* name, const char* help, auto&& fn) {
    proto->addMethod(key, method{fn, attr<DisplayName>(name), attr<Description>(help)});
  };
  method_of("add_animation"_rkey, "add_animation", "Params: \"name\".", [](dynamic& self, const dynamic& p) {
    return edit_asset(self, [&](animation_data& d) { return d.add_clip(text_param(p, "name"_key)); });
  });
  method_of("remove_animation"_rkey, "remove_animation", "Params: \"name\".", [](dynamic& self, const dynamic& p) {
    return edit_asset(self, [&](animation_data& d) { return d.remove_clip(text_param(p, "name"_key)); });
  });
  method_of("rename_animation"_rkey, "rename_animation", "Params: \"name\", \"to\".",
      [](dynamic& self, const dynamic& p) {
        return edit_asset(
            self, [&](animation_data& d) { return d.rename_clip(text_param(p, "name"_key), text_param(p, "to"_key)); });
      });
  method_of("set_key"_rkey, "set_key",
      "Params: \"animation\", \"target\", \"component\", \"field\", \"frame\", \"value\", \"interp\" (optional).",
      [](dynamic& self, const dynamic& p) {
        return edit_asset(self, [&](animation_data& d) {
          const field* value = p.findField("value"_key);
          const auto type = value ? anim_type_of_value(*value) : std::nullopt;
          if (!type)
            return false;
          anim_key key;
          key.frame = p.get_as<int32_t>("frame"_key, 0);
          key.value = *anim_value_from_field(*value, *type);
          if (auto interp = anim_interp_from_name(text_param(p, "interp"_key)))
            key.interp = *interp;
          return d.set_key(text_param(p, "animation"_key), split_target(text_param(p, "target"_key)),
              text_param(p, "component"_key), text_param(p, "field"_key), *type, std::move(key));
        });
      });
  method_of("remove_key"_rkey, "remove_key",
      "Params: \"animation\", \"target\", \"component\", \"field\", \"frame\".",
      [](dynamic& self, const dynamic& p) {
        return edit_asset(self, [&](animation_data& d) {
          return d.remove_key(text_param(p, "animation"_key), split_target(text_param(p, "target"_key)),
              text_param(p, "component"_key), text_param(p, "field"_key), p.get_as<int32_t>("frame"_key, 0));
        });
      });
  method_of("remove_track"_rkey, "remove_track", "Params: \"animation\", \"target\", \"component\", \"field\".",
      [](dynamic& self, const dynamic& p) {
        return edit_asset(self, [&](animation_data& d) {
          return d.remove_track(text_param(p, "animation"_key), split_target(text_param(p, "target"_key)),
              text_param(p, "component"_key), text_param(p, "field"_key));
        });
      });
  method_of("remove_group"_rkey, "remove_group", "Params: \"animation\", \"target\", \"component\".",
      [](dynamic& self, const dynamic& p) {
        return edit_asset(self, [&](animation_data& d) {
          return d.remove_group(text_param(p, "animation"_key), split_target(text_param(p, "target"_key)),
              text_param(p, "component"_key));
        });
      });

  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Animation Asset"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(wish_icon("document")));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Named property animations (spec/37_animation_system)."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Asset"_key,
      dynamic::make_factory<animation_asset>("genie"_key, "AnimationAsset"_key));
}

} // namespace bdg::genie
