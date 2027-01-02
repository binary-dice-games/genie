// MIT License © 2026 Binary Dice Games
/// @file tileset_toolchain.cpp
#include "src/toolchains/tileset_toolchain.hpp"

#include "src/toolchains/asset_meta.hpp"
#include "src/toolchains/atlas_naming.hpp"
#include "src/toolchains/slice_grid.hpp"
#include "src/toolchains/texture_atlas_toolchain.hpp"
#include "src/baked/baked_file.hpp"
#include "src/baked/tileset_definition.hpp"
#include "src/baked/tileset_json.hpp"
#include "src/math/direction_set.hpp"

#include <nlohmann/json.hpp>
#include <stb_image.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>

namespace bdg::genie::toolchains {

namespace {

namespace fs = std::filesystem;
using json = nlohmann::ordered_json;

/// @brief One atlas source image: a still, or an animation shown by its
///        first frame.
struct source_image {
  std::string name;      ///< Atlas image name (first frame when animated).
  std::string animation; ///< `<base>_<anim>`, empty for a still.
  fs::path albedo;
  std::vector<fs::path> frames; ///< Albedo of every frame, this one included.
  int frame = -1;
};

/// Source images by base name (animations of one base: the first by name).
using image_map = std::map<std::string, source_image>;

json read_json(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in)
    throw std::runtime_error("cannot read " + path.string());
  json j = json::parse(in, nullptr, /*allow_exceptions=*/false);
  if (j.is_discarded() || !j.is_object())
    throw std::runtime_error(path.string() + ": invalid JSON");
  return j;
}

image_map scan_images(const fs::path& dir, const atlas_naming& naming) {
  std::map<std::string, std::vector<source_image>> by_base;
  for (const auto& entry : fs::directory_iterator(dir)) {
    if (!entry.is_regular_file())
      continue;
    auto parsed = naming.parse(entry.path().stem().string());
    if (!parsed || parsed->channel != atlas_channel::Albedo)
      continue;
    source_image img;
    img.name = atlas_logical_image_name(*parsed);
    if (!parsed->anim_name.empty())
      img.animation = parsed->base_name + "_" + parsed->anim_name;
    img.albedo = entry.path();
    img.frame = parsed->frame;
    by_base[parsed->base_name].push_back(std::move(img));
  }
  image_map out;
  for (auto& [base, list] : by_base) {
    source_image first = *std::min_element(list.begin(), list.end(), [](const source_image& a, const source_image& b) {
      return std::tie(a.animation, a.frame, a.name) < std::tie(b.animation, b.frame, b.name);
    });
    for (const source_image& img : list)
      if (img.animation == first.animation)
        first.frames.push_back(img.albedo);
    out[base] = std::move(first);
  }
  return out;
}

/// @brief @p name and its numbered variants `<name>-<digits>` that exist,
///        the plain one first, then by number.
std::vector<std::string> variants_of(const image_map& images, const std::string& name) {
  std::vector<std::pair<long, std::string>> found;
  for (const auto& [base, img] : images) {
    if (base == name) {
      found.emplace_back(-1, base);
      continue;
    }
    if (base.size() <= name.size() + 1 || base.compare(0, name.size() + 1, name + "-") != 0)
      continue;
    const std::string suffix = base.substr(name.size() + 1);
    if (suffix.size() <= 6 && std::all_of(suffix.begin(), suffix.end(), [](unsigned char c) { return std::isdigit(c); }))
      found.emplace_back(std::stol(suffix), base);
  }
  std::sort(found.begin(), found.end());
  std::vector<std::string> out;
  for (auto& [number, base] : found)
    out.push_back(std::move(base));
  return out;
}

/// @brief The atlas name a building's @p name stands for: of a still image, an
///        animation or a direction set of either, as the atlas groups them.
/// @return Empty if no image belongs to @p name.
std::string building_image_name(const image_map& images, const std::string& name) {
  for (const auto& [base, img] : images) {
    if (base == name || (img.animation.empty() && base.starts_with(name + "-") && split_direction(base) &&
                            split_direction(base)->first == name)) {
      if (img.animation.empty())
        return name;
      const auto split = split_direction(img.animation);
      return split ? std::string{split->first} : img.animation;
    }
    if (img.animation == name || (split_direction(img.animation) && split_direction(img.animation)->first == name))
      return name;
  }
  return {};
}

void replace_all(std::string& s, const std::string& from, const std::string& to) {
  for (size_t pos = s.find(from); pos != std::string::npos; pos = s.find(from, pos + to.size()))
    s.replace(pos, from.size(), to);
}

/// @brief Builds one tileset document from a parsed `.meta`.
class builder {
 public:
  builder(const json& meta, const json& atlas_meta, image_map images, std::vector<std::string>& warnings)
      : meta_(meta), atlas_meta_(atlas_meta), images_(std::move(images)), warnings_(warnings) {}

  json build() {
    const json grid = meta_.value("grid", json::object());
    if (std::string error; !tileset_json::check_orientation(grid, error))
      throw std::runtime_error(error);
    const std::string atlas = meta_.value("atlas", std::string{});
    if (atlas.empty())
      throw std::runtime_error("\"atlas\" (the baked .atlas path) is required");

    add_terrains();
    add_transitions();
    add_stamps();
    add_buildings();
    add_loose();
    apply_overrides();
    for (const auto& g : groups_)
      if (g.at("kind") == "Terrain" && !used_groups_.count(g.at("id").get<int>()))
        throw std::runtime_error("terrain \"" + g.at("name").get<std::string>() + "\" matches no image");

    json out;
    out["format"] = 1;
    out["atlas"] = atlas;
    out["grid"] = grid;
    out["properties"] = meta_.value("properties", json::array());
    out["groups"] = groups_;
    out["tiles"] = tiles_;
    int max_id = 0;
    for (int id : ids_)
      max_id = std::max(max_id, id);
    out["next_tile_id"] = max_id + 1;
    out["next_group_id"] = static_cast<int>(groups_.size()) + 1;
    return out;
  }

 private:
  /// @brief Appends a group; its id is its 1-based position (terrains,
  ///        stamps, then buildings, in `.meta` order). @return The id.
  int add_group(const json& decl, const char* kind) {
    const std::string name = decl.value("name", std::string{});
    if (name.empty())
      throw std::runtime_error("every terrain, stamp and building needs a \"name\"");
    for (const auto& g : groups_)
      if (g.at("name") == name)
        throw std::runtime_error("duplicate group \"" + name + "\"");
    const int id = static_cast<int>(groups_.size()) + 1;
    json g;
    g["id"] = id;
    g["name"] = name;
    g["kind"] = kind;
    for (const char* key : {"color", "properties"})
      if (decl.contains(key))
        g[key] = decl[key];
    groups_.push_back(std::move(g));
    return id;
  }

  void add_tile(const std::string& key, const std::string& image, const std::string& animation, json fields) {
    const int32_t id = tileset_tile_id(key);
    if (!ids_.insert(id).second)
      throw std::runtime_error("tile id collision on \"" + image + "\": rename the image");
    json t;
    t["id"] = id;
    t["image"] = image;
    if (!animation.empty()) {
      t["animation"] = animation;
      t["frame_rate"] = meta_.value("frame_rate", 8.0);
    }
    t.update(fields);
    if (t.contains("group"))
      used_groups_.insert(t["group"].get<int>());
    tiles_.push_back(std::move(t));
  }

  const source_image& image(const std::string& base) const {
    auto it = images_.find(base);
    if (it == images_.end())
      throw std::runtime_error("no source image \"" + base + "\"");
    return it->second;
  }

  void add_terrains() {
    for (const auto& decl : meta_.value("terrains", json::array())) {
      const int id = add_group(decl, "Terrain");
      const std::string name = decl.at("name");
      terrains_.emplace_back(id, name);
      const bool listed = decl.contains("images");
      const json names = listed ? decl["images"] : json::array({"tile-" + name});
      for (const auto& entry : names) {
        const auto found = variants_of(images_, entry.get<std::string>());
        if (found.empty() && listed)
          throw std::runtime_error("terrain \"" + name + "\": no image \"" + entry.get<std::string>() + "\"");
        for (const auto& base : found) {
          const source_image& img = image(base);
          add_tile(name + "/" + base, img.name, img.animation, {{"group", id}});
        }
      }
    }
  }

  /// Every `{a}`/`{b}`/`{bits}` image name between two terrains. Bit i marks
  /// vertex i as `b`; all zeros / all ones are full tiles of `a` / `b`.
  void add_transitions() {
    const int full = (1 << kTileVertices) - 1;
    std::set<std::string> taken;
    for (const auto& entry : meta_.value("transitions", json::array())) {
      const std::string pattern = entry.get<std::string>();
      size_t added = 0;
      for (const auto& [b, b_name] : terrains_) {
        for (const auto& [a, a_name] : terrains_) {
          if (a == b)
            continue;
          for (int bits = 0; bits <= full; ++bits) {
            std::string base = pattern;
            replace_all(base, "{bits:02}", (bits < 10 ? "0" : "") + std::to_string(bits));
            replace_all(base, "{bits}", std::to_string(bits));
            replace_all(base, "{a}", a_name);
            replace_all(base, "{b}", b_name);
            auto it = images_.find(base);
            if (it == images_.end() || !taken.insert(base).second)
              continue;
            json fields;
            if (bits == 0 || bits == full) {
              fields["group"] = bits == 0 ? a : b;
            } else {
              json corners = json::array();
              for (int i = 0; i < kTileVertices; ++i)
                corners.push_back((bits >> i) & 1 ? b : a);
              fields["corners"] = std::move(corners);
            }
            add_tile("transition/" + base, it->second.name, it->second.animation, std::move(fields));
            ++added;
          }
        }
      }
      if (!added)
        throw std::runtime_error("transition pattern \"" + pattern + "\" matches no image");
    }
  }

  /// @brief The `"slices"` grid of @p base; its cells are 0 wide when unsliced.
  slice_grid grid_of(const std::string& base) const {
    for (const auto& s : atlas_meta_.value("slices", json::array())) {
      if (s.value("image", std::string{}) != base || !s.contains("tile_size"))
        continue;
      const auto pair = [&](const char* key) {
        const auto v = s.value(key, std::vector<int>{0, 0});
        if (v.size() != 2 || v[0] < 0 || v[1] < 0)
          throw std::runtime_error(std::string{"bad slice "} + key + " for \"" + base + "\"");
        return v;
      };
      const auto size = pair("tile_size"), offset = pair("offset"), gap = pair("spacing");
      if (!size[0] || !size[1])
        throw std::runtime_error("bad slice tile_size for \"" + base + "\"");
      return {size[0], size[1], offset[0], offset[1], gap[0], gap[1]};
    }
    return {};
  }

  /// @brief Cuts every frame of @p img into the pieces of @p grid.
  /// @return Per piece, row-major, whether any frame shows something there.
  static std::vector<bool> opaque_pieces(const source_image& img, const std::string& base, const slice_grid& grid,
      int& cols, int& rows) {
    std::vector<bool> opaque;
    for (const fs::path& file : img.frames) {
      int width = 0, height = 0, comp = 0;
      const std::unique_ptr<stbi_uc, void (*)(void*)> pixels{
          stbi_load(file.string().c_str(), &width, &height, &comp, 4), stbi_image_free};
      if (!pixels)
        throw std::runtime_error("cannot decode " + file.string());
      if (!grid.fits(width, height))
        throw std::runtime_error("\"" + base + "\" is not a multiple of its slice tile_size");
      if (opaque.empty()) {
        cols = grid.cols(width);
        rows = grid.rows(height);
        opaque.resize(static_cast<size_t>(cols) * static_cast<size_t>(rows));
      } else if (grid.cols(width) != cols || grid.rows(height) != rows) {
        throw std::runtime_error("\"" + base + "\": animation frames differ in size");
      }
      for (int y = 0; y < rows * grid.h; ++y)
        for (int x = 0; x < cols * grid.w; ++x) {
          const int col = x / grid.w, row = y / grid.h;
          const auto at = static_cast<size_t>(grid.y_of(row) + y % grid.h) * static_cast<size_t>(width) +
              static_cast<size_t>(grid.x_of(col) + x % grid.w);
          if (pixels.get()[at * 4 + 3])
            opaque[static_cast<size_t>(row) * static_cast<size_t>(cols) + static_cast<size_t>(col)] = true;
        }
    }
    return opaque;
  }

  void add_stamps() {
    for (const auto& decl : meta_.value("stamps", json::array())) {
      const int id = add_group(decl, "Stamp");
      const size_t index = static_cast<size_t>(id - 1);
      const std::string name = decl.at("name");
      if (decl.contains("block_depth"))
        throw std::runtime_error("stamp \"" + name +
            "\": \"block_depth\" is no longer supported; make it a building (docs/tilemaps.md)");
      const json names = decl.contains("images") ? decl["images"] : json::array({name});
      const json rows_props = decl.value("row_properties", json::object());
      int cols = 0, rows = 0;
      json variants = json::array();
      for (const auto& entry : names) {
        const auto found = variants_of(images_, entry.get<std::string>());
        if (found.empty())
          throw std::runtime_error("stamp \"" + name + "\": no image \"" + entry.get<std::string>() + "\"");
        for (const auto& base : found)
          add_variant(id, name, base, rows_props, cols, rows, variants);
      }
      json& g = groups_[index];
      g["size"] = {cols, rows};
      g["anchor"] = decl.contains("anchor") ? decl["anchor"] : json::array({0, rows - 1});
      g["variants"] = std::move(variants);
      if (decl.contains("variant_weights"))
        g["variant_weights"] = decl["variant_weights"];
    }
  }

  /// One layout of a stamp: the image itself, or its slices that are not
  /// transparent in every frame.
  void add_variant(int id, const std::string& name, const std::string& base, const json& rows_props, int& cols,
      int& rows, json& variants) {
    const source_image& img = image(base);
    const slice_grid grid = grid_of(base);
    int c = 1, r = 1;
    std::vector<bool> opaque;
    if (grid.w)
      opaque = opaque_pieces(img, base, grid, c, r);
    if (cols && (c != cols || r != rows))
      throw std::runtime_error("stamp \"" + name + "\": variants differ in size");
    cols = c;
    rows = r;
    json layout = json::array();
    for (int row = 0; row < r; ++row) {
      for (int col = 0; col < c; ++col) {
        std::string piece = img.name;
        std::string animation = img.animation;
        if (grid.w) {
          if (!opaque[static_cast<size_t>(row) * static_cast<size_t>(c) + static_cast<size_t>(col)]) {
            layout.push_back(0);
            continue;
          }
          const std::string at = "@" + std::to_string(col) + "," + std::to_string(row);
          piece = base + at;
          if (!animation.empty()) { // <base>@c,r_<anim>_<frame>
            piece += img.name.substr(base.size());
            animation = base + at + animation.substr(base.size());
          }
        }
        json fields{{"group", id}, {"stamp_cell", {col, row}}};
        if (rows_props.contains(std::to_string(row)))
          fields["properties"] = rows_props[std::to_string(row)];
        const std::string key = name + "/" + base + "@" + std::to_string(col) + "," + std::to_string(row);
        add_tile(key, piece, animation, std::move(fields));
        layout.push_back(tileset_tile_id(key));
      }
    }
    variants.push_back(std::move(layout));
  }

  /// Each variant is one tile. Its id follows from the building's name and the
  /// variant's number, so art can come, go and change its name without
  /// orphaning the buildings already placed (spec/75_buildings 3.1).
  void add_buildings() {
    for (const auto& decl : meta_.value("buildings", json::array())) {
      const int id = add_group(decl, "Building");
      const std::string name = decl.at("name");
      json& g = groups_[static_cast<size_t>(id - 1)];
      if (!decl.contains("box"))
        throw std::runtime_error("building \"" + name + "\" needs a \"box\": [width, depth, levels]");
      for (const char* key : {"box", "solid", "shadow", "variant_weights"})
        if (decl.contains(key))
          g[key] = decl[key];
      const auto resolved = [&](const std::string& wanted) {
        const std::string found = building_image_name(images_, wanted);
        if (found.empty())
          warnings_.push_back("building \"" + name + "\": no image \"" + wanted + "\", so it is drawn as blocks");
        return found.empty() ? wanted : found;
      };
      json variants = json::array();
      for (const auto& entry : decl.contains("images") ? decl["images"] : json::array({name})) {
        json fields{{"group", id}};
        std::string base;
        if (entry.is_object()) {
          for (const char* pitch : {"isometric", "top", "side"})
            if (!entry.contains(pitch))
              continue;
            else if (const std::string found = resolved(entry[pitch].get<std::string>()); pitch == std::string{"isometric"})
              base = found;
            else
              fields[std::string{"image_"} + pitch] = found;
        } else {
          base = resolved(entry.get<std::string>());
        }
        fields["frame_rate"] = meta_.value("frame_rate", 8.0);
        const std::string key = "building/" + name + "#" + std::to_string(variants.size());
        add_tile(key, base, {}, std::move(fields));
        variants.push_back(json::array({tileset_tile_id(key)}));
      }
      g["variants"] = std::move(variants);
    }
  }

  /// Tiles of no group, placed only by exact painting.
  void add_loose() {
    for (const auto& entry : meta_.value("loose", json::array())) {
      const std::string wanted = entry.get<std::string>();
      const auto found = variants_of(images_, wanted);
      if (found.empty())
        throw std::runtime_error("\"loose\": no image \"" + wanted + "\"");
      for (const auto& base : found) {
        const source_image& img = image(base);
        add_tile("loose/" + base, img.name, img.animation, json::object());
      }
    }
  }

  /// `"tiles": {<image name>: {weight, properties, frame_rate}}`.
  void apply_overrides() {
    const json overrides = meta_.value("tiles", json::object());
    for (const auto& [name, fields] : overrides.items()) {
      bool matched = false;
      for (auto& t : tiles_) {
        if (t.at("image") != name)
          continue;
        matched = true;
        for (const char* key : {"weight", "properties", "frame_rate"})
          if (fields.contains(key))
            t[key] = fields[key];
      }
      if (!matched)
        throw std::runtime_error("\"tiles\": no tile uses image \"" + name + "\"");
    }
  }

  const json& meta_;
  const json& atlas_meta_;
  image_map images_;
  std::vector<std::string>& warnings_;
  json groups_ = json::array();
  json tiles_ = json::array();
  std::vector<std::pair<int, std::string>> terrains_;
  std::set<int> used_groups_;
  std::set<int32_t> ids_;
};

} // namespace

int32_t tileset_tile_id(const std::string& key) {
  uint32_t h = 2166136261u; // FNV-1a
  for (unsigned char c : key) {
    h ^= c;
    h *= 16777619u;
  }
  return static_cast<int32_t>((h ^ (h >> 23)) & 0x7fffffu) + 1;
}

bool tileset_toolchain::process(
    const toolchain_input& input, std::vector<std::filesystem::path>& outputs, std::string& error) const {
  const auto images = input.sources.find("images");
  const auto atlas = input.sources.find("atlas");
  if (images == input.sources.end() || atlas == input.sources.end()) {
    error = "tileset toolchain requires \"images\" (the atlas's image directory) and \"atlas\" (its .meta) sources";
    return false;
  }
  try {
    if (!fs::is_directory(images->second))
      throw std::runtime_error("\"images\" source must be a directory: " + images->second.string());
    const json meta = read_json(input.meta_path);
    const json atlas_meta = read_json(atlas->second);
    std::string atlas_error;
    const auto atlas_source = parse_asset_meta(atlas->second, atlas_error);
    if (!atlas_source)
      throw std::runtime_error(atlas_error);
    const atlas_naming naming{atlas_source->raw, atlas_source->output_name};
    std::vector<std::string> warnings;
    const json tileset = builder(meta, atlas_meta, scan_images(images->second, naming), warnings).build();
    for (const std::string& warning : warnings)
      std::cerr << input.meta_path.string() << ": warning: " << warning << '\n';
    // The generated document is definition JSON; parsing it applies the
    // same normalization and validation as a hand-written source.
    tileset_definition def;
    std::string parse_error;
    if (!parse_tileset(tileset.dump(), def, parse_error))
      throw std::runtime_error(input.meta_path.string() + ": " + parse_error);
    const auto out = input.output_dir / (input.output_name + ".tileset");
    std::string write_error;
    if (!baked::write_file(out, baked::encode_tileset(def), write_error))
      throw std::runtime_error(write_error);
    outputs.push_back(out);
  } catch (const std::exception& e) {
    error = "tileset toolchain: " + std::string{e.what()};
    return false;
  }
  return true;
}

void register_tileset_toolchain(toolchain_registry& registry) {
  registry.register_toolchain(std::make_shared<tileset_toolchain>());
}

} // namespace bdg::genie::toolchains
