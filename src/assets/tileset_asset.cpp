// MIT License © 2026 Binary Dice Games
/// @file tileset_asset.cpp
#include "src/assets/tileset_asset.hpp"
#include "src/packaging/vfs.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/baked/baked_file.hpp"
#include "src/baked/tileset_json.hpp"
#include "src/logging/genie_log.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/scene/ref_param.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/server/genie_context.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/toolchains/tileset_definition_toolchain.hpp"
#endif // GENIE_PLAYER_ONLY

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <deque>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace bdg::genie {

using namespace bdg::bison;
using namespace tileset_json;

// ── tileset_asset ────────────────────────────────────────────────────────────

dynamic_ptr tileset_asset::clone_ptr() const {
  auto result = std::make_shared<tileset_asset>(dynamic{});
  clone_into(*result);
  result->content_.set(content(*content_));
  return dynamic_ptr{std::static_pointer_cast<dynamic>(result)};
}

bool tileset_asset::load_contents(const std::filesystem::path& resolved_path) {
  auto data = vfs::read_all(resolved_path);
  if (!data)
    return false;
  try {
    publish(baked::decode_tileset(reinterpret_cast<const uint8_t*>(data->data()), data->size()));
  } catch (const std::exception& e) {
    log_error(kLogAssets, resolved_path.string() + ": " + e.what());
    return false;
  }
  sync_fields();
  return true;
}

void tileset_asset::set_definition(tileset_definition def) {
  apply(std::move(def));
}

void tileset_asset::apply(tileset_definition def) {
  std::string error;
  if (!normalize(def, error) || !validate_tileset(def, error))
    throw std::runtime_error("genie::tileset_asset: " + error);
  publish(std::move(def));
  sync_fields();
}

tile_grid tileset_asset::grid() const {
  return tile_grid{definition().grid.tile_size};
}

const tile_def* tileset_asset::content::tile(int32_t id) const {
  auto it = tile_index.find(id);
  return it == tile_index.end() ? nullptr : &def.tiles[it->second];
}

const tile_group* tileset_asset::content::group(int32_t id) const {
  auto it = group_index.find(id);
  return it == group_index.end() ? nullptr : &def.groups[it->second];
}

int32_t tileset_asset::content::index_of_group(int32_t id) const {
  auto it = group_index.find(id);
  return it == group_index.end() ? -1 : static_cast<int32_t>(it->second);
}

const tile_def* tileset_asset::tile(int32_t id) const {
  return content_->tile(id);
}

const tile_group* tileset_asset::group(int32_t id) const {
  return content_->group(id);
}

int32_t tileset_asset::group_index(int32_t id) const {
  return content_->index_of_group(id);
}

const std::vector<tile_candidate>& tileset_asset::candidates(const std::vector<int32_t>& corners) const {
  static const std::vector<tile_candidate> kNone;
  const content& c = *content_;
  auto it = c.candidates.find(corners);
  return it == c.candidates.end() ? kNone : it->second;
}

bool tileset_asset::has_transition(int32_t a, int32_t b) const {
  return a == b || content_->transitions.count({a, b}) != 0;
}

std::vector<int32_t> tileset_asset::transition_path(int32_t a, int32_t b) const {
  if (a == b)
    return {a};
  const auto& transitions = content_->transitions;
  std::unordered_map<int32_t, int32_t> parent{{a, a}};
  std::deque<int32_t> queue{a};
  while (!queue.empty()) {
    int32_t cur = queue.front();
    queue.pop_front();
    // The set is ordered by first element: walk cur's neighbours.
    for (auto it = transitions.lower_bound({cur, INT32_MIN}); it != transitions.end() && it->first == cur; ++it) {
      if (parent.count(it->second))
        continue;
      parent[it->second] = cur;
      if (it->second == b) {
        std::vector<int32_t> path{b};
        for (int32_t n = b; n != a; n = parent[n])
          path.push_back(parent[n]);
        std::reverse(path.begin(), path.end());
        return path;
      }
      queue.push_back(it->second);
    }
  }
  return {};
}

const tile_property_def* tileset_asset::content::property_def(const std::string& name) const {
  for (const auto& p : def.schema)
    if (p.name == name)
      return &p;
  return nullptr;
}

std::optional<tile_property_value> tileset_asset::content::property(int32_t tile_id, const std::string& name) const {
  const tile_property_def* pd = property_def(name);
  if (!pd)
    return std::nullopt;
  const tile_def* t = tile(tile_id);
  if (!t)
    return pd->default_value;
  if (auto it = t->properties.find(name); it != t->properties.end())
    return it->second;
  int32_t owner = t->group;
  if (!owner && !t->corners.empty()) {
    // Majority corner group; ties go to the later group in palette order.
    std::map<int32_t, int> counts;
    for (int32_t c : t->corners)
      ++counts[c];
    int best_count = -1;
    int32_t best_index = -1;
    for (const auto& [gid, count] : counts) {
      int32_t index = index_of_group(gid);
      if (count > best_count || (count == best_count && index > best_index)) {
        best_count = count;
        best_index = index;
        owner = gid;
      }
    }
  }
  if (const tile_group* g = group(owner))
    if (auto it = g->properties.find(name); it != g->properties.end())
      return it->second;
  return pd->default_value;
}

tile_occluder tileset_asset::content::occluder(int32_t tile_id) const {
  auto v = property(tile_id, "occluder");
  return v && std::holds_alternative<std::string>(*v) ? parse_tile_occluder(std::get<std::string>(*v))
                                                      : tile_occluder::None;
}

const tile_property_def* tileset_asset::property_def(const std::string& name) const {
  return content_->property_def(name);
}

std::optional<tile_property_value> tileset_asset::property(int32_t tile_id, const std::string& name) const {
  return content_->property(tile_id, name);
}

tile_occluder tileset_asset::occluder(int32_t tile_id) const {
  return content_->occluder(tile_id);
}

tile_ambient_occluder tileset_asset::ambient_occluder(int32_t tile_id) const {
  auto v = property(tile_id, "ambient_occluder");
  return v && std::holds_alternative<std::string>(*v) ? parse_tile_ambient_occluder(std::get<std::string>(*v))
                                                      : tile_ambient_occluder::Auto;
}

bool tileset_asset::ambient_raised(int32_t tile_id) const {
  const tile_ambient_occluder kind = ambient_occluder(tile_id);
  return kind == tile_ambient_occluder::Full ||
      (kind == tile_ambient_occluder::Auto && occluder(tile_id) == tile_occluder::Full);
}

bool tileset_asset::has_occluders() const {
  return content_->has_occluders;
}

const tileset_asset::tile_images& tileset_asset::images_of(const tile_def& tile, const atlas_asset& atlas) const {
  const content& c = *content_;
  if (images_revision_ != c.revision || images_generation_ != atlas.generation() ||
      images_.size() != c.def.tiles.size()) {
    images_generation_ = atlas.generation();
    images_revision_ = c.revision;
    images_.clear();
    images_.reserve(c.def.tiles.size());
    for (const tile_def& t : c.def.tiles)
      images_.push_back({atlas.image_index(t.image),
          t.animation.empty() ? atlas_sequence{} : atlas.find_animation(t.animation).sequence});
  }
  return images_[static_cast<size_t>(&tile - c.def.tiles.data())];
}

int32_t tileset_asset::image_at(const tile_def& tile, const atlas_asset& atlas, double time_seconds, bool loop) const {
  const tile_images& images = images_of(tile, atlas);
  if (images.frames.count == 0)
    return images.still;
  return images.frames.first + tile_frame_at(tile, images.frames.count, time_seconds, loop);
}

namespace {

/// @brief How far @p image of building @p g reaches past its box in a view of
///        @p pitch, as an offset in cells of the ground.
float picture_margin(const tileset_grid& grid, const tile_group& g, const atlas_image_entry& image, view_pitch pitch) {
  const bool isometric = pitch == view_pitch::isometric;
  const float cells = isometric ? std::sqrt(2.0f) / static_cast<float>(std::max(grid.isometric_width, 1))
                                : 1.0f / std::max(grid.tile_size.x, 1.0f);
  const vec2 size = image.pixel_size * cells;
  const bool centred = image.pivot == vec2{0.5f, 0.5f}; // it has no pivot of its own
  const float w = static_cast<float>(g.box[0]), d = static_cast<float>(g.box[1]), h = static_cast<float>(g.box[2]);
  // From the near corner (isometric), or the middle of the near edge.
  const float side = isometric ? std::min(w, d) * std::sqrt(0.5f) : std::min(w, d) * 0.5f;
  const float wide = centred ? size.x * 0.5f : std::max(image.pivot.x, 1.0f - image.pivot.x) * size.x;
  const float up = (centred ? 1.0f : image.pivot.y) * size.y, down = centred ? 0.0f : (1.0f - image.pivot.y) * size.y;
  const float across = std::max(wide - side, 0.0f);
  const float along = std::max({up - h, down, 0.0f});
  // A screen offset on a ground seen along its diagonal at half its depth.
  return isometric ? (across + 2.0f * along) * std::sqrt(0.5f) : std::max(across, along);
}

} // namespace

void tileset_asset::resolve_pictures(const atlas_asset& atlas) const {
  const content& c = *content_;
  if (pictures_revision_ != c.revision || pictures_generation_ != atlas.generation()) {
    pictures_generation_ = atlas.generation();
    pictures_revision_ = c.revision;
    pictures_.clear();
    pictures_margin_ = 0.0f;
    const auto resolve = [&](const std::string& name, int undirected) {
      building_pictures out;
      out.first.fill(-1);
      if (name.empty())
        return out;
      atlas_handle found = atlas.find_still(name);
      if (!found)
        found = atlas.find_animation(name);
      if (found && found.set >= 0) {
        const baked::atlas_set_record& set = atlas.direction_set(found.set);
        out.count = set.count;
        for (int slot = 0; slot < kDirectionSlots; ++slot)
          if (set.members >> slot & 1)
            out.first[static_cast<size_t>(slot)] = set.first[static_cast<size_t>(slot)];
        out.mirrored = set.mirrored & set.members;
      } else if (found) {
        out.count = found.sequence.count;
        out.first[static_cast<size_t>(undirected)] = found.sequence.first;
      } else {
        // One direction alone forms no set.
        for (int slot = 0; slot < kDirectionSlots; ++slot) {
          const std::string member = name + "-" + std::string{kDirectionNames[static_cast<size_t>(slot)]};
          atlas_handle one = atlas.find_still(member);
          if (!one)
            one = atlas.find_animation(member);
          if (!one || out.count)
            continue;
          out.count = one.sequence.count;
          out.first[static_cast<size_t>(slot)] = one.sequence.first;
        }
      }
      return out;
    };
    constexpr int kDown = 0, kDownLeft = 14;
    for (const tile_group& g : c.def.groups)
      if (g.kind == tile_group_kind::Building)
        for (const auto& variant : g.variants)
          if (const tile_def* t = c.tile(variant[0])) {
            auto& by_pitch = pictures_[t->id];
            const auto of = [&](view_pitch p) -> building_pictures& { return by_pitch[static_cast<size_t>(p)]; };
            of(view_pitch::isometric) = resolve(c.def.grid.isometric_width ? t->image : std::string{}, kDownLeft);
            // An isometric picture without a direction is none of the front.
            of(view_pitch::top) = resolve(t->image_top.empty() ? t->image : t->image_top,
                t->image_top.empty() && c.def.grid.isometric_width ? kDownLeft : kDown);
            of(view_pitch::side) = resolve(t->image_side, kDown);
            for (const view_pitch p : {view_pitch::isometric, view_pitch::top, view_pitch::side})
              for (const int32_t first : of(p).first)
                for (int32_t i = first; first >= 0 && i < first + of(p).count; ++i)
                  pictures_margin_ = std::max(pictures_margin_, picture_margin(c.def.grid, g, atlas.image(i), p));
          }
  }
}

float tileset_asset::building_margin(const atlas_asset& atlas) const {
  resolve_pictures(atlas);
  return pictures_margin_;
}

const tileset_asset::building_pictures& tileset_asset::pictures_of(
    const tile_def& tile, const atlas_asset& atlas, view_pitch pitch) const {
  resolve_pictures(atlas);
  static const building_pictures kNone = [] {
    building_pictures none;
    none.first.fill(-1);
    return none;
  }();
  const auto it = pictures_.find(tile.id);
  return it == pictures_.end() ? kNone : it->second[static_cast<size_t>(pitch)];
}

int32_t tileset_asset::frame_count(const tile_def& tile, const atlas_asset& atlas) const {
  return images_of(tile, atlas).frames.count;
}

int32_t tile_frame_at(const tile_def& tile, int32_t count, double time_seconds, bool loop) {
  const double rate = tile.frame_rate > 0 ? tile.frame_rate : 8.0;
  const auto index = static_cast<int64_t>(std::floor(time_seconds * rate));
  // A negative time (a negative "time_offset") loops backwards from 0.
  return static_cast<int32_t>(loop ? (index % count + count) % count : std::clamp<int64_t>(index, 0, count - 1));
}

tile_collision tileset_asset::collision(int32_t tile_id) const {
  auto v = property(tile_id, "collision");
  return v && std::holds_alternative<std::string>(*v) ? parse_tile_collision(std::get<std::string>(*v))
                                                       : tile_collision::None;
}

std::array<float, 2> tileset_asset::ramp_heights(int32_t tile_id) const {
  auto v = property(tile_id, "ramp_heights");
  if (v && std::holds_alternative<std::vector<float>>(*v)) {
    const auto& h = std::get<std::vector<float>>(*v);
    if (h.size() == 2 && std::isfinite(h[0]) && std::isfinite(h[1]))
      return {std::clamp(h[0], 0.0f, 1.0f), std::clamp(h[1], 0.0f, 1.0f)};
  }
  return {0.0f, 1.0f};
}

std::array<float, 4> tileset_asset::overhang(const atlas_asset* atlas) const {
  std::array<float, 4> out{0, 0, 0, 0};
  if (!atlas || atlas->page_size().x <= 0)
    return out;
  const vec2 page = atlas->page_size();
  for (const auto& t : definition().tiles) {
    const tile_group* g = group(t.group);
    if (g && g->kind == tile_group_kind::Building)
      continue; // no tile of a cell: its map grows by where it stands
    const int32_t image = images_of(t, *atlas).still;
    if (image < 0)
      continue;
    const atlas_image_entry* entry = &atlas->image(image);
    if (entry->diamond)
      continue; // fitted to its cell
    float w = (entry->uv.max.x - entry->uv.min.x) * page.x;
    float h = (entry->uv.max.y - entry->uv.min.y) * page.y;
    float extra_w = std::max(0.0f, w - definition().grid.tile_size.x);
    out[1] = std::max(out[1], std::max(0.0f, h - definition().grid.tile_size.y));  // up
    out[2] = std::max(out[2], extra_w);  // right (anchored bottom-left)
  }
  return out;
}

// ── Editing ──────────────────────────────────────────────────────────────────

int32_t tileset_asset::add_group(const std::string& name, tile_group_kind kind) {
  tileset_definition def = definition();
  tile_group g;
  g.id = def.next_group_id++;
  g.name = name;
  g.kind = kind;
  def.groups.push_back(g);
  apply(std::move(def));
  return g.id;
}

void tileset_asset::remove_group(int32_t id) {
  if (!group(id))
    throw std::runtime_error("genie::tileset_asset: no group " + std::to_string(id));
  tileset_definition def = definition();
  for (const auto& t : def.tiles)
    for (int32_t c : t.corners)
      if (c == id && t.group != id)
        throw std::runtime_error(
            "genie::tileset_asset: group " + std::to_string(id) + " is used by transition tile " + std::to_string(t.id));
  for (auto& t : def.tiles) {
    if (t.group == id) {
      t.group = 0;
      t.corners.clear();
      t.stamp_cell = {0, 0};
    }
  }
  def.groups.erase(std::remove_if(def.groups.begin(), def.groups.end(), [&](const auto& g) { return g.id == id; }),
      def.groups.end());
  apply(std::move(def));
}

void tileset_asset::set_group(int32_t id, tile_group value) {
  tileset_definition def = definition();
  auto it = std::find_if(def.groups.begin(), def.groups.end(), [&](const auto& g) { return g.id == id; });
  if (it == def.groups.end())
    throw std::runtime_error("genie::tileset_asset: no group " + std::to_string(id));
  value.id = id;
  *it = std::move(value);
  apply(std::move(def));
}

int32_t tileset_asset::add_tile(tile_def value) {
  tileset_definition def = definition();
  value.id = def.next_tile_id++;
  if (value.corners.empty())
    if (const tile_group* g = group(value.group); g && g->kind == tile_group_kind::Terrain)
      value.corners.assign(kTileVertices, g->id);
  int32_t id = value.id;
  def.tiles.push_back(std::move(value));
  apply(std::move(def));
  return id;
}

void tileset_asset::remove_tile(int32_t id) {
  if (!tile(id))
    throw std::runtime_error("genie::tileset_asset: no tile " + std::to_string(id));
  tileset_definition def = definition();
  def.tiles.erase(std::remove_if(def.tiles.begin(), def.tiles.end(), [&](const auto& t) { return t.id == id; }),
      def.tiles.end());
  for (auto& g : def.groups)
    for (auto& layout : g.variants)
      std::replace(layout.begin(), layout.end(), id, 0);
  apply(std::move(def));
}

void tileset_asset::set_tile(int32_t id, tile_def value) {
  tileset_definition def = definition();
  auto it = std::find_if(def.tiles.begin(), def.tiles.end(), [&](const auto& t) { return t.id == id; });
  if (it == def.tiles.end())
    throw std::runtime_error("genie::tileset_asset: no tile " + std::to_string(id));
  value.id = id;
  *it = std::move(value);
  apply(std::move(def));
}

int32_t tileset_asset::add_stamp_from_slices(
    const atlas_asset& atlas, const std::string& source, const std::string& name, int32_t into_group) {
  auto pieces = atlas.slices_of(source);
  if (pieces.empty())
    throw std::runtime_error("genie::tileset_asset: the atlas has no slices of \"" + source + "\"");
  const int32_t cols = pieces.front().second.cols;
  const int32_t rows = pieces.front().second.rows;
  tileset_definition def = definition();
  tile_group* g = nullptr;
  if (into_group) {
    auto it = std::find_if(def.groups.begin(), def.groups.end(), [&](const auto& x) { return x.id == into_group; });
    if (it == def.groups.end() || it->kind != tile_group_kind::Stamp)
      throw std::runtime_error("genie::tileset_asset: no stamp group " + std::to_string(into_group));
    if (it->size[0] != cols || it->size[1] != rows)
      throw std::runtime_error("genie::tileset_asset: \"" + source + "\" does not match the stamp's size");
    g = &*it;
  } else {
    tile_group fresh;
    fresh.id = def.next_group_id++;
    fresh.name = name.empty() ? source : name;
    fresh.kind = tile_group_kind::Stamp;
    fresh.size = {cols, rows};
    fresh.anchor = {0, rows - 1};
    def.groups.push_back(std::move(fresh));
    g = &def.groups.back();
  }
  std::vector<int32_t> layout(static_cast<size_t>(cols) * static_cast<size_t>(rows), 0);
  for (const auto& [image, slice] : pieces) {
    tile_def t;
    t.id = def.next_tile_id++;
    t.image = image;
    if (auto entry = atlas.find_image(image); entry && !entry->anim.empty())
      t.animation = entry->anim;
    t.group = g->id;
    t.stamp_cell = {slice.col, slice.row};
    layout[static_cast<size_t>(slice.row) * static_cast<size_t>(cols) + static_cast<size_t>(slice.col)] = t.id;
    def.tiles.push_back(std::move(t));
  }
  if (!g->variant_weights.empty())
    g->variant_weights.push_back(1.0f);
  g->variants.push_back(std::move(layout));
  int32_t id = g->id;
  apply(std::move(def));
  return id;
}

void tileset_asset::add_stamp_variant(int32_t group_id, std::vector<int32_t> layout, float weight) {
  tileset_definition def = definition();
  auto it = std::find_if(def.groups.begin(), def.groups.end(), [&](const auto& g) { return g.id == group_id; });
  if (it == def.groups.end() || it->kind != tile_group_kind::Stamp)
    throw std::runtime_error("genie::tileset_asset: no stamp group " + std::to_string(group_id));
  if (weight != 1.0f && it->variant_weights.empty())
    it->variant_weights.assign(it->variants.size(), 1.0f);
  if (!it->variant_weights.empty())
    it->variant_weights.push_back(weight);
  it->variants.push_back(std::move(layout));
  apply(std::move(def));
}

void tileset_asset::set_property_schema(std::vector<tile_property_def> schema) {
  for (const auto& builtin : builtin_tile_properties()) {
    auto it = std::find_if(schema.begin(), schema.end(), [&](const auto& p) { return p.name == builtin.name; });
    if (it == schema.end())
      throw std::runtime_error("genie::tileset_asset: built-in property \"" + builtin.name + "\" cannot be removed");
    if (it->type != builtin.type)
      throw std::runtime_error("genie::tileset_asset: built-in property \"" + builtin.name + "\" cannot be retyped");
  }
  for (size_t i = 0; i < schema.size(); ++i) {
    if (!value_matches(schema[i].type, schema[i].default_value))
      throw std::runtime_error("genie::tileset_asset: default of \"" + schema[i].name + "\" does not match its type");
    for (size_t j = 0; j < i; ++j)
      if (schema[j].name == schema[i].name)
        throw std::runtime_error("genie::tileset_asset: duplicate property \"" + schema[i].name + "\"");
  }
  tileset_definition def = definition();
  def.schema = std::move(schema);
  auto prune = [&](tile_property_map& props) {
    for (auto it = props.begin(); it != props.end();) {
      auto sit = std::find_if(def.schema.begin(), def.schema.end(), [&](const auto& p) { return p.name == it->first; });
      if (sit == def.schema.end() || !coerce(sit->type, it->second))
        it = props.erase(it);
      else
        ++it;
    }
  };
  for (auto& g : def.groups)
    prune(g.properties);
  for (auto& t : def.tiles)
    prune(t.properties);
  apply(std::move(def));
}

void tileset_asset::set_property(
    bool on_group, int32_t id, const std::string& name, std::optional<tile_property_value> value) {
  const tile_property_def* pd = property_def(name);
  if (!pd)
    throw std::runtime_error("genie::tileset_asset: unknown property \"" + name + "\"");
  if (value) {
    auto c = coerce(pd->type, *value);
    if (!c)
      throw std::runtime_error(
          "genie::tileset_asset: property \"" + name + "\" must be " + property_type_name(pd->type));
    value = c;
  }
  tileset_definition def = definition();
  tile_property_map* props = nullptr;
  if (on_group) {
    auto it = std::find_if(def.groups.begin(), def.groups.end(), [&](const auto& g) { return g.id == id; });
    if (it == def.groups.end())
      throw std::runtime_error("genie::tileset_asset: no group " + std::to_string(id));
    props = &it->properties;
  } else {
    auto it = std::find_if(def.tiles.begin(), def.tiles.end(), [&](const auto& t) { return t.id == id; });
    if (it == def.tiles.end())
      throw std::runtime_error("genie::tileset_asset: no tile " + std::to_string(id));
    props = &it->properties;
  }
  if (value)
    (*props)[name] = *value;
  else
    props->erase(name);
  apply(std::move(def));
}

int32_t tileset_asset::fill_transitions_from_pattern(
    const std::vector<std::string>& images, int32_t a, int32_t b, const std::string& pattern) {
  const tile_group* ga = group(a);
  const tile_group* gb = group(b);
  if (!ga || !gb || ga->kind != tile_group_kind::Terrain || gb->kind != tile_group_kind::Terrain || a == b)
    throw std::runtime_error("genie::tileset_asset: transitions need two different terrain groups");
  const int n = kTileVertices;
  std::set<std::string> available(images.begin(), images.end());
  auto replace_all = [](std::string s, const std::string& from, const std::string& to) {
    for (size_t pos = s.find(from); pos != std::string::npos; pos = s.find(from, pos + to.size()))
      s.replace(pos, from.size(), to);
    return s;
  };
  tileset_definition def = definition();
  int32_t added = 0;
  for (int bits = 1; bits < (1 << n) - 1; ++bits) {
    std::string padded = (bits < 10 ? "0" : "") + std::to_string(bits);
    std::string image = replace_all(pattern, "{bits:02}", padded);
    image = replace_all(image, "{bits}", std::to_string(bits));
    image = replace_all(image, "{a}", ga->name);
    image = replace_all(image, "{b}", gb->name);
    if (!available.count(image))
      continue;
    tile_def t;
    t.image = image;
    for (int i = 0; i < n; ++i)
      t.corners.push_back((bits >> i) & 1 ? b : a);
    bool exists = std::any_of(def.tiles.begin(), def.tiles.end(),
        [&](const auto& x) { return x.image == t.image && x.corners == t.corners; });
    if (exists)
      continue;
    t.id = def.next_tile_id++;
    def.tiles.push_back(std::move(t));
    ++added;
  }
  if (added)
    apply(std::move(def));
  return added;
}

void tileset_asset::save_to(const std::filesystem::path& path) const {
  std::string error;
  if (!baked::write_file(path, baked::encode_tileset(definition()), error))
    throw std::runtime_error("genie::tileset_asset: " + error);
}

// ── Index and field mirror ───────────────────────────────────────────────────

void tileset_asset::publish(tileset_definition def) {
  content c;
  c.def = std::move(def);
  c.revision = content_->revision + 1;
  for (size_t i = 0; i < c.def.groups.size(); ++i)
    c.group_index[c.def.groups[i].id] = i;
  for (size_t i = 0; i < c.def.tiles.size(); ++i) {
    const tile_def& t = c.def.tiles[i];
    c.tile_index[t.id] = i;
    if (t.corners.empty())
      continue;
    c.candidates[t.corners].push_back({t.id, t.weight});
    c.corner_tiles.push_back(t.id);
    for (int32_t x : t.corners)
      for (int32_t y : t.corners)
        if (x != y)
          c.transitions.insert({x, y});
  }
  for (auto& [corners, list] : c.candidates)
    std::sort(list.begin(), list.end(), [](const auto& x, const auto& y) { return x.id < y.id; });
  c.has_occluders = std::any_of(c.def.tiles.begin(), c.def.tiles.end(),
      [&](const tile_def& t) { return c.occluder(t.id) != tile_occluder::None; });
  content_.set(std::move(c));
}

namespace {

field value_field(const tile_property_value& v) {
  return std::visit([](const auto& x) { return field{x}; }, v);
}

dynamic_ptr properties_dynamic(const tile_property_map& props) {
  dynamic_ptr out{key_t{0U}, {}};
  for (const auto& [name, value] : props) {
    register_key_name(hash(name.c_str()), name);  // recoverable for print/MCP
    (*out)[key_t{name}] = value_field(value);
  }
  return out;
}

} // namespace

void tileset_asset::sync_fields() {
  const tileset_definition& def = definition();
  (*this)["atlas"_key] = def.atlas;
  dynamic_ptr grid_d{key_t{0U}, {}};
  (*grid_d)["tile_size"_key] = std::vector<float>{def.grid.tile_size.x, def.grid.tile_size.y};
  (*grid_d)["isometric_width"_key] = def.grid.isometric_width;
  (*this)["grid"_key] = grid_d;
  (*this)["next_tile_id"_key] = def.next_tile_id;

  dynamic_ptr groups{key_t{0U}, {}};
  for (size_t i = 0; i < def.groups.size(); ++i) {
    const tile_group& g = def.groups[i];
    auto rec = dynamic::create_instance("genie"_key, "TileGroup"_key);
    (*rec)["id"_key] = g.id;
    (*rec)["name"_key] = g.name;
    (*rec)["kind"_key] = key_t{group_kind_name(g.kind)};
    (*rec)["color"_key] = std::vector<float>(g.color.begin(), g.color.end());
    (*rec)["size"_key] = std::vector<int32_t>{g.size[0], g.size[1]};
    (*rec)["anchor"_key] = std::vector<int32_t>{g.anchor[0], g.anchor[1]};
    dynamic_ptr variants{key_t{0U}, {}};
    for (size_t v = 0; v < g.variants.size(); ++v)
      (*variants)[v] = g.variants[v];
    (*rec)["variants"_key] = variants;
    (*rec)["variant_weights"_key] = g.variant_weights;
    (*rec)["block_depth"_key] = g.block_depth;
    (*rec)["box"_key] = std::vector<int32_t>(g.box.begin(), g.box.end());
    (*rec)["properties"_key] = properties_dynamic(g.properties);
    (*groups)[i] = rec;
  }
  (*this)["groups"_key] = groups;

  dynamic_ptr tiles{key_t{0U}, {}};
  for (size_t i = 0; i < def.tiles.size(); ++i) {
    const tile_def& t = def.tiles[i];
    auto rec = dynamic::create_instance("genie"_key, "Tile"_key);
    (*rec)["id"_key] = t.id;
    (*rec)["image"_key] = t.image;
    (*rec)["image_top"_key] = t.image_top;
    (*rec)["image_side"_key] = t.image_side;
    (*rec)["animation"_key] = t.animation;
    (*rec)["frame_rate"_key] = t.frame_rate;
    (*rec)["group"_key] = t.group;
    (*rec)["corners"_key] = t.corners;
    (*rec)["stamp_cell"_key] = std::vector<int32_t>{t.stamp_cell[0], t.stamp_cell[1]};
    (*rec)["weight"_key] = t.weight;
    (*rec)["properties"_key] = properties_dynamic(t.properties);
    (*tiles)[i] = rec;
  }
  (*this)["tiles"_key] = tiles;

  dynamic_ptr schema{key_t{0U}, {}};
  for (size_t i = 0; i < def.schema.size(); ++i) {
    const tile_property_def& p = def.schema[i];
    auto rec = dynamic::create_instance("genie"_key, "TileProperty"_key);
    (*rec)["name"_key] = p.name;
    (*rec)["type"_key] = std::string{property_type_name(p.type)};
    (*rec)["default"_key] = value_field(p.default_value);
    (*schema)[i] = rec;
  }
  (*this)["properties"_key] = schema;
  (*this)["revision"_key] = revision();
}

// ── Registration ─────────────────────────────────────────────────────────────

namespace {

tileset_asset& self_of(dynamic& self) {
  return static_cast<tileset_asset&>(self);
}

/// @brief The session's asset manager, from the dispatch context.
/// @throws std::runtime_error outside a session dispatch.
asset_manager& session_assets() {
  auto* ctx = dynamic_cast<context*>(wish::detail::current_context);
  if (!ctx || !ctx->asset_manager)
    throw std::runtime_error("genie::tileset_asset: no session asset manager");
  return *ctx->asset_manager;
}

std::shared_ptr<atlas_asset> session_atlas(const tileset_asset& ts) {
  auto atlas = std::dynamic_pointer_cast<atlas_asset>(session_assets().load_sync(ts.definition().atlas, "AtlasAsset"_key));
  if (!atlas || atlas->state() != "loaded"_key)
    throw std::runtime_error("genie::tileset_asset: atlas \"" + ts.definition().atlas + "\" is not loaded");
  return atlas;
}

json param(const dynamic& p, const char* name) {
  const field* f = p.findField(key_t{name});
  return f ? field_json(*f) : json{};
}

int32_t int_param(const dynamic& p, const char* name, int32_t dflt = 0) {
  json j = param(p, name);
  return read_int(&j).value_or(dflt);
}

std::string string_param(const dynamic& p, const char* name) {
  json j = param(p, name);
  return read_string(&j).value_or("");
}

tile_group_kind kind_param(const dynamic& p) {
  if (const field* f = p.findField("kind"_key)) {
    const key_t kind = f->is<key_t>() ? f->as<key_t>() : f->is<std::string>() ? key_t{f->as<std::string>()} : key_t{0U};
    for (const tile_group_kind k : {tile_group_kind::Stamp, tile_group_kind::Building})
      if (kind == key_t{group_kind_name(k)})
        return k;
  }
  return tile_group_kind::Terrain;
}

std::optional<tile_property_value> value_param(const dynamic& p) {
  json j = param(p, "value");
  if (j.is_null())
    return std::nullopt;
  return read_value(j);
}

void add_method(dynamic_ptr& proto, const char* name, method_fn fn, const char* description) {
  register_key_name(hash(name), name);
  proto->addMethod(key_t{name}, method{std::move(fn), attr<DisplayName>(name), attr<Description>(description)});
}

void register_records() {
  {
    auto proto = dynamic_ptr{"TileGroup"_rkey, {}};
    proto->addField("id"_rkey, field{int32_t{0}, attr<DisplayName>("Id")});
    proto->addField("name"_rkey, field{std::string{}, attr<DisplayName>("Name")});
    proto->addField("kind"_rkey, field{"Terrain"_key, attr<DisplayName>("Kind"),
                                       attr<Description>("\"Terrain\", \"Stamp\" or \"Building\"."),
                                       attr<Enum>(Enum::table{{"Terrain", 0}, {"Stamp", 1}, {"Building", 2}})});
    proto->addField("color"_rkey, field{std::vector<float>{1, 1, 1, 1}, attr<DisplayName>("Color")});
    proto->addField("size"_rkey, field{std::vector<int32_t>{1, 1}, attr<DisplayName>("Size")});
    proto->addField("anchor"_rkey, field{std::vector<int32_t>{0, 0}, attr<DisplayName>("Anchor")});
    proto->addField("variants"_rkey, field{dynamic_ptr{}, attr<DisplayName>("Variants")});
    proto->addField("variant_weights"_rkey, field{std::vector<float>{}, attr<DisplayName>("Variant Weights")});
    proto->addField("block_depth"_rkey, field{int32_t{0}, attr<DisplayName>("Block Depth"),
                                              attr<Description>("Rows of the top face of a block stamp, whose layout "
                                                                "is an unfolded box; 0 for an ordinary stamp.")});
    proto->addField("box"_rkey, field{std::vector<int32_t>{1, 1, 1}, attr<DisplayName>("Box"),
                                      attr<Description>("A building's cells along x and y, and its levels, with its "
                                                        "front to the south (spec/75_buildings).")});
    proto->addField("properties"_rkey, field{dynamic_ptr{}, attr<DisplayName>("Properties")});
    (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Tile Group"));
    (*proto)[dynamic::CLASS].addAttribute(
        attr<Description>("A terrain, stamp or building group of a tileset (read-only view; edit through the tileset)."));
    dynamic::addClass("genie"_key, std::move(proto), key_t{0U}, dynamic::make_factory<dynamic>("genie"_key, "TileGroup"_key));
  }
  {
    auto proto = dynamic_ptr{"Tile"_rkey, {}};
    proto->addField("id"_rkey, field{int32_t{0}, attr<DisplayName>("Id")});
    proto->addField("image"_rkey, field{std::string{}, attr<DisplayName>("Image")});
    proto->addField("image_top"_rkey, field{std::string{}, attr<DisplayName>("Top Image")});
    proto->addField("image_side"_rkey, field{std::string{}, attr<DisplayName>("Side Image")});
    proto->addField("animation"_rkey, field{std::string{}, attr<DisplayName>("Animation")});
    proto->addField("frame_rate"_rkey, field{8.0f, attr<DisplayName>("Frame Rate")});
    proto->addField("group"_rkey, field{int32_t{0}, attr<DisplayName>("Group")});
    proto->addField("corners"_rkey, field{std::vector<int32_t>{}, attr<DisplayName>("Corners")});
    proto->addField("stamp_cell"_rkey, field{std::vector<int32_t>{0, 0}, attr<DisplayName>("Stamp Cell")});
    proto->addField("weight"_rkey, field{1.0f, attr<DisplayName>("Weight")});
    proto->addField("properties"_rkey, field{dynamic_ptr{}, attr<DisplayName>("Properties")});
    (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Tile"));
    (*proto)[dynamic::CLASS].addAttribute(attr<Description>("One tile of a tileset (read-only view)."));
    dynamic::addClass("genie"_key, std::move(proto), key_t{0U}, dynamic::make_factory<dynamic>("genie"_key, "Tile"_key));
  }
  {
    auto proto = dynamic_ptr{"TileProperty"_rkey, {}};
    proto->addField("name"_rkey, field{std::string{}, attr<DisplayName>("Name")});
    proto->addField("type"_rkey, field{std::string{"bool"}, attr<DisplayName>("Type")});
    proto->addField("default"_rkey, field{false, attr<DisplayName>("Default")});
    (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Tile Property"));
    (*proto)[dynamic::CLASS].addAttribute(attr<Description>("One entry of a tileset's property schema."));
    dynamic::addClass(
        "genie"_key, std::move(proto), key_t{0U}, dynamic::make_factory<dynamic>("genie"_key, "TileProperty"_key));
  }
}

} // namespace

void register_tileset_asset() {
  register_records();
  auto proto = dynamic_ptr{"TilesetAsset"_rkey, {}};
  proto->addField("atlas"_rkey, field{std::string{}, attr<DisplayName>("Atlas"),
                                      attr<Description>("Sandbox-relative .atlas path every tile image comes from."),
                                      attr<Category>("Content"), attr<ScriptReadOnly>()});
  proto->addField("grid"_rkey, field{dynamic_ptr{}, attr<DisplayName>("Grid"),
                                     attr<Description>("{tile_size, isometric_width}: a cell, and the width of its diamond in isometric art, in atlas pixels."),
                                     attr<Category>("Content"), attr<ScriptReadOnly>()});
  proto->addField("next_tile_id"_rkey, field{int32_t{1}, attr<DisplayName>("Next Tile Id"), attr<Category>("Content"),
                                             attr<ScriptReadOnly>()});
  proto->addField("groups"_rkey, field{dynamic_ptr{}, attr<DisplayName>("Groups"),
                                       attr<Description>("TileGroup records, in palette order."),
                                       attr<Category>("Content"), attr<ScriptReadOnly>()});
  proto->addField("tiles"_rkey, field{dynamic_ptr{}, attr<DisplayName>("Tiles"), attr<Description>("Tile records."),
                                      attr<Category>("Content"), attr<ScriptReadOnly>()});
  proto->addField("properties"_rkey, field{dynamic_ptr{}, attr<DisplayName>("Properties"),
                                           attr<Description>("TileProperty schema records."),
                                           attr<Category>("Content"), attr<ScriptReadOnly>()});
  proto->addField("revision"_rkey, field{int32_t{0}, attr<DisplayName>("Revision"),
                                         attr<Description>("Bumped on every definition change."),
                                         attr<Category>("Content"), attr<ScriptReadOnly>()});

  add_method(proto, "add_group",
      [](dynamic& self, const dynamic& p) -> dynamic {
        dynamic r;
        r["id"_key] = self_of(self).add_group(string_param(p, "name"), kind_param(p));
        return r;
      },
      "Adds a group {name, kind: Terrain|Stamp}. Returns \"id\".");
  add_method(proto, "remove_group",
      [](dynamic& self, const dynamic& p) -> dynamic {
        self_of(self).remove_group(int_param(p, "id"));
        return {};
      },
      "Removes group {id}; its tiles become loose.");
  add_method(proto, "set_group",
      [](dynamic& self, const dynamic& p) -> dynamic {
        auto& ts = self_of(self);
        int32_t id = int_param(p, "id");
        const tile_group* g = ts.group(id);
        if (!g)
          throw std::runtime_error("genie::tileset_asset: no group " + std::to_string(id));
        tile_group value = *g;
        std::string error;
        if (const dynamic_ptr* fields = p.findField<dynamic_ptr>("fields"_key); fields && *fields &&
            !read_group(params_json(**fields, kGroupKeys), value, error))
          throw std::runtime_error("genie::tileset_asset: " + error);
        ts.set_group(id, std::move(value));
        return {};
      },
      "Merges {fields} (TileGroup keys) into group {id}.");
  add_method(proto, "add_tile",
      [](dynamic& self, const dynamic& p) -> dynamic {
        tile_def t;
        std::string error;
        if (!read_tile(params_json(p, kTileKeys), t, error))
          throw std::runtime_error("genie::tileset_asset: " + error);
        dynamic r;
        r["id"_key] = self_of(self).add_tile(std::move(t));
        return r;
      },
      "Adds a tile {image, group, corners, ...} (Tile keys). Returns \"id\".");
  add_method(proto, "remove_tile",
      [](dynamic& self, const dynamic& p) -> dynamic {
        self_of(self).remove_tile(int_param(p, "id"));
        return {};
      },
      "Removes tile {id} and clears it from stamp variants.");
  add_method(proto, "set_tile",
      [](dynamic& self, const dynamic& p) -> dynamic {
        auto& ts = self_of(self);
        int32_t id = int_param(p, "id");
        const tile_def* t = ts.tile(id);
        if (!t)
          throw std::runtime_error("genie::tileset_asset: no tile " + std::to_string(id));
        tile_def value = *t;
        std::string error;
        if (const dynamic_ptr* fields = p.findField<dynamic_ptr>("fields"_key); fields && *fields &&
            !read_tile(params_json(**fields, kTileKeys), value, error))
          throw std::runtime_error("genie::tileset_asset: " + error);
        ts.set_tile(id, std::move(value));
        return {};
      },
      "Merges {fields} (Tile keys) into tile {id}.");
  add_method(proto, "add_stamp_from_slices",
      [](dynamic& self, const dynamic& p) -> dynamic {
        auto& ts = self_of(self);
        auto atlas = session_atlas(ts);
        dynamic r;
        r["id"_key] = ts.add_stamp_from_slices(*atlas, string_param(p, "source"), string_param(p, "name"),
            int_param(p, "into_group"));
        return r;
      },
      "Builds a stamp from the atlas's slices of {source} (name, optional into_group). Returns \"id\".");
  add_method(proto, "add_stamp_variant",
      [](dynamic& self, const dynamic& p) -> dynamic {
        json layout_j = param(p, "layout");
        auto layout = read_ints(&layout_j);
        if (!layout)
          throw std::runtime_error("genie::tileset_asset: add_stamp_variant needs a \"layout\"");
        self_of(self).add_stamp_variant(
            int_param(p, "group"), *layout, [&] {
              json w = param(p, "weight");
              return read_float(&w).value_or(1.0f);
            }());
        return {};
      },
      "Adds a row-major tile-id {layout} to stamp {group} (optional weight).");
  add_method(proto, "set_property_schema",
      [](dynamic& self, const dynamic& p) -> dynamic {
        std::vector<tile_property_def> schema;
        if (const dynamic_ptr* list = p.findField<dynamic_ptr>("schema"_key); list && *list) {
          for (size_t i = 0; i < (*list)->size(); ++i) {
            const field& entry = (**list)[i];
            tile_property_def def;
            std::string error;
            if (!entry.is<dynamic_ptr>() || !entry.as<dynamic_ptr>() ||
                !read_schema_entry(params_json(*entry.as<dynamic_ptr>(), {"name", "type", "default"}), def, error))
              throw std::runtime_error(
                  "genie::tileset_asset: " + (error.empty() ? std::string{"malformed schema"} : error));
            schema.push_back(std::move(def));
          }
        }
        self_of(self).set_property_schema(std::move(schema));
        return {};
      },
      "Replaces the property {schema} ([{name, type, default}]; built-ins must stay).");
  add_method(proto, "set_property",
      [](dynamic& self, const dynamic& p) -> dynamic {
        bool on_group = string_param(p, "target") == "group";
        self_of(self).set_property(on_group, int_param(p, "id"), string_param(p, "name"), value_param(p));
        return {};
      },
      "Sets property {name} to {value} (absent: clears it) on {target: tile|group} {id}.");
  add_method(proto, "fill_transitions_from_pattern",
      [](dynamic& self, const dynamic& p) -> dynamic {
        auto& ts = self_of(self);
        auto atlas = session_atlas(ts);
        dynamic r;
        r["added"_key] =
            ts.fill_transitions_from_pattern(atlas->image_names(), int_param(p, "a"), int_param(p, "b"),
                string_param(p, "pattern"));
        return r;
      },
      "Adds transition tiles between groups {a} and {b} from an image name {pattern}. Returns \"added\".");
  add_method(proto, "save",
      [](dynamic& self, const dynamic& p) -> dynamic {
        auto& assets = session_assets();
        std::string path = string_param(p, "path");
        auto resolved = assets.file_path(path);
        if (resolved.empty())
          throw std::runtime_error("genie::tileset_asset: invalid or out-of-sandbox path: " + path);
        auto& ts = self_of(self);
#ifdef GENIE_PLAYER_ONLY
        ts.save_to(resolved);
#else
        if (assets.source_dir().empty()) {
          ts.save_to(resolved);
          return {};
        }
        // Edits live in the definition source; the baked file is rebuilt
        // from it (spec/40_binary_baked_assets/DESIGN.md "Tileset edits").
        auto output_dir = resolved;
        const auto rel = std::filesystem::path{path}.lexically_normal();
        for (auto it = rel.begin(); it != rel.end(); ++it)
          output_dir = output_dir.parent_path();
        std::string error;
        if (!toolchains::save_tileset_source(ts.definition(), assets.sources(), output_dir, path, error))
          throw std::runtime_error("genie::tileset_asset: " + error);
#endif // GENIE_PLAYER_ONLY
        return {};
      },
      "Saves the tileset: with a source tree, writes its <name>.tileset.json source and rebakes sandbox "
      "{path}; otherwise writes the baked .tileset to {path}.");
  add_method(proto, "find_candidates",
      [](dynamic& self, const dynamic& p) -> dynamic {
        std::vector<int32_t> ids;
        json corners = param(p, "corners");
        for (const auto& c : self_of(self).candidates(read_ints(&corners).value_or(std::vector<int32_t>{})))
          ids.push_back(c.id);
        dynamic r;
        r["ids"_key] = ids;
        return r;
      },
      "Tile ids whose corners equal {corners}. Returns \"ids\".");
  add_method(proto, "tile_property",
      [](dynamic& self, const dynamic& p) -> dynamic {
        dynamic r;
        if (auto v = self_of(self).property(int_param(p, "id"), string_param(p, "name")))
          r["value"_key] = value_field(*v);
        return r;
      },
      "Resolved property {name} of tile {id}. Returns \"value\" (absent for unknown names).");

  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Tileset Asset"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("tileset")));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Assets"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
      "Tiles of one atlas grouped into terrain groups (with transition tiles) and stamps, with typed "
      "properties (spec/30_tilemaps)."));
  dynamic::addClass("genie"_key, std::move(proto), "Asset"_key,
      dynamic::make_factory<tileset_asset>("genie"_key, "TilesetAsset"_key));
}

} // namespace bdg::genie
