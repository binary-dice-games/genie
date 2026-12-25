// MIT License © 2026 Binary Dice Games
/// @file asset_preview_settings.cpp
#include "src/editor/asset_preview_settings.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/logging/genie_log.hpp"
#include "src/server/genie_context.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <iterator>

namespace bdg::genie {

using nlohmann::json;

namespace {

/// @brief A number or an array of numbers as floats; empty if it is neither.
std::vector<float> numbers(const json& value) {
  if (value.is_number())
    return {value.get<float>()};
  std::vector<float> out;
  if (value.is_array())
    for (const json& v : value) {
      if (!v.is_number())
        return {};
      out.push_back(v.get<float>());
    }
  return out;
}

} // namespace

void asset_preview_settings::merge(const asset_preview_settings& over) {
  for (const auto& [name, value] : over.params)
    params[name] = value;
  for (const auto& [name, path] : over.textures)
    textures[name] = path;
  if (over.frames)
    frames = over.frames;
  if (over.camera_velocity.x != 0.0f || over.camera_velocity.y != 0.0f)
    camera_velocity = over.camera_velocity;
  if (!over.image.empty())
    image = over.image;
}

void asset_preview_settings::keep_declared(const std::map<std::string, int>& sizes,
    const std::vector<std::string>& declared, const std::string& path) {
  std::erase_if(params, [&](const auto& entry) {
    const auto it = sizes.find(entry.first);
    if (it != sizes.end() && static_cast<int>(entry.second.size()) == it->second)
      return false;
    log_warning(kLogAssets, path + ": \"preview\" parameter \"" + entry.first + "\" is " +
                                (it == sizes.end() ? "not declared" : "of the wrong size"));
    return true;
  });
  std::erase_if(textures, [&](const auto& entry) {
    if (std::find(declared.begin(), declared.end(), entry.first) != declared.end())
      return false;
    log_warning(kLogAssets, path + ": \"preview\" texture \"" + entry.first + "\" is not declared");
    return true;
  });
}

asset_preview_settings parse_asset_preview(const std::string& meta_json, const std::string& label) {
  asset_preview_settings out;
  const json meta = json::parse(meta_json, nullptr, /*allow_exceptions=*/false);
  if (!meta.is_object() || !meta.contains("preview"))
    return out;
  const json& preview = meta["preview"];
  auto reject = [&label](const std::string& what) {
    log_warning(kLogAssets, label + ": \"preview\" " + what + " is ignored");
  };
  if (!preview.is_object()) {
    reject("(not an object)");
    return out;
  }
  for (const auto& [key, value] : preview.items()) {
    if (key == "params" && value.is_object()) {
      for (const auto& [name, v] : value.items()) {
        if (auto floats = numbers(v); !floats.empty())
          out.params[name] = std::move(floats);
        else
          reject("parameter \"" + name + "\" (not numbers)");
      }
    } else if (key == "textures" && value.is_object()) {
      for (const auto& [name, v] : value.items()) {
        if (v.is_string())
          out.textures[name] = v.get<std::string>();
        else
          reject("texture \"" + name + "\" (not a path)");
      }
    } else if (key == "frames" && value.is_number()) {
      out.frames = static_cast<int>(std::clamp(value.get<double>(), 1.0, static_cast<double>(asset_preview_settings::kMaxFrames)));
    } else if (const auto v = numbers(value); key == "camera_velocity" && v.size() == 2) {
      out.camera_velocity = {v[0], v[1]};
    } else if (key == "image" && value.is_string()) {
      out.image = value.get<std::string>();
    } else {
      reject("\"" + key + "\"");
    }
  }
  return out;
}

std::filesystem::path asset_preview_meta(const context& gs, const std::string& path) {
  if (!gs.asset_manager || gs.asset_manager->source_dir().empty())
    return {};
  return (std::filesystem::path(gs.asset_manager->source_dir()) / path).replace_extension(".meta");
}

asset_preview_settings read_asset_preview(const context& gs, const std::string& path, const std::string& base) {
  asset_preview_settings out;
  for (const std::string& asset : {base, path}) {
    if (asset.empty())
      continue;
    const std::filesystem::path meta = asset_preview_meta(gs, asset);
    if (meta.empty())
      continue;
    std::ifstream in(meta, std::ios::binary);
    if (in)
      out.merge(parse_asset_preview({std::istreambuf_iterator<char>(in), {}}, asset));
  }
  return out;
}

} // namespace bdg::genie
