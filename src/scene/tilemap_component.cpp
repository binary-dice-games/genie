// MIT License © 2026 Binary Dice Games
/// @file tilemap_component.cpp
/// @brief tilemap_component storage, mapping and registration
///        (spec/30_tilemaps/DESIGN.md section 3.3).
#include "src/scene/tilemap_component.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/assets/asset_ref.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/tile_autotile.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/server/genie_context.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <stdexcept>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

constexpr size_t kChunkValues = 2 + static_cast<size_t>(kTileChunkCells);

bool in_range(tile_coord c) {
  return c.x >= std::numeric_limits<int16_t>::min() && c.x <= std::numeric_limits<int16_t>::max() &&
      c.y >= std::numeric_limits<int16_t>::min() && c.y <= std::numeric_limits<int16_t>::max();
}

size_t cell_offset(tile_coord c) {
  int32_t lx = c.x - floor_div(c.x, kTileChunkSize) * kTileChunkSize;
  int32_t ly = c.y - floor_div(c.y, kTileChunkSize) * kTileChunkSize;
  return 2 + static_cast<size_t>(ly * kTileChunkSize + lx);
}

} // namespace

// ── Free helpers ─────────────────────────────────────────────────────────────

transform2d inverse_transform(const transform2d& t) {
  float det = t.m00 * t.m11 - t.m01 * t.m10;
  transform2d inv;
  if (std::abs(det) < 1e-12f)
    return inv;
  float id = 1.0f / det;
  inv.m00 = t.m11 * id;
  inv.m01 = -t.m01 * id;
  inv.m10 = -t.m10 * id;
  inv.m11 = t.m00 * id;
  inv.tx = -(inv.m00 * t.tx + inv.m01 * t.ty);
  inv.ty = -(inv.m10 * t.tx + inv.m11 * t.ty);
  return inv;
}

std::vector<int32_t> pack_cells(const std::vector<tile_coord>& cells) {
  std::vector<int32_t> flat;
  flat.reserve(cells.size() * 2);
  for (tile_coord c : cells) {
    flat.push_back(c.x);
    flat.push_back(c.y);
  }
  return flat;
}

std::vector<tile_coord> unpack_cells(const std::vector<int32_t>& flat) {
  std::vector<tile_coord> cells;
  cells.reserve(flat.size() / 2);
  for (size_t i = 0; i + 1 < flat.size(); i += 2)
    cells.push_back({flat[i], flat[i + 1]});
  return cells;
}

// ── Chunk index ──────────────────────────────────────────────────────────────

dynamic* tilemap_component::chunks_array() const {
  field* f = cached_field(*this, chunks_field_, "chunks"_key);
  if (!f || !f->is<dynamic_ptr>())
    return nullptr;
  return f->as<dynamic_ptr>().get();
}

std::vector<int32_t>* tilemap_component::chunk_values(size_t index) const {
  dynamic* arr = chunks_array();
  if (!arr || index >= arr->size())
    return nullptr;
  field& f = (*arr)[index];
  return f.is<std::vector<int32_t>>() ? &f.as<std::vector<int32_t>>() : nullptr;
}

void tilemap_component::ensure_index() const {
  if (indexed_array_ != chunks_array())
    rebuild_index();
}

void tilemap_component::rebuild_index() const {
  std::map<chunk_key, chunk_slot> fresh;
  dynamic* arr = chunks_array();
  if (arr) {
    // Repair: keep valid entries only, compacted, padded/truncated to size.
    std::vector<std::vector<int32_t>> kept;
    bool changed = false;
    for (size_t i = 0; i < arr->size(); ++i) {
      field& f = (*arr)[i];
      if (!f.is<std::vector<int32_t>>() || f.as<std::vector<int32_t>>().size() < 2) {
        changed = true;
        continue;
      }
      std::vector<int32_t> values = f.as<std::vector<int32_t>>();
      chunk_key key{values[0], values[1]};
      if (fresh.count(key)) {
        changed = true;
        continue;
      }
      if (values.size() != kChunkValues) {
        values.resize(kChunkValues, 0);
        changed = true;
      }
      fresh[key] = {kept.size(), 0};
      kept.push_back(std::move(values));
    }
    if (changed) {
      auto rebuilt = dynamic_ptr{key_t{0U}, {}};
      for (size_t i = 0; i < kept.size(); ++i)
        (*rebuilt)[i] = std::move(kept[i]);
      const_cast<tilemap_component&>(*this)["chunks"_key] = rebuilt;
      chunks_field_ = nullptr;
      arr = chunks_array();
    }
  }
  // Keep revisions of chunks that survive (so physics does not rebuild
  // every chunk on an unrelated invalidate()).
  for (auto& [key, slot] : fresh)
    if (auto it = index_.find(key); it != index_.end())
      slot.revision = it->second.revision;
  index_ = std::move(fresh);
  indexed_array_ = arr;
}

void tilemap_component::invalidate() {
  rebuild_index();
  ++revision_;
  mark_owner_dirty();
}

int32_t tilemap_component::get_tile(tile_coord c) const {
  ensure_index();
  auto chunk = tile_grid::chunk_of(c);
  auto it = index_.find({chunk.x, chunk.y});
  if (it == index_.end())
    return 0;
  const std::vector<int32_t>* values = chunk_values(it->second.index);
  return values ? (*values)[cell_offset(c)] : 0;
}

std::vector<int32_t> tilemap_component::set_tiles(const std::vector<tile_coord>& cells, const std::vector<int32_t>& ids) {
  ensure_index();
  const size_t n = std::min(cells.size(), ids.size());
  std::vector<int32_t> previous;
  previous.reserve(n);
  bool any_emptied = false;
  bool changed = false;
  for (size_t i = 0; i < n; ++i) {
    tile_coord c = cells[i];
    if (!in_range(c)) {
      previous.push_back(0);
      continue;
    }
    auto chunk = tile_grid::chunk_of(c);
    chunk_key key{chunk.x, chunk.y};
    auto it = index_.find(key);
    if (it == index_.end()) {
      if (ids[i] == 0) {
        previous.push_back(0);
        continue;
      }
      dynamic* arr = chunks_array();
      if (!arr) {
        (*this)["chunks"_key] = dynamic_ptr{key_t{0U}, {}};
        chunks_field_ = nullptr;
        arr = chunks_array();
      }
      std::vector<int32_t> values(kChunkValues, 0);
      values[0] = chunk.x;
      values[1] = chunk.y;
      size_t index = arr->size();
      (*arr)[index] = std::move(values);
      it = index_.emplace(key, chunk_slot{index, 0}).first;
      indexed_array_ = arr;
    }
    std::vector<int32_t>& values = *chunk_values(it->second.index);
    int32_t& slot = values[cell_offset(c)];
    previous.push_back(slot);
    if (slot != ids[i]) {
      slot = ids[i];
      ++it->second.revision;
      changed = true;
      if (ids[i] == 0)
        any_emptied = true;
    }
  }
  if (any_emptied) {
    // Drop chunks that became empty, compacting the array.
    dynamic* arr = chunks_array();
    auto rebuilt = dynamic_ptr{key_t{0U}, {}};
    std::map<chunk_key, chunk_slot> fresh;
    size_t next = 0;
    for (auto& [key, slot] : index_) {
      const std::vector<int32_t>& values = (*arr)[slot.index].as<std::vector<int32_t>>();
      if (std::all_of(values.begin() + 2, values.end(), [](int32_t v) { return v == 0; }))
        continue;
      (*rebuilt)[next] = values;
      fresh[key] = {next, slot.revision};
      ++next;
    }
    (*this)["chunks"_key] = rebuilt;
    chunks_field_ = nullptr;
    index_ = std::move(fresh);
    indexed_array_ = chunks_array();
  }
  if (changed) {
    ++revision_;
    mark_owner_dirty();
  }
  return previous;
}

void tilemap_component::for_each_chunk(const std::function<void(tile_coord, const int32_t*)>& fn) const {
  ensure_index();
  for (const auto& [key, slot] : index_)
    if (const std::vector<int32_t>* values = chunk_values(slot.index))
      fn({key.first, key.second}, values->data() + 2);
}

std::vector<tile_coord> tilemap_component::chunk_coords() const {
  ensure_index();
  std::vector<tile_coord> out;
  for (const auto& [key, slot] : index_)
    out.push_back({key.first, key.second});
  return out;
}

uint64_t tilemap_component::chunk_revision(tile_coord chunk) const {
  ensure_index();
  auto it = index_.find({chunk.x, chunk.y});
  return it == index_.end() ? 0 : it->second.revision;
}

std::optional<std::array<int32_t, 4>> tilemap_component::bounds() const {
  std::optional<std::array<int32_t, 4>> out;
  for_each_chunk([&](tile_coord chunk, const int32_t* ids) {
    for (int32_t i = 0; i < kTileChunkCells; ++i) {
      if (!ids[i])
        continue;
      int32_t x = chunk.x * kTileChunkSize + i % kTileChunkSize;
      int32_t y = chunk.y * kTileChunkSize + i / kTileChunkSize;
      if (!out)
        out = std::array<int32_t, 4>{x, y, x, y};
      else
        *out = {std::min((*out)[0], x), std::min((*out)[1], y), std::max((*out)[2], x), std::max((*out)[3], y)};
    }
  });
  return out;
}

// ── Tileset and geometry ─────────────────────────────────────────────────────

void tilemap_component::set_tileset(const std::string& path) {
  *ensured_field(*this, tileset_field_, "tileset"_key) = path;
  tileset_.reset();
  atlas_.reset();
  ++revision_;
  mark_owner_dirty();
}

const std::string& tilemap_component::tileset_path() const {
  static const std::string kEmpty;
  field* f = cached_field(*this, tileset_field_, "tileset"_key);
  return f && f->is<std::string>() ? f->as<std::string>() : kEmpty;
}

tileset_asset* tilemap_component::resolved_tileset(asset_manager& manager) {
  if (!tileset_) {
    const std::string& path = tileset_path();
    if (path.empty())
      return nullptr;
    try {
      tileset_ = std::dynamic_pointer_cast<tileset_asset>(manager.load(path, "TilesetAsset"_key));
    } catch (const std::runtime_error&) {
      return nullptr;  // sandbox-escaping path
    }
  }
  return tileset_.get();
}

void tilemap_component::use_assets(std::shared_ptr<tileset_asset> tileset, std::shared_ptr<atlas_asset> atlas) {
  tileset_ = std::move(tileset);
  atlas_ = std::move(atlas);
  atlas_path_ = tileset_ ? tileset_->definition().atlas : std::string{};
  ++revision_;
  mark_owner_dirty();
}

atlas_asset* tilemap_component::resolved_atlas(asset_manager& manager) {
  tileset_asset* ts = resolved_tileset(manager);
  if (!ts || ts->state() != "loaded"_key) {
    atlas_.reset();
    return nullptr;
  }
  const std::string& path = ts->definition().atlas;
  if (!atlas_ || path != atlas_path_) {
    atlas_path_ = path;
    try {
      atlas_ = std::dynamic_pointer_cast<atlas_asset>(manager.load(path, "AtlasAsset"_key));
    } catch (const std::runtime_error&) {
      atlas_.reset();
    }
  }
  return atlas_.get();
}

vec2 tilemap_component::cell_size(const tileset_asset* tileset) const {
  vec2 size{0.0f, 0.0f};
  if (field* f = cached_field(*this, cell_size_field_, "cell_size"_key))
    size = read_vec2_or(f, vec2{0.0f, 0.0f});
  if (size.x <= 0.0f || size.y <= 0.0f)
    size = tileset ? tileset->definition().grid.tile_size : vec2{32.0f, 32.0f};
  return size;
}

tile_grid tilemap_component::grid(const tileset_asset* tileset) const {
  vec2 size = cell_size(tileset);
  if (!tileset)
    return tile_grid{tile_orientation::Orthogonal, size};
  const tileset_grid& g = tileset->definition().grid;
  float scale = g.tile_size.y > 0 ? size.y / g.tile_size.y : 1.0f;
  if (g.axis == stagger_axis::X && g.tile_size.x > 0)
    scale = size.x / g.tile_size.x;
  return tile_grid{g.orientation, size, g.hex_side * scale, g.axis};
}

object* tilemap_component::owner() const {
  auto ud = std::dynamic_pointer_cast<component_owner>(getUserdata());
  return ud ? ud->owner : nullptr;
}

void tilemap_component::bind_owner(object& obj) {
  if (owner() == &obj)
    return;
  auto ud = std::make_shared<component_owner>();
  ud->owner = &obj;
  setUserdata(std::move(ud));
}

transform2d tilemap_component::world_transform() const {
  object* obj = owner();
  return obj ? obj->world_transform() : transform2d{};
}

tile_coord tilemap_component::world_to_cell(const tileset_asset* tileset, vec2 world) const {
  return grid(tileset).local_to_cell(inverse_transform(world_transform()).apply(world));
}

vec2 tilemap_component::cell_to_world(const tileset_asset* tileset, tile_coord c) const {
  return world_transform().apply(grid(tileset).cell_centre(c));
}

color4 tilemap_component::color() const {
  field* f = cached_field(*this, color_field_, "color"_key);
  return f ? static_cast<color4>(color4_field_view(*f)) : color4{1.0f, 1.0f, 1.0f, 1.0f};
}

void tilemap_component::mark_owner_dirty() const {
  object* obj = owner();
  if (!obj)
    return;
  auto parent_ud = std::dynamic_pointer_cast<object_parent>(obj->getUserdata());
  if (parent_ud && parent_ud->owning_layer)
    parent_ud->owning_layer->mark_dirty(*obj);
}

// ── Registration ─────────────────────────────────────────────────────────────

namespace {

tilemap_component& self_of(dynamic& self) {
  return static_cast<tilemap_component&>(self);
}

/// @brief The tilemap's tileset through the dispatch context's asset
///        manager (null outside a session or when unset).
tileset_asset* session_tileset(tilemap_component& tm) {
  if (tileset_asset* cached = tm.cached_tileset())
    return cached;
  auto* ctx = dynamic_cast<context*>(wish::detail::current_context);
  if (!ctx || !ctx->asset_manager)
    return nullptr;
  return tm.resolved_tileset(*ctx->asset_manager);
}

std::vector<int32_t> ints_param(const dynamic& p, key_t key) {
  const field* f = p.findField(key);
  if (!f)
    return {};
  if (f->is<std::vector<int32_t>>())
    return f->as<std::vector<int32_t>>();
  if (f->is<std::vector<float>>()) {
    std::vector<int32_t> out;
    for (float v : f->as<std::vector<float>>())
      out.push_back(static_cast<int32_t>(std::floor(v)));
    return out;
  }
  return {};
}

tile_coord coord_param(const dynamic& p) {
  return {p.get_as<int32_t>("x"_key, 0), p.get_as<int32_t>("y"_key, 0)};
}

/// @brief The loaded tileset painting needs.
/// @throws std::runtime_error when unset or not loaded yet.
const tileset_asset& loaded_tileset(tilemap_component& tm) {
  tileset_asset* ts = session_tileset(tm);
  if (!ts || ts->state() != "loaded"_key)
    throw std::runtime_error("genie::tilemap_component: tileset \"" + tm.tileset_path() + "\" is not loaded");
  return *ts;
}

dynamic paint_reply(tilemap_component& tm, const paint_result& r) {
  apply_paint(tm, r);
  dynamic out;
  out["cells"_key] = pack_cells(r.cells);
  out["ids"_key] = r.ids;
  out["unresolved"_key] = pack_cells(r.unresolved);
  return out;
}

field property_field(const tile_property_value& v) {
  return std::visit([](const auto& x) { return field{x}; }, v);
}

} // namespace

void register_tilemap_component() {
  auto proto = dynamic_ptr{"TilemapComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("tilemap"));
  proto->addField(
      "tileset"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Tileset"),
          attr<Description>("Lookup path of the .tileset this tile layer draws with."),
          attr<Category>("Tiles"),
          attr<Hidden>(),  // assigned through the Inspector's drop slot
          attr<AssetRef>("TilesetAsset", "set_tileset")});
  proto->addField(
      "cell_size"_rkey,
      field{
          std::vector<float>{0.0f, 0.0f},
          attr<DisplayName>("Cell Size"),
          attr<Description>("World size of one cell's bounding box; [0, 0] uses the tileset's tile size."),
          attr<Category>("Tiles")});
  proto->addField(
      "chunks"_rkey,
      field{
          dynamic_ptr{},
          attr<DisplayName>("Chunks"),
          attr<Description>("Tile ids in 16x16 chunks: [cx, cy, 256 ids row-major], 0 = empty. Edit with the tile "
                            "tool or set_tiles."),
          attr<Category>("Tiles"),
          attr<Hidden>(),
          attr<ScriptReadOnly>()});
  proto->addField(
      "color"_rkey,
      field{
          std::vector<float>{1.0f, 1.0f, 1.0f, 1.0f},
          attr<DisplayName>("Color"),
          attr<Description>("Tint multiplied into every tile."),
          attr<Category>("Appearance"),
          attr<ColorField>()});
  proto->addField(
      "emissive"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Emissive"),
          attr<Description>("0 = lit, 1 = unlit full albedo."),
          attr<Range>(0.0, 1.0),
          attr<Step>(0.01),
          attr<Category>("Appearance")});
  proto->addField(
      "collision"_rkey,
      field{
          true,
          attr<DisplayName>("Collision"),
          attr<Description>("Build static physics bodies from tiles whose collision property is not None."),
          attr<Category>("Physics")});
  proto->addField(
      "friction"_rkey,
      field{
          float{0.6f},
          attr<DisplayName>("Friction"),
          attr<Description>("Box2D friction of the tile collision bodies."),
          attr<Range>(0.0, 10.0),
          attr<Step>(0.01),
          attr<Category>("Physics")});
  proto->addField(
      "restitution"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Restitution"),
          attr<Description>("Box2D restitution of the tile collision bodies."),
          attr<Range>(0.0, 1.0),
          attr<Step>(0.01),
          attr<Category>("Physics")});
  proto->addField(
      "seed"_rkey,
      field{
          int32_t{0},
          attr<DisplayName>("Seed"),
          attr<Description>("Random seed for group painting; change and repaint to re-roll variants."),
          attr<Category>("Tiles")});

  // Shadows (spec/33_2d_shadows/DESIGN.md section 5.3): one setting for the
  // whole map. Defaults keep tilemaps the floor they were before.
  proto->addField(
      "cast_shadows"_rkey,
      field{
          false,
          attr<DisplayName>("Cast Shadows"),
          attr<Description>("Every tile throws a shadow (its image's silhouette) from every light that has "
                            "\"Cast Shadows\" on. Only for an \"Upright\" map."),
          attr<Category>("Shadows"),
          attr<Order>(0)});
  proto->addField(
      "receive_shadows"_rkey,
      field{
          true,
          attr<DisplayName>("Receive Shadows"),
          attr<Description>("Shadows falling on the tiles darken them."),
          attr<Category>("Shadows"),
          attr<Order>(1)});
  proto->addField(
      "shadow_surface"_rkey,
      field{
          "Flat"_rkey,
          attr<DisplayName>("Shadow Surface"),
          attr<Description>("\"Flat\": the tiles are floor; shadows lie on them and they never cast. "
                            "\"Upright\": every tile is a wall standing on its cell's bottom edge; shadows "
                            "climb it and it hides floor shadows behind it."),
          attr<Enum>(Enum::table{{"Upright", 0}, {"Flat", 1}}),
          attr<Category>("Shadows"),
          attr<Order>(2)});
  (void)"Upright"_rkey;
  proto->addField(
      "shadow_height"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Shadow Height"),
          attr<Description>("Height of every tile's card in world units, which sets its shadow's length. "
                            "0 uses each tile image's height."),
          attr<Range>(0.0, 100000.0),
          attr<Step>(1.0),
          attr<Category>("Shadows"),
          attr<Order>(3)});

  // Script positional arguments per method (spec/23_scripting ScriptArgs).
  const std::map<std::string, std::vector<std::string>> script_args{
      {"set_tileset", {"name:str"}},
      {"get_tile", {"x:int", "y:int"}},
      {"set_tiles", {"cells", "ids"}},
      {"paint_group", {"cells", "group:int"}},
      {"place_stamp", {"x:int", "y:int", "group:int", "variant:int"}},
      {"erase", {"cells", "single_piece:bool"}},
      {"fill", {"x:int", "y:int", "group:int", "tile:int"}},
      {"stamp_at", {"x:int", "y:int"}},
      {"world_to_cell", {"x:float", "y:float"}},
      {"cell_to_world", {"x:int", "y:int"}},
      {"tile_property", {"x:int", "y:int", "name:str"}},
      {"bounds", {}},
      {"invalidate", {}},
  };
  auto method_of = [&](const char* name, method_fn fn, const char* description) {
    register_key_name(hash(name), name);
    auto it = script_args.find(name);
    proto->addMethod(key_t{name}, method{std::move(fn), attr<DisplayName>(name), attr<Description>(description),
                                         attr<ScriptArgs>(it != script_args.end() ? it->second
                                                                                   : std::vector<std::string>{})});
  };
  method_of(
      "set_tileset",
      [](dynamic& self, const dynamic& p) -> dynamic {
        self_of(self).set_tileset(p.get_as<std::string>("name"_key, ""));
        return {};
      },
      "Set the tileset lookup path. Params: \"name\" (string).");
  method_of(
      "get_tile",
      [](dynamic& self, const dynamic& p) -> dynamic {
        dynamic r;
        r["tile"_key] = self_of(self).get_tile(coord_param(p));
        return r;
      },
      "Tile id at {x, y} (0 = empty). Returns \"tile\".");
  method_of(
      "set_tiles",
      [](dynamic& self, const dynamic& p) -> dynamic {
        dynamic r;
        r["previous"_key] = self_of(self).set_tiles(unpack_cells(ints_param(p, "cells"_key)), ints_param(p, "ids"_key));
        return r;
      },
      "Write exact tile {ids} at {cells} (flat [x0, y0, x1, y1, ...]). Returns \"previous\" ids.");
  method_of(
      "paint_group",
      [](dynamic& self, const dynamic& p) -> dynamic {
        auto& tm = self_of(self);
        const auto& ts = loaded_tileset(tm);
        return paint_reply(tm, paint_terrain(tm, ts, unpack_cells(ints_param(p, "cells"_key)),
            p.get_as<int32_t>("group"_key, 0), tm.seed()));
      },
      "Paint terrain group {group} over {cells} with random variants and automatic transitions. Returns the "
      "changed \"cells\"/\"ids\" and \"unresolved\" cells (no exact transition tile).");
  method_of(
      "place_stamp",
      [](dynamic& self, const dynamic& p) -> dynamic {
        auto& tm = self_of(self);
        const auto& ts = loaded_tileset(tm);
        stamp_region region{};
        const std::vector<int32_t> given = ints_param(p, "region"_key);
        if (given.size() == region.size())
          std::copy(given.begin(), given.end(), region.begin());
        return paint_reply(tm, place_stamp(tm, ts, coord_param(p), p.get_as<int32_t>("group"_key, 0),
            p.get_as<int32_t>("variant"_key, -1), tm.seed(), region));
      },
      "Place stamp group {group} (or its part {region} [col, row, cols, rows]) with its anchor at {x, y}; {variant} -1 (default) picks a random one. Returns the "
      "changed \"cells\"/\"ids\".");
  method_of(
      "erase",
      [](dynamic& self, const dynamic& p) -> dynamic {
        auto& tm = self_of(self);
        const auto& ts = loaded_tileset(tm);
        return paint_reply(tm, erase_cells(tm, ts, unpack_cells(ints_param(p, "cells"_key)),
            !p.get_as<bool>("single_piece"_key, false)));
      },
      "Clear {cells}; a cell of an intact stamp clears the whole stamp unless {single_piece}. Returns the changed "
      "\"cells\"/\"ids\".");
  method_of(
      "fill",
      [](dynamic& self, const dynamic& p) -> dynamic {
        auto& tm = self_of(self);
        const auto& ts = loaded_tileset(tm);
        auto region = fill_region(tm, ts, coord_param(p), p.get_as<int32_t>("tile"_key, 0) != 0);
        paint_result r;
        if (int32_t tile = p.get_as<int32_t>("tile"_key, 0)) {
          for (tile_coord c : region)
            if (tm.get_tile(c) != tile) {
              r.cells.push_back(c);
              r.ids.push_back(tile);
            }
        } else {
          r = paint_terrain(tm, ts, region, p.get_as<int32_t>("group"_key, 0), tm.seed());
        }
        return paint_reply(tm, r);
      },
      "Bucket-fill the region around {x, y} with terrain {group}, or exact {tile}. Returns the changed "
      "\"cells\"/\"ids\".");
  method_of(
      "stamp_at",
      [](dynamic& self, const dynamic& p) -> dynamic {
        auto& tm = self_of(self);
        dynamic r;
        if (auto s = find_intact_stamp(tm, loaded_tileset(tm), coord_param(p)))
          r["stamp"_key] = std::vector<int32_t>{s->group, s->variant, s->origin.x, s->origin.y};
        return r;
      },
      "The intact stamp covering {x, y}. Returns \"stamp\" [group, variant, origin_x, origin_y] (absent if none).");
  method_of(
      "world_to_cell",
      [](dynamic& self, const dynamic& p) -> dynamic {
        auto& tm = self_of(self);
        tile_coord c =
            tm.world_to_cell(session_tileset(tm), {p.get_as<float>("x"_key, 0.0f), p.get_as<float>("y"_key, 0.0f)});
        dynamic r;
        r["cell"_key] = std::vector<int32_t>{c.x, c.y};
        return r;
      },
      "The cell under world point {x, y}. Returns \"cell\" [x, y].");
  method_of(
      "cell_to_world",
      [](dynamic& self, const dynamic& p) -> dynamic {
        auto& tm = self_of(self);
        vec2 w = tm.cell_to_world(session_tileset(tm), coord_param(p));
        dynamic r;
        r["position"_key] = std::vector<float>{w.x, w.y};
        return r;
      },
      "World centre of cell {x, y}. Returns \"position\" [x, y].");
  method_of(
      "tile_property",
      [](dynamic& self, const dynamic& p) -> dynamic {
        auto& tm = self_of(self);
        dynamic r;
        int32_t id = tm.get_tile(coord_param(p));
        tileset_asset* ts = session_tileset(tm);
        if (id && ts && ts->state() == "loaded"_key)
          if (auto v = ts->property(id, p.get_as<std::string>("name"_key, "")))
            r["value"_key] = property_field(*v);
        return r;
      },
      "Resolved property {name} of the tile at {x, y}. Returns \"value\" (absent when empty).");
  method_of(
      "bounds",
      [](dynamic& self, const dynamic&) -> dynamic {
        dynamic r;
        if (auto b = self_of(self).bounds())
          r["bounds"_key] = std::vector<int32_t>(b->begin(), b->end());
        return r;
      },
      "Inclusive used-cell bounds. Returns \"bounds\" [x0, y0, x1, y1] (absent when empty).");
  method_of(
      "invalidate",
      [](dynamic& self, const dynamic&) -> dynamic {
        self_of(self).invalidate();
        return {};
      },
      "Rebuild derived state after a raw write to \"chunks\".");

  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Tilemap Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Rendering"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("tilemap"), 70));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
      "One tile layer: a sparse grid of tiles from a tileset, drawn, collided and painted as a whole "
      "(spec/30_tilemaps)."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<tilemap_component>("genie"_key, "TilemapComponent"_key));
}

} // namespace bdg::genie
