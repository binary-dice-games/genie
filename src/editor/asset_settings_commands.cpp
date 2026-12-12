// MIT License © 2026 Binary Dice Games
/// @file asset_settings_commands.cpp
#include "src/editor/asset_settings_commands.hpp"
#include "src/packaging/vfs.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/baked/baked_postfx.hpp"
#include "src/logging/genie_log.hpp"
#include "src/server/genie_context.hpp"

#include <cstdlib>
#include <fstream>
#include <iterator>

namespace bdg::genie {

namespace fs = std::filesystem;
using ojson = nlohmann::ordered_json;

namespace {

std::string read_text(const fs::path& file) {
  std::ifstream in(file, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

/// Adds the change turning @p file into @p doc.
void add_change(std::vector<set_asset_files_command::change>& out, const fs::path& file, const ojson& doc) {
  out.push_back({file, doc.dump(2) + "\n", read_text(file)});
}

/// The source JSON an effect's values live in: a preset's `.preset.json`,
/// else the `.meta` itself.
fs::path effect_source(const fs::path& meta, bool preset) {
  if (meta.empty() || !preset)
    return meta;
  auto doc = read_json_file(meta);
  if (!doc || !doc->contains("sources"))
    return {};
  for (const auto& s : (*doc)["sources"])
    if (s.value("role", std::string{}) == "preset")
      return meta.parent_path() / s.value("path", std::string{});
  return {};
}

/// Sets @p field of the entry called @p name in array @p list.
bool set_in_list(ojson& doc, const char* list, const std::string& name, const char* field, const ojson& value) {
  if (!doc.contains(list))
    return false;
  for (auto& entry : doc[list])
    if (entry.value("name", std::string{}) == name) {
      entry[field] = value;
      return true;
    }
  return false;
}

/// Applies an effect value edit to the decoded manifest @p m: a preset's
/// override map, else the declaration's default.
bool apply_to_manifest(baked::postfx_data& m, const std::string& name, const char* list, const ojson& value) {
  if (std::string{list} == "params") {
    std::vector<float> v = value.get<std::vector<float>>();
    if (m.is_preset()) {
      m.param_values[name] = v;
      return true;
    }
    for (auto& p : m.params)
      if (p.name == name) {
        v.resize(static_cast<size_t>(p.component_count), 0.0f);
        p.default_value = v;
        return true;
      }
    return false;
  }
  if (m.is_preset()) {
    m.texture_values[name] = value.get<std::string>();
    return true;
  }
  for (auto& t : m.textures)
    if (t.name == name) {
      t.default_path = value.get<std::string>();
      return true;
    }
  return false;
}

std::unique_ptr<editor_command> make_effect_command(context& ctx, const std::string& path, const std::string& name,
    const char* list, const char* field, const char* preset_map, const ojson& value) {
  const asset_files files = find_asset_files(ctx, path);
  if (files.baked.empty())
    return nullptr;
  baked::postfx_data manifest;
  const std::string baked_bytes = read_text(files.baked);
  try {
    manifest = baked::decode_postfx(reinterpret_cast<const uint8_t*>(baked_bytes.data()), baked_bytes.size());
  } catch (const std::exception& e) {
    log_error(kLogAssets, files.baked.string() + ": " + e.what());
    return nullptr;
  }
  const bool preset = manifest.is_preset();
  // The source (a preset's .preset.json, else the .meta) is the authority;
  // the baked manifest is re-encoded with the same change, which is what a
  // rebake would write, without recompiling the effect's shaders.
  const fs::path source = effect_source(files.meta, preset);
  std::vector<set_asset_files_command::change> changes;
  if (!apply_to_manifest(manifest, name, list, value))
    return nullptr;
  const auto bytes = baked::encode_postfx(manifest);
  changes.push_back({files.baked, std::string(bytes.begin(), bytes.end()), baked_bytes});
  if (!source.empty()) {
    auto doc = read_json_file(source);
    if (!doc)
      return nullptr;
    if (preset)
      (*doc)[preset_map][name] = value;
    else if (!set_in_list(*doc, list, name, field, value))
      return nullptr;
    add_change(changes, source, *doc);
  }
  return std::make_unique<set_asset_files_command>(path, name, std::move(changes), files.baked, fs::path{});
}

} // namespace

std::optional<ojson> read_json_file(const fs::path& file) {
  const std::string text = read_text(file);
  if (text.empty())
    return std::nullopt;
  ojson doc = ojson::parse(text, nullptr, /*allow_exceptions=*/false);
  if (!doc.is_object())
    return std::nullopt;
  return doc;
}

asset_files find_asset_files(context& ctx, const std::string& path) {
  asset_files out;
  if (!ctx.asset_manager)
    return out;
  const std::string rel = path.substr(0, path.find('#'));
  const fs::path baked = ctx.asset_manager->file_path(rel);
  std::error_code ec;
  if (baked.empty() || !fs::is_regular_file(baked, ec))
    return out;
  out.baked = baked;
  if (!ctx.asset_manager->source_dir().empty()) {
    const fs::path r{rel};
    const std::string name = r.filename().string();
    const fs::path meta =
        ctx.asset_manager->source_dir() / r.parent_path() / (name.substr(0, name.find('.')) + ".meta");
    if (fs::is_regular_file(meta, ec))
      out.meta = meta;
  }
  return out;
}

set_asset_files_command::set_asset_files_command(std::string asset, std::string setting, std::vector<change> changes,
    fs::path reload, fs::path rebake_meta)
    : asset_(std::move(asset)),
      setting_(std::move(setting)),
      changes_(std::move(changes)),
      reload_(std::move(reload)),
      rebake_meta_(std::move(rebake_meta)) {}

void set_asset_files_command::redo(context& ctx) {
  apply(ctx, true);
}

void set_asset_files_command::undo(context& ctx) {
  apply(ctx, false);
}

void set_asset_files_command::apply(context& ctx, bool forward) {
  for (const change& c : changes_) {
    std::ofstream out(c.file, std::ios::binary | std::ios::trunc);
    out << (forward ? c.text : c.previous);
    if (!out)
      log_error(kLogAssets, "cannot write " + c.file.string());
  }
  if (!ctx.asset_manager)
    return;
  if (rebake_meta_.empty()) {
    ctx.asset_manager->reload(reload_);
    return;
  }
  const fs::path processor = ctx.asset_manager->processor_path();
  if (processor.empty()) {
    log_warning(kLogAssets, "saved " + rebake_meta_.string() + "; rebuild assets to apply it");
    return;
  }
  const fs::path source = ctx.asset_manager->source_dir();
  std::string cmd = "\"" + processor.string() + "\" --assets_dir=\"" + source.string() + "\" --output_dir=\"" +
      ctx.resource_dir.string() + "\" --force --only_meta=\"" +
      rebake_meta_.lexically_relative(source).generic_string() + "\"";
#ifdef _WIN32
  cmd = "\"" + cmd + "\""; // cmd.exe strips one outer quote pair
#endif
  if (std::system(cmd.c_str()) != 0)
    log_error(kLogAssets, "asset bake failed for " + asset_);
  ctx.asset_manager->reload_all();
}

bool set_asset_files_command::try_merge(editor_command& next) {
  auto* other = dynamic_cast<set_asset_files_command*>(&next);
  if (!other || other->asset_ != asset_ || other->setting_ != setting_ || other->changes_.size() != changes_.size())
    return false;
  for (size_t i = 0; i < changes_.size(); ++i)
    changes_[i].text = other->changes_[i].text;
  label_ = other->label();
  return true;
}

std::unique_ptr<editor_command> make_effect_param_command(
    context& ctx, const std::string& path, const std::string& name, const std::vector<float>& values) {
  return make_effect_command(ctx, path, name, "params", "default_value", "param_values", ojson(values));
}

std::unique_ptr<editor_command> make_effect_texture_command(
    context& ctx, const std::string& path, const std::string& name, const std::string& texture) {
  return make_effect_command(ctx, path, name, "textures", "default", "texture_values", ojson(texture));
}

std::unique_ptr<editor_command> make_meta_setting_command(
    context& ctx, const std::string& path, const std::string& key, const ojson& value, bool shader_param) {
  const asset_files files = find_asset_files(ctx, path);
  if (files.meta.empty())
    return nullptr;
  auto doc = read_json_file(files.meta);
  if (!doc)
    return nullptr;
  if (!shader_param)
    (*doc)[key] = value;
  else if (!set_in_list(*doc, "shader_params", key, "default_value", value))
    return nullptr;
  std::vector<set_asset_files_command::change> changes;
  add_change(changes, files.meta, *doc);
  return std::make_unique<set_asset_files_command>(path, key, std::move(changes), files.baked, files.meta);
}

} // namespace bdg::genie
