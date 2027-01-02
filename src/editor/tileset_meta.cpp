// MIT License © 2026 Binary Dice Games
/// @file tileset_meta.cpp
#include "src/editor/tileset_meta.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/editor/asset_settings_commands.hpp"
#include "src/logging/genie_log.hpp"
#include "src/toolchains/tileset_definition_toolchain.hpp"
#include "src/server/genie_context.hpp"

#include <cmath>
#include <fstream>
#include <map>
#include <iterator>

namespace bdg::genie {

namespace tileset_meta {

namespace {

/// @brief @p v rounded to 1/10000 so `0.3f` is written as `0.3`.
double rounded(float v) {
  return std::round(static_cast<double>(v) * 10000.0) / 10000.0;
}

} // namespace

bool is_editable(const ojson& meta) {
  return meta.is_object() && meta.value("toolchain", std::string{}) == "tileset";
}

ojson to_json(const tile_property_value& value) {
  struct visitor {
    ojson operator()(bool v) const { return v; }
    ojson operator()(int32_t v) const { return v; }
    ojson operator()(float v) const { return rounded(v); }
    ojson operator()(const std::string& v) const { return v; }
    ojson operator()(const std::vector<float>& v) const {
      ojson out = ojson::array();
      for (float f : v)
        out.push_back(rounded(f));
      return out;
    }
  };
  return std::visit(visitor{}, value);
}

bool set_tile_property(ojson& meta, const tile_def& tile, const std::string& name,
    const std::optional<tile_property_value>& value) {
  ojson props = ojson::object();
  for (const auto& [key, v] : tile.properties)
    props[key] = to_json(v);
  const bool had = props.contains(name);
  if (value) {
    const ojson json = to_json(*value);
    if (had && props[name] == json)
      return false;
    props[name] = json;
  } else {
    if (!had)
      return false;
    props.erase(name);
  }
  // An override replaces the tile's properties wholesale (the toolchain), so
  // the entry always carries the complete map, empty when all are cleared.
  meta["tiles"][tile.image]["properties"] = std::move(props);
  return true;
}

bool set_tile_weight(ojson& meta, const tile_def& tile, float weight) {
  const double w = rounded(weight);
  if (std::fabs(static_cast<double>(tile.weight) - w) < 1e-6)
    return false;
  meta["tiles"][tile.image]["weight"] = w;
  return true;
}

bool set_group_property(ojson& meta, const tile_group& group, const std::string& name,
    const std::optional<tile_property_value>& value) {
  const char* list = group.kind == tile_group_kind::Terrain ? "terrains"
      : group.kind == tile_group_kind::Stamp ? "stamps" : "buildings";
  if (!meta.contains(list) || !meta[list].is_array())
    return false;
  for (auto& decl : meta[list]) {
    if (decl.value("name", std::string{}) != group.name)
      continue;
    if (value) {
      const ojson json = to_json(*value);
      if (decl.contains("properties") && decl["properties"].contains(name) && decl["properties"][name] == json)
        return false;
      decl["properties"][name] = json;
      return true;
    }
    if (!decl.contains("properties") || !decl["properties"].contains(name))
      return false;
    decl["properties"].erase(name);
    if (decl["properties"].empty())
      decl.erase("properties");
    return true;
  }
  return false;
}

bool apply_edit(tileset_definition& def, const property_edit& e) {
  tile_property_map* props = nullptr;
  tile_def* tile = nullptr;
  if (e.on_group) {
    for (auto& g : def.groups)
      if (g.id == e.id)
        props = &g.properties;
  } else {
    for (auto& t : def.tiles)
      if (t.id == e.id) {
        tile = &t;
        props = &t.properties;
      }
  }
  if (!props)
    return false;
  if (e.name == "weight") {
    if (!tile || !e.value || !std::holds_alternative<float>(*e.value))
      return false;
    const float w = std::get<float>(*e.value);
    if (std::fabs(tile->weight - w) < 1e-6f)
      return false;
    tile->weight = w;
    return true;
  }
  const tile_property_def* schema = nullptr;
  for (const auto& p : def.schema)
    if (p.name == e.name)
      schema = &p;
  if (!schema)
    return false;
  if (!e.value)
    return props->erase(e.name) > 0;
  if (e.value->index() != schema->default_value.index())
    return false;
  auto it = props->find(e.name);
  if (it != props->end() && it->second == *e.value)
    return false;
  (*props)[e.name] = *e.value;
  return true;
}

std::optional<resolved_property> resolve_property(
    const tileset_definition& def, const tile_def& tile, const std::string& name) {
  const tile_property_def* schema = nullptr;
  for (const auto& p : def.schema)
    if (p.name == name)
      schema = &p;
  if (!schema)
    return std::nullopt;
  if (auto it = tile.properties.find(name); it != tile.properties.end())
    return resolved_property{it->second, property_source::Tile};
  int32_t owner = tile.group;
  if (!owner && !tile.corners.empty()) {
    // Majority corner group; ties go to the later group in palette order.
    std::map<int32_t, int> counts;
    for (int32_t c : tile.corners)
      ++counts[c];
    int best_count = -1;
    ptrdiff_t best_index = -1;
    for (const auto& [gid, count] : counts) {
      ptrdiff_t index = -1;
      for (size_t i = 0; i < def.groups.size(); ++i)
        if (def.groups[i].id == gid)
          index = static_cast<ptrdiff_t>(i);
      if (count > best_count || (count == best_count && index > best_index)) {
        best_count = count;
        best_index = index;
        owner = gid;
      }
    }
  }
  for (const auto& g : def.groups)
    if (g.id == owner)
      if (auto it = g.properties.find(name); it != g.properties.end())
        return resolved_property{it->second, property_source::Group};
  return resolved_property{schema->default_value, property_source::Default};
}

bool apply_meta(const ojson& meta, tileset_definition& def, std::string& error) {
  // Patch the serialized definition and parse it back, so the values get the
  // parser's typing and validation, as a rebake does.
  ojson doc = ojson::parse(serialize_tileset(def));
  if (meta.contains("tiles") && meta["tiles"].is_object()) {
    for (const auto& [image, fields] : meta["tiles"].items()) {
      for (auto& tile : doc["tiles"]) {
        if (tile.value("image", std::string{}) != image)
          continue;
        for (const char* key : {"weight", "properties", "frame_rate"})
          if (fields.contains(key))
            tile[key] = fields[key];
      }
    }
  }
  for (const char* list : {"terrains", "stamps", "buildings"}) {
    if (!meta.contains(list) || !meta[list].is_array())
      continue;
    const std::string kind = std::string{list} == "terrains" ? "Terrain" : std::string{list} == "stamps" ? "Stamp" : "Building";
    for (const auto& decl : meta[list]) {
      for (auto& group : doc["groups"]) {
        if (group.value("name", std::string{}) != decl.value("name", std::string{}) ||
            group.value("kind", std::string{}) != kind)
          continue;
        if (decl.contains("properties"))
          group["properties"] = decl["properties"];
        else
          group.erase("properties");
      }
    }
  }
  tileset_definition out;
  if (!parse_tileset(doc.dump(), out, error))
    return false;
  def = std::move(out);
  return true;
}

namespace {

std::string read_all(const std::filesystem::path& file) {
  std::ifstream in(file, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

/// @brief The sandbox directory @p path's baked file is relative to.
std::filesystem::path output_dir_of(context& ctx, const std::string& path) {
  auto dir = ctx.asset_manager->file_path(path);
  const auto rel = std::filesystem::path{path}.lexically_normal();
  for (auto it = rel.begin(); it != rel.end(); ++it)
    dir = dir.parent_path();
  return dir;
}

/// @brief Writes @p def as the tileset's source, rebakes it and reloads the asset.
class definition_command : public editor_command {
 public:
  definition_command(std::string path, std::string setting, tileset_definition before, tileset_definition after)
      : path_(std::move(path)), setting_(std::move(setting)), before_(std::move(before)), after_(std::move(after)) {}

  void redo(context& ctx) override { apply(ctx, after_); }
  void undo(context& ctx) override { apply(ctx, before_); }
  std::string description() const override { return "Set " + setting_ + " of \"" + path_ + "\""; }
  history_kind kind() const override { return history_kind::property; }
  bool try_merge(editor_command& next) override {
    auto* other = dynamic_cast<definition_command*>(&next);
    if (!other || other->path_ != path_ || other->setting_ != setting_)
      return false;
    after_ = other->after_;
    label_ = other->label();
    return true;
  }

 private:
  void apply(context& ctx, const tileset_definition& def) {
    if (!ctx.asset_manager)
      return;
    std::string error;
    if (!toolchains::save_tileset_source(
            def, ctx.asset_manager->sources(), output_dir_of(ctx, path_), path_, error)) {
      log_error(kLogAssets, "tileset " + path_ + ": " + error);
      return;
    }
    ctx.asset_manager->reload(ctx.asset_manager->file_path(path_));
  }

  std::string path_;
  std::string setting_;
  tileset_definition before_;
  tileset_definition after_;
};

} // namespace

source_info classify(context& ctx, const std::string& path) {
  source_info info;
  if (!ctx.asset_manager || ctx.asset_manager->source_dir().empty())
    return info;
  const asset_files files = find_asset_files(ctx, path);
  if (files.baked.empty())
    return info;
  info.meta_file = files.meta;
  if (files.meta.empty()) {
    info.kind = source_kind::Unsourced;
    return info;
  }
  const auto meta = read_json_file(files.meta);
  if (!meta)
    return info;
  if (is_editable(*meta)) {
    info.kind = source_kind::Generated;
  } else if (meta->value("toolchain", std::string{}) == "tileset_definition" && meta->contains("sources")) {
    for (const auto& src : (*meta)["sources"])
      if (src.value("role", std::string{}) == "definition")
        info.json_file = files.meta.parent_path() / src.value("path", std::string{});
    if (!info.json_file.empty())
      info.kind = source_kind::Definition;
  }
  return info;
}

bool load_definition(context& ctx, const std::string& path, const source_info& info, tileset_definition& out,
    std::string& error) {
  if (info.kind == source_kind::Definition)
    return parse_tileset(read_all(info.json_file), out, error);
  auto asset = ctx.asset_manager ? ctx.asset_manager->load(path, bison::key_t{"TilesetAsset"}) : nullptr;
  auto* ts = dynamic_cast<tileset_asset*>(asset.get());
  if (!ts || ts->state() != bison::key_t{"loaded"}) {
    error = "the tileset is not loaded";
    return false;
  }
  out = ts->definition();
  if (info.kind == source_kind::Generated)
    if (auto meta = read_json_file(info.meta_file))
      return apply_meta(*meta, out, error);
  return true;
}

} // namespace tileset_meta

std::unique_ptr<editor_command> make_tileset_definition_command(context& ctx, const std::string& path,
    const std::string& setting, const std::function<bool(tileset_definition& def)>& mutate) {
  const auto info = tileset_meta::classify(ctx, path);
  if (info.kind != tileset_meta::source_kind::Definition && info.kind != tileset_meta::source_kind::Unsourced)
    return nullptr;
  tileset_definition before;
  std::string error;
  if (!tileset_meta::load_definition(ctx, path, info, before, error))
    return nullptr;
  tileset_definition after = before;
  if (!mutate(after) || !validate_tileset(after, error))
    return nullptr;
  return std::make_unique<tileset_meta::definition_command>(path, setting, std::move(before), std::move(after));
}

std::unique_ptr<editor_command> make_tileset_meta_command(context& ctx, const std::string& path,
    const std::string& setting, const std::function<bool(nlohmann::ordered_json& meta)>& mutate) {
  const asset_files files = find_asset_files(ctx, path);
  if (files.meta.empty())
    return nullptr;
  auto doc = read_json_file(files.meta);
  if (!doc || !tileset_meta::is_editable(*doc) || !mutate(*doc))
    return nullptr;
  std::ifstream in(files.meta, std::ios::binary);
  std::string previous{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  std::vector<set_asset_files_command::change> changes{{files.meta, doc->dump(2) + "\n", std::move(previous)}};
  return std::make_unique<set_asset_files_command>(path, setting, std::move(changes), files.baked, files.meta);
}

} // namespace bdg::genie
