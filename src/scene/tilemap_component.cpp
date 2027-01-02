// MIT License © 2026 Binary Dice Games
/// @file tilemap_component.cpp
/// @brief tilemap_component storage, mapping and registration
///        (spec/30_tilemaps/DESIGN.md section 3.3).
#include "src/scene/tilemap_component.hpp"
#include "src/scene/vision_map_component.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/assets/asset_ref.hpp"
#include "src/animation/animatable.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/logging/genie_log.hpp"
#include "src/math/direction_set.hpp"
#include "src/math/facing.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/net/net_attributes.hpp"
#include "src/scene/building_index.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/tile_autotile.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/server/genie_context.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

// A chunk entry is a header and the ids: [cx, cy, face, level]. Entries
// written before spec/57_one_tilemap_model have the short header [cx, cy]
// and read as the floor of level 0; only the reader knows them.
constexpr size_t kPlanarHeader = 2;
constexpr size_t kVolumeHeader = 4;
constexpr size_t kPlanarValues = kPlanarHeader + static_cast<size_t>(kTileChunkCells);
constexpr size_t kVolumeValues = kVolumeHeader + static_cast<size_t>(kTileChunkCells);

size_t header_of(const std::vector<int32_t>& values) {
  return values.size() - static_cast<size_t>(kTileChunkCells);
}

/// @brief Whether chunk key @p key is of a face other than the floor of
///        level 0 (a wall, ramp or upper floor).
template <typename Key>
bool is_structure_key(const Key& key) {
  return key[2] != static_cast<int32_t>(tile_face::floor) || key[3] != 0;
}

bool in_range(tile_coord c) {
  return c.x >= std::numeric_limits<int16_t>::min() && c.x <= std::numeric_limits<int16_t>::max() &&
      c.y >= std::numeric_limits<int16_t>::min() && c.y <= std::numeric_limits<int16_t>::max();
}

size_t cell_offset(tile_coord c) {
  int32_t lx = c.x - floor_div(c.x, kTileChunkSize) * kTileChunkSize;
  int32_t ly = c.y - floor_div(c.y, kTileChunkSize) * kTileChunkSize;
  return static_cast<size_t>(ly * kTileChunkSize + lx);
}

} // namespace

const char* tile_face_name(tile_face face) {
  switch (face) {
  case tile_face::south:
    return "south";
  case tile_face::west:
    return "west";
  case tile_face::north:
    return "north";
  case tile_face::east:
    return "east";
  case tile_face::ramp_south:
    return "ramp_south";
  case tile_face::ramp_west:
    return "ramp_west";
  case tile_face::ramp_north:
    return "ramp_north";
  case tile_face::ramp_east:
    return "ramp_east";
  case tile_face::block:
    return "block";
  case tile_face::building_south:
    return "building_south";
  case tile_face::building_west:
    return "building_west";
  case tile_face::building_north:
    return "building_north";
  case tile_face::building_east:
    return "building_east";
  default:
    return "floor";
  }
}

std::optional<tile_face> parse_tile_face(const std::string& name) {
  if (name == "bottom")
    return tile_face::floor;
  for (tile_face f : {tile_face::floor, tile_face::south, tile_face::west, tile_face::north, tile_face::east,
           tile_face::ramp_south, tile_face::ramp_west, tile_face::ramp_north, tile_face::ramp_east})
    if (name == tile_face_name(f))
      return f;
  return std::nullopt;
}

std::optional<face_ref> parse_face_ref(const std::string& name, int32_t level) {
  if (name == "top")
    return face_ref{tile_face::floor, level + 1};
  if (const auto face = parse_tile_face(name))
    return face_ref{*face, level};
  return std::nullopt;
}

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

// ── Pages ────────────────────────────────────────────────────────────────────

namespace {

/// @brief The records of a `"pages"` array, in order.
std::vector<dynamic_ptr> page_records(dynamic* pages) {
  std::vector<dynamic_ptr> records;
  for (size_t i = 0; pages && i < pages->size(); ++i) {
    field& f = (*pages)[i];
    if (f.is<dynamic_ptr>() && f.as<dynamic_ptr>())
      records.push_back(f.as<dynamic_ptr>());
  }
  return records;
}

/// @brief A fresh `"pages"` array holding @p records.
dynamic_ptr make_pages(const std::vector<dynamic_ptr>& records) {
  auto pages = dynamic_ptr{key_t{0U}, {}};
  for (size_t i = 0; i < records.size(); ++i)
    (*pages)[i] = records[i];
  return pages;
}

std::string record_name(const dynamic& record) {
  const field* n = record.findField("name"_key);
  return n && n->is<std::string>() ? n->as<std::string>() : std::string{};
}

/// @brief A deep copy of a chunk array (empty for null).
dynamic_ptr copy_chunk_array(const dynamic_ptr& source) {
  auto copy = dynamic_ptr{key_t{0U}, {}};
  size_t next = 0;
  for (size_t i = 0; source && i < source->size(); ++i) {
    field& f = (*source)[i];
    if (f.is<std::vector<int32_t>>())
      (*copy)[next++] = f.as<std::vector<int32_t>>();
  }
  return copy;
}

} // namespace

dynamic* tilemap_component::pages_array() const {
  field* f = cached_field(*this, pages_field_, "pages"_key);
  if (!f || !f->is<dynamic_ptr>())
    return nullptr;
  return f->as<dynamic_ptr>().get();
}

dynamic* tilemap_component::page_record(const std::string& name) const {
  for (const dynamic_ptr& record : page_records(pages_array()))
    if (record_name(*record) == name)
      return record.get();
  return nullptr;
}

dynamic_ptr tilemap_component::page_chunks(const std::string& page) const {
  const field* f = nullptr;
  if (page.empty())
    f = cached_field(*this, chunks_field_, "chunks"_key);
  else if (dynamic* record = page_record(page))
    f = record->findField("chunks"_key);
  return f && f->is<dynamic_ptr>() ? f->as<dynamic_ptr>() : dynamic_ptr{};
}

void tilemap_component::store_chunks(const std::string& page, const dynamic_ptr& chunks) const {
  if (page.empty())
    *ensured_field(const_cast<tilemap_component&>(*this), chunks_field_, "chunks"_key) = chunks;
  else if (dynamic* record = page_record(page))
    (*record)["chunks"_key] = chunks;
}

const std::string& tilemap_component::page() const {
  static const std::string kDefault;
  field* f = cached_field(*this, page_field_, "page"_key);
  return f && f->is<std::string>() ? f->as<std::string>() : kDefault;
}

const tilemap_component::page_directions& tilemap_component::directions() const {
  const std::string& base = page();
  field* f = cached_field(*this, pages_field_, "pages"_key);
  const dynamic_ptr pages = f && f->is<dynamic_ptr>() ? f->as<dynamic_ptr>() : dynamic_ptr{};
  page_directions& d = directions_;
  if (d.valid && d.pages == pages && d.base == base)
    return d;
  d = {};
  d.base = base;
  d.pages = pages;
  d.valid = true;
  if (base.empty() || has_page(base))
    return d; // a page of that name wins
  uint16_t members = 0;
  int count = 0;
  for (const std::string& name : page_names()) {
    const auto split = split_direction(name);
    if (!split || split->first != base)
      continue;
    d.by_slot[static_cast<size_t>(split->second)] = name;
    members = static_cast<uint16_t>(members | 1u << split->second);
    ++count;
  }
  if (count < 2)
    return d;
  d.set = true;
  d.directions = genie::directions_shown(members);
  const auto own = d.by_slot;
  const auto filled = fill_direction_slots(members, /*mirror=*/false);
  for (size_t slot = 0; slot < filled.size(); ++slot)
    d.by_slot[slot] = own[static_cast<size_t>(filled[slot].slot)];
  return d;
}

std::vector<std::string> tilemap_component::page_sets() const {
  std::vector<std::string> out;
  if (!tile_sprite_)
    return out;
  std::map<std::string, int> members;
  for (const std::string& name : page_names())
    if (const auto split = split_direction(name))
      if (std::string base{split->first}; ++members[base] == 2 && !has_page(base))
        out.push_back(std::move(base));
  return out;
}

bool tilemap_component::directional() const {
  return tile_sprite_ && directions().set;
}

int tilemap_component::directions_shown() const {
  return directional() ? directions_.directions : 0;
}

const std::string& tilemap_component::active_page() const {
  if (!directional())
    return page();
  const object* obj = owner();
  const facing f = obj ? obj->world_facing() : facing::south;
  const std::string& shown = directions_.by_slot[static_cast<size_t>(direction_slot(f, 0))];
  if (shown != last_active_) {
    last_active_ = shown;
    ++revision_;
  }
  return shown;
}

tilemap_component::page_ref tilemap_component::shown_page(view_heading heading) const {
  if (!directional())
    return std::nullopt;
  const object* obj = owner();
  const int turn = view_turn(heading);
  bool mirrored = flip_x() != flip_y();
  if (turn != 0 && obj) {
    const transform2d world = obj->world_transform();
    mirrored = mirrored != (world.m00 * world.m11 - world.m01 * world.m10 < 0.0f);
  }
  const facing f = obj ? obj->world_facing() : facing::south;
  return directions_.by_slot[static_cast<size_t>(direction_slot(f, turn, mirrored))];
}

std::vector<std::string> tilemap_component::shown_pages() const {
  if (!directional())
    return {page()};
  std::vector<std::string> out(directions_.by_slot.begin(), directions_.by_slot.end());
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}

bool tilemap_component::has_page(const std::string& name) const {
  return name.empty() || page_record(name) != nullptr;
}

std::vector<std::string> tilemap_component::page_names() const {
  std::vector<std::string> names;
  for (const dynamic_ptr& record : page_records(pages_array()))
    if (std::string name = record_name(*record); !name.empty())
      names.push_back(std::move(name));
  return names;
}

uint64_t tilemap_component::memory_bytes() const {
  std::vector<std::string> names = page_names();
  if (names.empty())
    names.push_back(page());
  uint64_t bytes = 0;
  for (const std::string& name : names)
    if (const page_state* state = ensure_index(name))
      for (const auto& [key, slot] : state->index)
        if (const std::vector<int32_t>* values = chunk_values(*state, slot.index))
          bytes += values->capacity() * sizeof(int32_t);
  return bytes;
}

int32_t tilemap_component::page_position(const std::string& name) const {
  const std::vector<std::string> names = page_names();
  auto it = std::find(names.begin(), names.end(), name);
  return it == names.end() ? -1 : static_cast<int32_t>(it - names.begin());
}

void tilemap_component::set_page(const std::string& name) {
  if (name == page())
    return;
  *ensured_field(*this, page_field_, "page"_key) = name;
  warned_page_ = !has_page(name) && !directional();
  if (warned_page_)
    log_warning(kLogScene, "tilemap: there is no page \"" + name + "\"");
  ++revision_;
  mark_owner_dirty();
}

dynamic_ptr tilemap_component::copy_chunks(const std::string& page) const {
  const dynamic_ptr source = page_chunks(page);
  return source ? copy_chunk_array(source) : dynamic_ptr{};
}

void tilemap_component::add_page(const std::string& name, int32_t index, const dynamic_ptr& chunks) {
  if (name.empty())
    throw std::runtime_error("genie::tilemap_component: a page needs a name");
  if (has_page(name))
    throw std::runtime_error("genie::tilemap_component: page \"" + name + "\" exists");
  auto record = dynamic_ptr{key_t{0U}, {}};
  (*record)["name"_key] = name;
  (*record)["chunks"_key] = copy_chunk_array(chunks);

  std::vector<dynamic_ptr> records = page_records(pages_array());
  const bool append = index < 0 || static_cast<size_t>(index) > records.size();
  records.insert(append ? records.end() : records.begin() + index, record);
  *ensured_field(*this, pages_field_, "pages"_key) = make_pages(records);
  states_.erase(name);
  if (page() == name) {
    ++revision_;
    mark_owner_dirty();
  }
}

void tilemap_component::duplicate_page(const std::string& source, const std::string& name) {
  if (!has_page(source))
    throw std::runtime_error("genie::tilemap_component: there is no page \"" + source + "\"");
  add_page(name, source.empty() ? 0 : page_position(source) + 1, page_chunks(source));
}

void tilemap_component::rename_page(const std::string& from, const std::string& to) {
  dynamic* record = from.empty() ? nullptr : page_record(from);
  if (!record)
    throw std::runtime_error("genie::tilemap_component: there is no page \"" + from + "\"");
  if (from == to)
    return;
  if (to.empty() || has_page(to))
    throw std::runtime_error("genie::tilemap_component: page name \"" + to + "\" is empty or taken");
  const bool active = page() == from;
  (*record)["name"_key] = to;
  states_.erase(to);
  if (auto node = states_.extract(from)) {
    node.key() = to;
    states_.insert(std::move(node));
  }
  if (active)
    *ensured_field(*this, page_field_, "page"_key) = to;
}

void tilemap_component::remove_page(const std::string& name) {
  dynamic* record = name.empty() ? nullptr : page_record(name);
  if (!record)
    throw std::runtime_error("genie::tilemap_component: there is no page \"" + name + "\"");
  std::vector<dynamic_ptr> records = page_records(pages_array());
  std::erase_if(records, [&](const dynamic_ptr& r) { return r.get() == record; });
  const bool active = page() == name;
  *ensured_field(*this, pages_field_, "pages"_key) = make_pages(records);
  states_.erase(name);
  if (active)
    set_page("");
}

// ── Chunk index ──────────────────────────────────────────────────────────────

std::vector<int32_t>* tilemap_component::chunk_values(const page_state& state, size_t index) {
  if (!state.array || index >= state.array->size())
    return nullptr;
  // The field cache answers in one hash lookup; `operator[]` walks the
  // field map and writes the cache on every read.
  field* f = state.array->findField(key_t{static_cast<hash_t>(index)});
  return f && f->is<std::vector<int32_t>>() ? &f->as<std::vector<int32_t>>() : nullptr;
}

tilemap_component::page_state* tilemap_component::ensure_index(const std::string& page) const {
  if (!has_page(page)) {
    if (!warned_page_)
      log_warning(kLogScene, "tilemap: there is no page \"" + page + "\"");
    warned_page_ = true;
    return nullptr;
  }
  page_state& state = states_[page];
  dynamic_ptr array = page_chunks(page);
  if (state.array.get() != array.get())
    rebuild_index(page, state, std::move(array));
  return &state;
}

void tilemap_component::rebuild_index(const std::string& page, page_state& state, dynamic_ptr array) const {
  // Revisions survive only a re-index of the same array, so physics does not
  // rebuild every chunk on an unrelated invalidate().
  const bool same = state.array.get() == array.get();
  std::map<chunk_key, chunk_slot> fresh;
  if (array) {
    // Repair: keep valid entries only, compacted, padded/truncated to size.
    // Entries are copied only when something needs repairing.
    std::vector<const std::vector<int32_t>*> kept;
    bool changed = false;
    const size_t count = array->size();
    for (size_t i = 0; i < count; ++i) {
      field& f = (*array)[i];
      if (!f.is<std::vector<int32_t>>() || f.as<std::vector<int32_t>>().size() < 2) {
        changed = true;
        continue;
      }
      const std::vector<int32_t>& values = f.as<std::vector<int32_t>>();
      // Both entry formats are read; a malformed one is repaired to the
      // short form, a floor of level 0 (its header cannot be trusted).
      chunk_key key{values[0], values[1], 0, 0};
      if (values.size() == kVolumeValues)
        key = {values[0], values[1], values[2], values[3]};
      else if (values.size() != kPlanarValues)
        changed = true;
      if (fresh.count(key)) {
        changed = true;
        continue;
      }
      fresh[key] = {kept.size(), 0};
      kept.push_back(&values);
    }
    if (changed) {
      auto rebuilt = dynamic_ptr{key_t{0U}, {}};
      for (size_t i = 0; i < kept.size(); ++i) {
        std::vector<int32_t> values = *kept[i];
        if (values.size() != kPlanarValues && values.size() != kVolumeValues)
          values.resize(kPlanarValues, 0);
        (*rebuilt)[i] = std::move(values);
      }
      store_chunks(page, rebuilt);
      array = rebuilt;
    }
  }
  for (auto& [key, slot] : fresh) {
    auto it = state.index.find(key);
    slot.revision = same && it != state.index.end() ? it->second.revision : ++next_chunk_revision_;
  }
  state.index = std::move(fresh);
  state.array = std::move(array);
  state.faces_valid = false;
  state.buildings_revision = ++next_chunk_revision_;
  state.structure = static_cast<size_t>(
      std::count_if(state.index.begin(), state.index.end(), [](const auto& e) { return is_structure_key(e.first); }));
  // Indexed: the moves below are ordinary writes.
  if (state.structure > 0)
    const_cast<tilemap_component*>(this)->migrate_mirrored(page);
}

void tilemap_component::migrate_mirrored(const std::string& page) {
  struct move {
    tile_coord cell;
    face_ref from;
    int32_t value;
  };
  std::vector<move> moves;
  for (const face_ref& at : faces(page)) {
    if (at.face != tile_face::south && at.face != tile_face::west)
      continue;
    for_each_chunk(
        [&](tile_coord chunk, const int32_t* ids) {
          for (int32_t i = 0; i < kTileChunkCells; ++i)
            if (ids[i] & kTileMirrored)
              moves.push_back({{chunk.x * kTileChunkSize + i % kTileChunkSize,
                                   chunk.y * kTileChunkSize + i / kTileChunkSize},
                  at, ids[i]});
        },
        page, at);
  }
  for (const move& m : moves) {
    // Painted looking south or west: the neighbour's face toward the viewer.
    const bool south = m.from.face == tile_face::south;
    const tile_coord to = south ? tile_coord{m.cell.x, m.cell.y + 1} : tile_coord{m.cell.x - 1, m.cell.y};
    set_tiles({m.cell}, {0}, page, m.from);
    set_tiles({to}, {m.value & kTileIdMask}, page, {south ? tile_face::north : tile_face::east, m.from.level});
  }
}

void tilemap_component::invalidate() {
  directions_.valid = false;
  const std::string active = active_page();
  if (has_page(active))
    rebuild_index(active, states_[active], page_chunks(active));
  ++revision_;
  mark_owner_dirty();
}

bool tilemap_component::has_structure() const {
  if (const page_state* state = ensure_index(""); state && state->structure > 0)
    return true;
  for (const std::string& name : page_names())
    if (const page_state* state = ensure_index(name); state && state->structure > 0)
      return true;
  return false;
}

bool tilemap_component::takes_structure(const tileset_asset* tileset) const {
  if (tile_sprite_)
    return false;
  if (!tileset)
    tileset = cached_tileset();
  return has_structure() || divisions(tileset) == 1;
}

void tilemap_component::check_face(face_ref at) const {
  if (!at.is_default() && !takes_structure())
    throw std::runtime_error("genie::tilemap_component: this map takes floors of level 0 only (subdivided or "
                             "a tile sprite)");
}

int32_t tilemap_component::get_tile(tile_coord c, const page_ref& page, face_ref at) const {
  const page_state* state = ensure_index(resolve(page));
  if (!state)
    return 0;
  auto chunk = tile_grid::chunk_of(c);
  auto it = state->index.find({chunk.x, chunk.y, static_cast<int32_t>(at.face), at.level});
  if (it == state->index.end())
    return 0;
  const std::vector<int32_t>* values = chunk_values(*state, it->second.index);
  return values ? (*values)[header_of(*values) + cell_offset(c)] : 0;
}

std::vector<int32_t> tilemap_component::set_tiles(
    const std::vector<tile_coord>& cells, const std::vector<int32_t>& ids, const page_ref& page, face_ref at) {
  check_face(at);
  const std::string name = resolve(page);
  const size_t n = std::min(cells.size(), ids.size());
  page_state* state = ensure_index(name);
  if (!state)
    return std::vector<int32_t>(n, 0);
  std::vector<int32_t> previous;
  previous.reserve(n);
  bool any_emptied = false;
  bool changed = false;
  std::vector<tile_coord> changed_chunks;
  for (size_t i = 0; i < n; ++i) {
    tile_coord c = cells[i];
    if (!in_range(c)) {
      previous.push_back(0);
      continue;
    }
    auto chunk = tile_grid::chunk_of(c);
    chunk_key key{chunk.x, chunk.y, static_cast<int32_t>(at.face), at.level};
    auto it = state->index.find(key);
    if (it == state->index.end()) {
      if (ids[i] == 0) {
        previous.push_back(0);
        continue;
      }
      if (!state->array) {
        state->array = dynamic_ptr{key_t{0U}, {}};
        store_chunks(name, state->array);
      }
      std::vector<int32_t> values(kVolumeValues, 0);
      values[0] = chunk.x;
      values[1] = chunk.y;
      values[2] = key[2];
      values[3] = key[3];
      size_t index = state->array->size();
      (*state->array)[index] = std::move(values);
      it = state->index.emplace(key, chunk_slot{index, ++next_chunk_revision_}).first;
      state->faces_valid = false;
      if (is_structure_key(key))
        ++state->structure;
    }
    std::vector<int32_t>& values = *chunk_values(*state, it->second.index);
    int32_t& slot = values[header_of(values) + cell_offset(c)];
    previous.push_back(slot);
    if (slot != ids[i]) {
      slot = ids[i];
      it->second.revision = ++next_chunk_revision_;
      if (is_building(at.face))
        state->buildings_revision = next_chunk_revision_;
      changed = true;
      if (changed_chunks.empty() || changed_chunks.back().x != chunk.x || changed_chunks.back().y != chunk.y)
        changed_chunks.push_back(chunk);
      if (ids[i] == 0)
        any_emptied = true;
    }
  }
  if (any_emptied) {
    // Drop chunks that became empty, compacting the array.
    auto rebuilt = dynamic_ptr{key_t{0U}, {}};
    std::map<chunk_key, chunk_slot> fresh;
    size_t next = 0;
    for (auto& [key, slot] : state->index) {
      const std::vector<int32_t>& values = (*state->array)[slot.index].as<std::vector<int32_t>>();
      if (std::all_of(values.begin() + header_of(values), values.end(), [](int32_t v) { return v == 0; }))
        continue;
      (*rebuilt)[next] = values;
      fresh[key] = {next, slot.revision};
      ++next;
    }
    store_chunks(name, rebuilt);
    state->array = rebuilt;
    state->index = std::move(fresh);
    state->faces_valid = false;
    state->structure = static_cast<size_t>(std::count_if(
        state->index.begin(), state->index.end(), [](const auto& e) { return is_structure_key(e.first); }));
  }
  if (changed && name == active_page())
    ++revision_;
  if (changed) {
    const std::vector<std::string> shown = shown_pages();
    if (std::find(shown.begin(), shown.end(), name) != shown.end())
      mark_owner_chunks_dirty(changed_chunks);
  }
  // A cell holds one floor or one ramp per level (spec/54 DESIGN 3.1). A
  // page with no structure has no ramp to clear.
  if (is_floor_like(at.face) && (!at.is_default() || state->structure > 0)) {
    for (tile_face other : {tile_face::floor, tile_face::ramp_south, tile_face::ramp_west, tile_face::ramp_north,
             tile_face::ramp_east}) {
      if (other == at.face)
        continue;
      const face_ref there{other, at.level};
      std::vector<tile_coord> cleared;
      for (size_t i = 0; i < n; ++i)
        if (ids[i] != 0 && in_range(cells[i]) && get_tile(cells[i], name, there) != 0)
          cleared.push_back(cells[i]);
      if (!cleared.empty())
        set_tiles(cleared, std::vector<int32_t>(cleared.size(), 0), name, there);
    }
    // A Ramp's block goes with its ramp (spec/71_block_shapes 3.5).
    std::vector<tile_coord> ramps;
    if (const page_state* blocks = surfaces(name); blocks && !blocks->block_levels.empty())
      for (size_t i = 0; i < n; ++i)
        if (const block_ref b = unpack_block(get_tile(cells[i], name, {tile_face::block, at.level}));
            b.shape == ramp_shape_id() && (ramp_face_of(b.turns) == at.face) == (ids[i] == 0))
          ramps.push_back(cells[i]);
    if (!ramps.empty())
      set_tiles(ramps, std::vector<int32_t>(ramps.size(), 0), name, {tile_face::block, at.level});
  }
  return previous;
}

// ── Blocks (spec/71_block_shapes) ────────────────────────────────────────────

block_ref tilemap_component::block_at(tile_coord c, int32_t level, const page_ref& page) const {
  const block_ref b = unpack_block(get_tile(c, page, {tile_face::block, level}));
  if (b.shape == ramp_shape_id() && !get_tile(c, page, {ramp_face_of(b.turns), level}))
    return {};
  return b;
}

uint8_t tilemap_component::thin_wall_sides(tile_coord c, int32_t level, const page_ref& page) const {
  const block_ref b = block_at(c, level, page);
  if (!b.thin())
    return 0;
  auto sides = static_cast<uint8_t>(b.shape);
  for (tile_face side : {tile_face::south, tile_face::west, tile_face::north, tile_face::east})
    if (get_tile(c, page, {side, level}) & kTileIdMask)
      sides |= block_side_bit(side);
  return sides;
}

void tilemap_component::set_blocks(
    const std::vector<tile_coord>& cells, int32_t level, const block_ref& block, const page_ref& page) {
  if (!takes_structure()) {
    log_warning(kLogScene, "tilemap: this map takes no blocks (subdivided or a tile sprite)");
    return;
  }
  const bool ramp = block.shape == ramp_shape_id();
  const tile_face slope = ramp ? ramp_face_of(block.turns) : tile_face::floor;
  // The ramp tiles first: writing one drops a ramp block turned another way.
  std::map<tile_face, std::vector<tile_coord>> gone;
  std::vector<int32_t> slopes;
  for (tile_coord c : cells) {
    const tile_face there = ramp_at(c, level, page);
    if (ramp) {
      const int32_t tile = is_ramp(there) ? get_tile(c, page, {there, level}) : 0;
      slopes.push_back(tile ? tile : kSolidRampTile);
    } else if (is_ramp(there)) {
      gone[there].push_back(c);
    }
  }
  if (ramp)
    set_tiles(cells, slopes, page, {slope, level});
  for (const auto& [face, at] : gone)
    set_tiles(at, std::vector<int32_t>(at.size(), 0), page, {face, level});
  set_tiles(cells, std::vector<int32_t>(cells.size(), pack_block(block)), page, {tile_face::block, level});
}

float tilemap_component::block_height_at(vec2 world, int32_t level) const {
  const tileset_asset* ts = cached_tileset();
  const vec2 size = grid(ts).cell_size();
  const vec2 local = inverse_transform(world_transform(ts)).apply(world);
  const vec2 at{local.x / size.x, local.y / size.y};
  const tile_coord c{static_cast<int32_t>(std::floor(at.x)), static_cast<int32_t>(std::floor(at.y))};
  float height = floor_height_at(at, level).value_or(static_cast<float>(level));
  if (const block_ref b = block_at(c, level); !b.thin() && b.shape != ramp_shape_id())
    height = static_cast<float>(level) +
        shape_of(b).height_at({at.x - static_cast<float>(c.x), at.y - static_cast<float>(c.y)}).value_or(0.0f);
  return (owner() ? placed_height(*owner()) : 0.0f) + height * level_unit();
}

std::vector<color3> tilemap_component::block_colors() const {
  const field* f = cached_field(*this, block_colors_field_, "block_colors"_key);
  if (!f || !f->is<std::vector<float>>() || f->as<std::vector<float>>().size() < 3)
    return default_block_colors();
  const auto& v = f->as<std::vector<float>>();
  std::vector<color3> out;
  for (size_t i = 0; i + 2 < v.size() && out.size() + 1 < static_cast<size_t>(kBlockColors); i += 3)
    out.push_back({v[i], v[i + 1], v[i + 2]});
  return out;
}

void tilemap_component::set_block_colors(const std::vector<color3>& colors) {
  std::vector<float> v;
  for (const color3& c : colors)
    v.insert(v.end(), {c.r, c.g, c.b});
  *ensured_field(*this, block_colors_field_, "block_colors"_key) = v;
}

tile_face tilemap_component::ramp_at(tile_coord c, int32_t level, const page_ref& page) const {
  const page_state* state = ensure_index(resolve(page));
  if (!state || state->structure == 0)
    return tile_face::floor;
  for (tile_face f : {tile_face::ramp_south, tile_face::ramp_west, tile_face::ramp_north, tile_face::ramp_east})
    if (get_tile(c, page, {f, level}) != 0)
      return f;
  return tile_face::floor;
}

std::optional<ramp_run> tilemap_component::ramp_run_at(tile_coord c, int32_t level, const page_ref& page) const {
  const tile_face face = ramp_at(c, level, page);
  if (!is_ramp(face))
    return std::nullopt;
  constexpr int32_t kMaxRun = 256;
  const tile_coord up = ramp_rise_step(face);
  auto holds = [&](int32_t k) { return get_tile({c.x + k * up.x, c.y + k * up.y}, page, {face, level}) != 0; };
  int32_t below = 0, above = 0;
  while (below + above + 1 < kMaxRun && holds(-(below + 1)))
    ++below;
  while (below + above + 1 < kMaxRun && holds(above + 1))
    ++above;
  return ramp_run{face, level, below, below + above + 1};
}

std::optional<float> tilemap_component::floor_height_at(vec2 cell_point, int32_t level, const page_ref& page) const {
  const tile_coord c{static_cast<int32_t>(std::floor(cell_point.x)), static_cast<int32_t>(std::floor(cell_point.y))};
  if (const auto run = ramp_run_at(c, level, page)) {
    // How far up the cell the point is, 0 at its low edge.
    const vec2 f{cell_point.x - static_cast<float>(c.x), cell_point.y - static_cast<float>(c.y)};
    float t = 0.0f;
    switch (run->face) {
    case tile_face::ramp_south:
      t = f.y;
      break;
    case tile_face::ramp_north:
      t = 1.0f - f.y;
      break;
    case tile_face::ramp_east:
      t = f.x;
      break;
    default:
      t = 1.0f - f.x;
      break;
    }
    return run->low() + (run->high() - run->low()) * t;
  }
  if (level == 0 || get_tile(c, page, {tile_face::floor, level}) != 0)
    return static_cast<float>(level);
  return std::nullopt;
}

void tilemap_component::for_each_chunk(
    const std::function<void(tile_coord, const int32_t*)>& fn, const page_ref& page, face_ref at) const {
  const page_state* state = ensure_index(resolve(page));
  if (!state)
    return;
  for (const auto& [key, slot] : state->index)
    if (key[2] == static_cast<int32_t>(at.face) && key[3] == at.level)
      if (const std::vector<int32_t>* values = chunk_values(*state, slot.index))
        fn({key[0], key[1]}, values->data() + header_of(*values));
}

bool tilemap_component::has_chunk(tile_coord chunk, const page_ref& page) const {
  const page_state* state = ensure_index(resolve(page));
  if (!state)
    return false;
  // The index is ordered by chunk first: its surfaces follow this key.
  auto it = state->index.lower_bound(
      {chunk.x, chunk.y, std::numeric_limits<int32_t>::min(), std::numeric_limits<int32_t>::min()});
  return it != state->index.end() && it->first[0] == chunk.x && it->first[1] == chunk.y;
}

std::vector<tile_coord> tilemap_component::chunk_coords(const page_ref& page, face_ref at) const {
  std::vector<tile_coord> out;
  if (const page_state* state = ensure_index(resolve(page)))
    for (const auto& [key, slot] : state->index)
      if (key[2] == static_cast<int32_t>(at.face) && key[3] == at.level)
        out.push_back({key[0], key[1]});
  return out;
}

const int32_t* tilemap_component::chunk_tiles(tile_coord chunk, face_ref at, const page_ref& page) const {
  const page_state* state = ensure_index(resolve(page));
  if (!state)
    return nullptr;
  auto it = state->index.find({chunk.x, chunk.y, static_cast<int32_t>(at.face), at.level});
  if (it == state->index.end())
    return nullptr;
  const std::vector<int32_t>* values = chunk_values(*state, it->second.index);
  return values ? values->data() + header_of(*values) : nullptr;
}

const tilemap_component::page_state* tilemap_component::surfaces(const std::string& page) const {
  page_state* state = ensure_index(page);
  if (state && !state->faces_valid) {
    // The index is ordered by chunk first: collect its distinct surfaces.
    std::set<std::pair<int32_t, int32_t>> found;
    for (const auto& [key, slot] : state->index)
      found.insert({key[2], key[3]});
    state->faces.clear();
    state->block_levels.clear();
    state->buildings.clear();
    for (const auto& [face, level] : found)
      if (face == static_cast<int32_t>(tile_face::block))
        state->block_levels.push_back(level);
      else if (is_building(static_cast<tile_face>(face)))
        state->buildings.push_back({static_cast<tile_face>(face), level});
      else
        state->faces.push_back({static_cast<tile_face>(face), level});
    state->faces_valid = true;
  }
  return state;
}

std::vector<face_ref> tilemap_component::faces(const page_ref& page) const {
  const page_state* state = surfaces(resolve(page));
  return state ? state->faces : std::vector<face_ref>{};
}

std::vector<int32_t> tilemap_component::block_levels(const page_ref& page) const {
  const page_state* state = surfaces(resolve(page));
  return state ? state->block_levels : std::vector<int32_t>{};
}

std::vector<face_ref> tilemap_component::filled(const page_ref& page) const {
  const page_state* state = surfaces(resolve(page));
  if (!state)
    return {};
  std::vector<face_ref> out = state->faces;
  for (const int32_t level : state->block_levels)
    out.push_back({tile_face::block, level});
  out.insert(out.end(), state->buildings.begin(), state->buildings.end());
  return out;
}

const building_index& tilemap_component::buildings(const tileset_asset* tileset, const page_ref& page) const {
  static const building_index kNone;
  const std::string name = resolve(page);
  const page_state* state = surfaces(name);
  if (!tileset)
    tileset = cached_tileset();
  if (!state || state->buildings.empty() || !tileset)
    return kNone;
  page_state& kept = states_[name];
  const auto stamp = std::tuple{static_cast<const void*>(tileset), tileset->revision(), state->buildings_revision};
  if (!kept.building_cells || kept.building_stamp != stamp) {
    std::vector<wall_write> stored;
    for (const face_ref& at : state->buildings)
      for_each_chunk(
          [&](tile_coord chunk, const int32_t* ids) {
            for (int32_t i = 0; i < kTileChunkCells; ++i)
              if (ids[i])
                stored.push_back({{chunk.x * kTileChunkSize + i % kTileChunkSize,
                                      chunk.y * kTileChunkSize + i / kTileChunkSize},
                    at, ids[i]});
          },
          name, at);
    kept.building_cells = std::make_shared<const building_index>(std::move(stored), *tileset);
    kept.building_stamp = stamp;
  }
  return *kept.building_cells;
}

uint64_t tilemap_component::chunk_revision(tile_coord chunk, face_ref at) const {
  const page_state* state = ensure_index(active_page());
  if (!state)
    return 0;
  auto it = state->index.find({chunk.x, chunk.y, static_cast<int32_t>(at.face), at.level});
  return it == state->index.end() ? 0 : it->second.revision;
}

std::optional<std::array<int32_t, 4>> tilemap_component::bounds(const page_ref& page, face_ref at) const {
  std::optional<std::array<int32_t, 4>> out;
  for_each_chunk(
      [&](tile_coord chunk, const int32_t* ids) {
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
      },
      page, at);
  if (out && is_building(at.face)) // the cells they cover
    for (const placed_building& b : buildings(nullptr, page).all())
      if (b.face() == at) {
        (*out)[2] = std::max((*out)[2], b.at.x + b.size[0] - 1);
        (*out)[3] = std::max((*out)[3], b.at.y + b.size[1] - 1);
      }
  return out;
}

tile_edge tilemap_component::world_to_edge(const tileset_asset* tileset, vec2 world) const {
  const vec2 local = inverse_transform(world_transform(tileset)).apply(world);
  const vec2 size = grid(tileset).cell_size();
  const float x = size.x > 0 ? local.x / size.x : 0.0f;
  const float y = size.y > 0 ? local.y / size.y : 0.0f;
  const tile_coord cell{static_cast<int32_t>(std::floor(x)), static_cast<int32_t>(std::floor(y))};
  const float fx = x - std::floor(x), fy = y - std::floor(y);
  const float nearest = std::min({fx, 1.0f - fx, fy, 1.0f - fy});
  if (nearest == 1.0f - fy)
    return {cell, tile_face::south};
  if (nearest == fy)
    return {cell, tile_face::north};
  if (nearest == fx)
    return {cell, tile_face::west};
  return {cell, tile_face::east};
}

// ── Mirroring ────────────────────────────────────────────────────────────────

vec2 tilemap_component::flip_pivot() const {
  field* f = cached_field(*this, flip_pivot_field_, "flip_pivot"_key);
  return f ? read_vec2_or(f, vec2{0.0f, 0.0f}) : vec2{0.0f, 0.0f};
}

void tilemap_component::center_flip_pivot(const tileset_asset* tileset) {
  const tile_grid g = grid(tileset);
  std::vector<std::string> pages = page_names();
  pages.insert(pages.begin(), std::string{});
  std::optional<rect> all;
  for (const std::string& name : pages)
    for_each_chunk(
        [&](tile_coord chunk, const int32_t* ids) {
          for (int32_t i = 0; i < kTileChunkCells; ++i) {
            if (!ids[i])
              continue;
            const rect cell = g.cell_bounds(
                {chunk.x * kTileChunkSize + i % kTileChunkSize, chunk.y * kTileChunkSize + i / kTileChunkSize});
            if (!all) {
              all = cell;
              continue;
            }
            all->min = {std::min(all->min.x, cell.min.x), std::min(all->min.y, cell.min.y)};
            all->max = {std::max(all->max.x, cell.max.x), std::max(all->max.y, cell.max.y)};
          }
        },
        name);
  const vec2 size = g.cell_size();
  std::vector<float> pivot{0.0f, 0.0f};
  if (all && size.x > 0 && size.y > 0)
    pivot = {(all->min.x + all->max.x) * 0.5f / size.x, (all->min.y + all->max.y) * 0.5f / size.y};
  *ensured_field(*this, flip_pivot_field_, "flip_pivot"_key) = pivot;
  mark_owner_dirty();
}

transform2d tilemap_component::mirror(const tileset_asset* tileset) const {
  transform2d m;
  const bool x = flip_x();
  const bool y = flip_y();
  if (!x && !y)
    return m;
  if (has_structure()) {
    if (!warned_flip_)
      log_warning(kLogScene, "tilemap: a map with walls, ramps or upper levels ignores flip_x and flip_y");
    warned_flip_ = true;
    return m;
  }
  const vec2 size = cell_size(tileset ? tileset : tileset_.get());
  const vec2 pivot = flip_pivot();
  if (x) {
    m.m00 = -1.0f;
    m.tx = 2.0f * pivot.x * size.x;
  }
  if (y) {
    m.m11 = -1.0f;
    m.ty = 2.0f * pivot.y * size.y;
  }
  return m;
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
  const std::string& path = tileset_path();
  // Scripts, bindings and animations write the field without set_tileset().
  if (tileset_ && path != tileset_source_) {
    tileset_.reset();
    atlas_.reset();
    ++revision_;
    mark_owner_dirty();
  }
  if (!tileset_) {
    if (path.empty())
      return nullptr;
    try {
      tileset_ = std::dynamic_pointer_cast<tileset_asset>(manager.load(path, "TilesetAsset"_key));
      tileset_source_ = path;
    } catch (const std::runtime_error&) {
      return nullptr;  // sandbox-escaping path
    }
  }
  return tileset_.get();
}

void tilemap_component::use_assets(std::shared_ptr<tileset_asset> tileset, std::shared_ptr<atlas_asset> atlas) {
  tileset_ = std::move(tileset);
  tileset_source_ = tileset_path();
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

vec2 tilemap_component::authored_cell_size(const tileset_asset* tileset) const {
  vec2 size{0.0f, 0.0f};
  if (field* f = cached_field(*this, cell_size_field_, "cell_size"_key))
    size = read_vec2_or(f, vec2{0.0f, 0.0f});
  if (size.x <= 0.0f || size.y <= 0.0f)
    size = tileset ? tileset->definition().grid.tile_size : vec2{32.0f, 32.0f};
  return size;
}

const scene* tilemap_component::grid_scene() const {
  object* obj = owner();
  if (!obj)
    return nullptr;
  auto parent_ud = std::dynamic_pointer_cast<object_parent>(obj->getUserdata());
  return parent_ud && parent_ud->owning_layer ? parent_ud->owning_layer->owning_scene() : nullptr;
}

bool tilemap_component::on_scene_grid() const {
  if (tile_sprite_)
    return false; // moves freely (spec/56_scene_grid/DESIGN.md 3.5)
  return grid_scene() != nullptr;
}

int32_t tilemap_component::divisions(const tileset_asset* tileset) const {
  if (!tileset)
    tileset = cached_tileset();
  const scene* sc = grid_scene();
  const int32_t asked = cell_divisions();
  int32_t n = 1;
  if (asked > 0) {
    n = std::clamp(asked, 1, 8);
  } else if (sc) {
    const float authored = authored_cell_size(tileset).y;
    n = authored > 0.0f ? std::clamp(static_cast<int32_t>(std::lround(sc->cell_size() / authored)), 1, 8) : 1;
  }
  // Walls, ramps and levels are whole scene cells (spec/57 DESIGN 3.2).
  const bool structure = has_structure();
  if (structure)
    n = 1;
  const bool loading = tileset ? tileset->state() == "loading"_key : !tileset_path().empty();
  if (sc && !warned_grid_cell_ && !loading) { // the tile size is not known before
    // The authored cell (legacy "cell_size" or the tile size) is only a hint
    // on the scene grid; say so once when it does not fit.
    const vec2 authored = authored_cell_size(tileset);
    const float cell = sc->cell_size() / static_cast<float>(n);
    if (std::abs(authored.x - cell) > 1e-3f || std::abs(authored.y - cell) > 1e-3f ||
        (structure && asked > 1)) {
      warned_grid_cell_ = true;
      log_warning(kLogScene,
          "tilemap: cell " + std::to_string(authored.x) + "x" + std::to_string(authored.y) +
              " does not divide the scene cell " + std::to_string(sc->cell_size()) + "; using " +
              std::to_string(cell) + (structure ? " (a map with walls uses the scene cell)" : "") +
              " (spec/56_scene_grid)");
    }
  }
  return n;
}

vec2 tilemap_component::cell_size(const tileset_asset* tileset) const {
  if (!tileset)
    tileset = cached_tileset();
  if (on_scene_grid()) {
    const float cell = grid_scene()->cell_size() / static_cast<float>(divisions(tileset));
    return {cell, cell};
  }
  return authored_cell_size(tileset);
}

grid_cell tilemap_component::grid_origin(const tileset_asset* tileset) const {
  if (!tileset)
    tileset = cached_tileset();
  object* obj = owner();
  if (!obj)
    return {};
  const transform2d world = obj->world_transform();
  const vec2 cell = cell_size(tileset);
  const auto snap = [](double v, float c) {
    return static_cast<int32_t>(std::clamp(std::round(v / (c > 0.0f ? c : 1.0f)), -1.0e9, 1.0e9));
  };
  return {snap(world.tx, cell.x), snap(world.ty, cell.y),
      snap(static_cast<double>(height_of(*obj)), cell.y)};
}

float tilemap_component::level_unit() const {
  if (const scene* sc = grid_scene())
    return sc->cell_size();
  const float h = authored_cell_size(cached_tileset()).y;
  return h > 0.0f ? h : 32.0f;
}

int32_t tilemap_component::row_slice(const tileset_asset* tileset, int32_t row) const {
  const float centre = (static_cast<float>(row) + 0.5f) * grid(tileset).cell_size().y;
  return grid_index(world_transform(tileset).apply({0.0f, centre}).y, level_unit());
}

int32_t tilemap_component::grid_level(const tileset_asset* tileset) const {
  if (!tileset)
    tileset = cached_tileset();
  if (!on_scene_grid()) {
    object* obj = owner();
    return obj ? static_cast<int32_t>(std::floor(height_of(*obj) / level_unit() + 0.5f)) : 0;
  }
  const int32_t n = divisions(tileset);
  const int32_t z = grid_origin(tileset).z;
  return z >= 0 ? z / n : -((-z + n - 1) / n);
}

tile_grid tilemap_component::grid(const tileset_asset* tileset) const {
  return tile_grid{cell_size(tileset)};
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

float tilemap_component::grid_elevation(const tileset_asset* tileset) const {
  if (!tileset)
    tileset = cached_tileset();
  if (!on_scene_grid()) {
    object* obj = owner();
    return obj ? height_of(*obj) / level_unit() : 0.0f;
  }
  return static_cast<float>(grid_origin(tileset).z) / static_cast<float>(divisions(tileset));
}

float placed_height(const object& obj) {
  if (auto* map = obj.component_as<tilemap_component>()) {
    map->bind_owner(const_cast<object&>(obj));
    return map->grid_elevation() * map->level_unit();
  }
  return height_of(obj);
}

transform2d tilemap_component::snapped(const transform2d& base, const tileset_asset* tileset) const {
  if (!on_scene_grid())
    return base;
  if (!warned_grid_transform_ &&
      (std::abs(base.m00 - 1.0f) > 1e-4f || std::abs(base.m11 - 1.0f) > 1e-4f || std::abs(base.m01) > 1e-4f ||
          std::abs(base.m10) > 1e-4f)) {
    warned_grid_transform_ = true;
    log_warning(kLogScene, "tilemap: a map on the scene grid ignores its object's rotation and scale "
                           "(spec/56_scene_grid)");
  }
  const vec2 cell = cell_size(tileset);
  const auto snap = [](float v, float c) { return c > 0.0f ? static_cast<float>(std::round(v / c)) * c : v; };
  return transform2d{1.0f, 0.0f, 0.0f, 1.0f, snap(base.tx, cell.x), snap(base.ty, cell.y)};
}

transform2d tilemap_component::world_transform(const tileset_asset* tileset) const {
  object* obj = owner();
  const transform2d base = snapped(obj ? obj->world_transform() : transform2d{}, tileset);
  return flip_x() || flip_y() ? transform2d::compose(base, mirror(tileset)) : base;
}

transform2d tilemap_component::draw_transform(const tileset_asset* tileset) const {
  object* obj = owner();
  const transform2d base = snapped(obj ? obj->draw_transform() : transform2d{}, tileset);
  return flip_x() || flip_y() ? transform2d::compose(base, mirror(tileset)) : base;
}

tile_coord tilemap_component::world_to_cell(const tileset_asset* tileset, vec2 world) const {
  return grid(tileset).local_to_cell(inverse_transform(world_transform(tileset)).apply(world));
}

vec2 tilemap_component::cell_to_world(const tileset_asset* tileset, tile_coord c) const {
  return world_transform(tileset).apply(grid(tileset).cell_centre(c));
}

color4 tilemap_component::color() const {
  field* f = cached_field(*this, color_field_, "color"_key);
  return f ? static_cast<color4>(color4_field_view(*f)) : color4{1.0f, 1.0f, 1.0f, 1.0f};
}

void tilemap_component::mark_owner_chunks_dirty(const std::vector<tile_coord>& chunks) const {
  object* obj = owner();
  if (!obj)
    return;
  auto parent_ud = std::dynamic_pointer_cast<object_parent>(obj->getUserdata());
  if (parent_ud && parent_ud->owning_layer)
    parent_ud->owning_layer->mark_tilemap_chunks_dirty(*obj, chunks);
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

tilemap_component::page_ref page_param(const dynamic& p) {
  const field* f = p.findField("page"_key);
  if (!f || !f->is<std::string>())
    return std::nullopt;
  return f->as<std::string>();
}

/// @brief The `"face"` / `"level"` arguments (default: the floor).
/// @throws std::runtime_error for an unknown face.
face_ref face_param(const dynamic& p) {
  const int32_t level = p.get_as<int32_t>("level"_key, 0);
  const field* f = p.findField("face"_key);
  if (f && f->is<std::string>() && !f->as<std::string>().empty()) {
    // Packed blocks and buildings, as the editor's undo steps write them back.
    for (int face = static_cast<int>(tile_face::block); face <= static_cast<int>(tile_face::building_east); ++face)
      if (f->as<std::string>() == tile_face_name(static_cast<tile_face>(face)))
        return {static_cast<tile_face>(face), level};
    const auto at = parse_face_ref(f->as<std::string>(), level);
    if (!at)
      throw std::runtime_error("genie::tilemap_component: unknown face \"" + f->as<std::string>() + "\"");
    return *at;
  }
  return {tile_face::floor, level};
}

/// @brief Writes @p id to @p cells of a wall face and replies like painting.
dynamic set_wall(tilemap_component& tm, const std::vector<tile_coord>& cells, int32_t id,
    const tilemap_component::page_ref& page, face_ref at) {
  paint_result r;
  for (tile_coord c : cells)
    if (tm.get_tile(c, page, at) != id) {
      r.cells.push_back(c);
      r.ids.push_back(id);
    }
  tm.set_tiles(r.cells, r.ids, page, at);
  dynamic out;
  out["cells"_key] = pack_cells(r.cells);
  out["ids"_key] = r.ids;
  out["unresolved"_key] = pack_cells(r.unresolved);
  return out;
}

/// @brief Applies @p writes to the active page and replies like painting.
dynamic write_faces(tilemap_component& tm, const std::vector<wall_write>& writes) {
  paint_result r;
  for (const wall_write& w : writes) {
    if (tm.get_tile(w.cell, std::nullopt, w.at) == w.value)
      continue;
    tm.set_tiles({w.cell}, {w.value}, std::nullopt, w.at);
    r.cells.push_back(w.cell);
    r.ids.push_back(w.value);
  }
  dynamic out;
  out["cells"_key] = pack_cells(r.cells);
  out["ids"_key] = r.ids;
  out["unresolved"_key] = pack_cells(r.unresolved);
  return out;
}

/// @brief The cells of the unbroken run of one value along the wall line
///        through @p at_cell.
std::vector<tile_coord> wall_run(const tilemap_component& tm, tile_coord at_cell,
    const tilemap_component::page_ref& page, face_ref at) {
  constexpr int32_t kMaxRun = 4096;
  const int32_t value = tm.get_tile(at_cell, page, at);
  const tile_coord step = at.face == tile_face::west || at.face == tile_face::east ? tile_coord{0, 1} : tile_coord{1, 0};
  std::vector<tile_coord> run{at_cell};
  if (!value)
    return run; // an empty line has no ends
  for (int sign : {-1, 1})
    for (int32_t i = 1; i < kMaxRun; ++i) {
      const tile_coord c{at_cell.x + sign * i * step.x, at_cell.y + sign * i * step.y};
      if (tm.get_tile(c, page, at) != value)
        break;
      run.push_back(c);
    }
  return run;
}

/// @brief Makes a page the active one while painting on it, then puts the
///        former page back.
class page_scope {
 public:
  page_scope(tilemap_component& map, const tilemap_component::page_ref& page) : map_(map), former_(map.page()) {
    if (page)
      map_.set_page(*page);
  }
  ~page_scope() {
    map_.set_page(former_);
  }
  page_scope(const page_scope&) = delete;
  page_scope& operator=(const page_scope&) = delete;

 private:
  tilemap_component& map_;
  std::string former_;
};

/// @brief The building the `"name"`, `"facing"`, `"x"`, `"y"` and `"level"`
///        arguments describe.
/// @throws std::runtime_error for an unknown name or facing, or a map that
///         takes no structure.
placed_building building_param(tilemap_component& tm, const tileset_asset& ts, const dynamic& p) {
  const std::string name = p.get_as<std::string>("name"_key, "");
  const tile_group* group = find_building(ts, name);
  if (!group)
    throw std::runtime_error("genie::tilemap_component: the tileset has no building \"" + name + "\"");
  const std::string facing = p.get_as<std::string>("facing"_key, "South");
  const auto turns = parse_building_facing(facing);
  if (!turns)
    throw std::runtime_error("genie::tilemap_component: unknown facing \"" + facing + "\" (South, West, North, East)");
  if (!tm.takes_structure(&ts))
    throw std::runtime_error("genie::tilemap_component: this map takes no buildings (subdivided or a tile sprite)");
  const tile_coord at = coord_param(p);
  return make_building(*group, at, p.get_as<int32_t>("level"_key, 0), *turns,
      pick_variant(*group, p.get_as<int32_t>("variant"_key, -1), at, tm.seed()));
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
          attr<Category>("Tiles"), attr<Order>(0),
          attr<Hidden>(),  // assigned through the Inspector's drop slot
          attr<AssetRef>("TilesetAsset", "set_tileset")});
  proto->addField(
      "cell_size"_rkey,
      field{
          std::vector<float>{0.0f, 0.0f},
          attr<DisplayName>("Cell Size"),
          attr<Description>("World size of one cell's bounding box; [0, 0] uses the tileset's tile size. On the "
                            "scene grid only a hint for Cell Divisions: orthogonal maps take the scene's cell."),
          attr<Category>("Tiles"), attr<Order>(1)});
  proto->addField(
      "cell_divisions"_rkey,
      field{int32_t{0}, attr<DisplayName>("Cell Divisions"),
          attr<Description>("Map cells per scene cell along each axis (1..8), so detail tiles can be smaller "
                            "than the scene grid's cell; 0 picks it from the cell size or the tileset's tile "
                            "size. A map with walls, ramps or upper levels uses 1 (spec/57_one_tilemap_model)."),
          attr<Category>("Tiles"), attr<Order>(1)});
  proto->addField(
      "chunks"_rkey,
      field{
          dynamic_ptr{},
          attr<DisplayName>("Chunks"),
          attr<Description>("Tile ids in 16x16 chunks: [cx, cy, 256 ids row-major], 0 = empty. Edit with the tile "
                            "tool or set_tiles."),
          attr<Category>("Tiles"), attr<Order>(4),
          attr<Hidden>(),
          attr<ScriptReadOnly>()});
  // Pages (spec/45_animated_tilemap/DESIGN.md section 3.1).
  proto->addField(
      "page"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Page"),
          attr<Description>("The page shown: drawn, collided and painted. Empty is the default page."),
          attr<Category>("Pages"), attr<Order>(5),
          attr<Hidden>(),  // the Inspector draws a dropdown of the pages
          attr<Replicated>(),
          attr<Animatable>(),
          attr<ScriptSetter>("set_page")});
  proto->addField(
      "pages"_rkey,
      field{
          dynamic_ptr{},
          attr<DisplayName>("Pages"),
          attr<Description>("The named pages, {name, chunks} each. Manage them with add_page and friends."),
          attr<Category>("Pages"), attr<Order>(6),
          attr<Hidden>(),
          attr<ScriptReadOnly>()});
  // Playback (section 3.2).
  proto->addField(
      "loop"_rkey,
      field{
          true,
          attr<DisplayName>("Loop"),
          attr<Description>("True: tiles animate forever. False: play once, then hold each tile's "
                            "last frame."),
          attr<Category>("Animation"), attr<Order>(12),
          attr<Replicated>()});
  proto->addField(
      "playing"_rkey,
      field{
          true,
          attr<DisplayName>("Playing"),
          attr<Description>("False pauses the tile animations."),
          attr<Category>("Animation"), attr<Order>(13),
          attr<Replicated>()});
  proto->addField(
      "time_offset"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Time Offset"),
          attr<Description>("Seconds the looping tile animations run ahead. Give maps drawn side by side (the "
                            "trees of a forest) different offsets so they do not animate in step. Ignored "
                            "when Loop is off."),
          attr<Category>("Animation"), attr<Step>(0.1), attr<Order>(14),
          attr<Replicated>()});
  // Mirroring (section 3.3).
  proto->addField(
      "flip_x"_rkey,
      field{
          false,
          attr<DisplayName>("Flip X"),
          attr<Description>("Mirror the whole map left to right."),
          attr<Category>("Mirroring"), attr<Order>(9),
          attr<Replicated>()});
  proto->addField(
      "flip_y"_rkey,
      field{
          false,
          attr<DisplayName>("Flip Y"),
          attr<Description>("Mirror the whole map upside down."),
          attr<Category>("Mirroring"), attr<Order>(10),
          attr<Replicated>()});
  proto->addField(
      "flip_pivot"_rkey,
      field{
          std::vector<float>{0.0f, 0.0f},
          attr<DisplayName>("Flip Pivot"),
          attr<Description>("The point mirrored around, in cells from the map origin."),
          attr<Category>("Mirroring"), attr<Order>(11),
          attr<Replicated>()});
  proto->addField(
      "color"_rkey,
      field{
          std::vector<float>{1.0f, 1.0f, 1.0f, 1.0f},
          attr<DisplayName>("Color"),
          attr<Description>("Tint multiplied into every tile."),
          attr<Category>("Appearance"), attr<Order>(7),
          attr<ColorField>()});
  proto->addField(
      "emissive"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Emissive"),
          attr<Description>("0 = lit, 1 = unlit full albedo."),
          attr<Range>(0.0, 1.0),
          attr<Step>(0.01),
          attr<Category>("Appearance"), attr<Order>(8)});
  add_texture_filter_field(*proto, "Appearance", 8);
  proto->addField(
      "collision"_rkey,
      field{
          true,
          attr<DisplayName>("Collision"),
          attr<Description>("Build static physics bodies from tiles whose collision property is not None."),
          attr<Category>("Physics"), attr<Order>(18)});
  proto->addField(
      "friction"_rkey,
      field{
          float{0.6f},
          attr<DisplayName>("Friction"),
          attr<Description>("Box2D friction of the tile collision bodies."),
          attr<Range>(0.0, 10.0),
          attr<Step>(0.01),
          attr<Category>("Physics"), attr<Order>(19)});
  proto->addField(
      "restitution"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Restitution"),
          attr<Description>("Box2D restitution of the tile collision bodies."),
          attr<Range>(0.0, 1.0),
          attr<Step>(0.01),
          attr<Category>("Physics"), attr<Order>(20)});
  proto->addField(
      "seed"_rkey,
      field{
          int32_t{0},
          attr<DisplayName>("Seed"),
          attr<Description>("Random seed for group painting; change and repaint to re-roll variants."),
          attr<Category>("Tiles"), attr<Order>(2)});

  // Shadows (spec/33_2d_shadows/DESIGN.md section 5.3): one setting for the
  // whole map. Defaults keep tilemaps the floor they were before.
  proto->addField(
      "cast_shadows"_rkey,
      field{
          false,
          attr<DisplayName>("Cast Shadows"),
          attr<Description>("Every tile throws a shadow (its image's silhouette) from every light that has "
                            "\"Cast Shadows\" on. Only for a TileSpriteComponent (upright tiles)."),
          attr<Category>("Shadows"),
          attr<Order>(14)});
  proto->addField(
      "receive_shadows"_rkey,
      field{
          true,
          attr<DisplayName>("Receive Shadows"),
          attr<Description>("Shadows falling on the tiles darken them."),
          attr<Category>("Shadows"),
          attr<Order>(15)});
  proto->addField(
      "occlusion"_rkey,
      field{
          true,
          attr<DisplayName>("Occludes Light"),
          attr<Description>("Tiles whose tileset \"occluder\" property is Full or Collision block light from "
                            "lights with \"Blocked By Occluders\" on. Tiles default to no occluder."),
          attr<Category>("Occlusion"),
          attr<Order>(30)});
  proto->addField(
      "light_mask"_rkey,
      field{
          int32_t{1},
          attr<DisplayName>("Light Mask"),
          attr<Description>("Bit mask: the occluder tiles block only lights whose Occlusion Mask shares a bit."),
          attr<Category>("Occlusion"),
          attr<Order>(31)});
  // Ambient occlusion (spec/60_tilemap_ambient_occlusion/DESIGN.md section 5).
  proto->addField(
      "ambient_occlusion"_rkey,
      field{
          false,
          attr<DisplayName>("Ambient Occlusion"),
          attr<Description>("Darken the edges and corners where this map's floors and walls meet. Floors and walls "
                            "must be in the same map. A tile's \"ambient_occluder\" property adjusts it."),
          attr<Category>("Ambient Occlusion"),
          attr<Order>(32)});
  proto->addField(
      "ao_strength"_rkey,
      field{
          float{0.5f},
          attr<DisplayName>("Strength"),
          attr<Description>("How much of the surface colour an edge loses."),
          attr<Range>(0.0, 1.0),
          attr<Step>(0.01),
          attr<Category>("Ambient Occlusion"),
          attr<Order>(33)});
  proto->addField(
      "ao_radius"_rkey,
      field{
          float{0.35f},
          attr<DisplayName>("Radius"),
          attr<Description>("Width of the darkening, in cells."),
          attr<Range>(0.05, 0.5),
          attr<Step>(0.01),
          attr<Category>("Ambient Occlusion"),
          attr<Order>(34)});
  // Walls (spec/53_view_directions/DESIGN.md section 3.3).
  proto->addField(
      "wall_thickness"_rkey,
      field{
          float{4.0f},
          attr<DisplayName>("Wall Thickness"),
          attr<Description>("Width of a wall's collision strip in world units."),
          attr<Range>(0.0, 1000.0),
          attr<Step>(0.5),
          attr<Category>("Walls"),
          attr<Order>(41)});
  proto->addField(
      "block_colors"_rkey,
      field{
          std::vector<float>{},
          attr<DisplayName>("Block Colors"),
          attr<Description>("Colors of the map's blocks, [r, g, b, ...] for colors 1, 2, ... (up to 63). Empty uses "
                            "the default set of 16."),
          attr<Category>("Tiles"), attr<Order>(3),
          attr<Hidden>()});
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
          attr<Order>(17)});

  // Script positional arguments per method (spec/23_scripting ScriptArgs).
  const std::map<std::string, std::vector<std::string>> script_args{
      {"set_tileset", {"name:str"}},
      {"get_tile", {"x:int", "y:int", "page:str", "face:str", "level:int"}},
      {"set_tiles", {"cells", "ids", "page:str", "face:str", "level:int"}},
      {"world_to_edge", {"x:float", "y:float"}},
      {"set_page", {"name:str"}},
      {"add_page", {"name:str", "index:int"}},
      {"duplicate_page", {"source:str", "name:str"}},
      {"rename_page", {"old_name:str", "name:str"}},
      {"remove_page", {"name:str"}},
      {"page_names", {}},
      {"center_flip_pivot", {}},
      {"restart", {}},
      {"paint_group", {"cells", "group:int"}},
      {"place_stamp", {"x:int", "y:int", "group:int", "variant:int", "level:int"}},
      {"erase", {"cells", "single_piece:bool", "page:str", "face:str", "level:int"}},
      {"fill", {"x:int", "y:int", "group:int", "tile:int", "page:str", "face:str", "level:int"}},
      {"stamp_at", {"x:int", "y:int"}},
      {"world_to_cell", {"x:float", "y:float"}},
      {"cell_to_world", {"x:int", "y:int"}},
      {"tile_property", {"x:int", "y:int", "name:str"}},
      {"bounds", {"page:str", "face:str", "level:int"}},
      {"get_block", {"x:int", "y:int", "level:int", "page:str"}},
      {"set_blocks", {"cells", "shape:str", "color:int", "turns:int", "level:int", "flipped:bool", "collision:str",
                         "sides:str", "page:str"}},
      {"block_height", {"x:float", "y:float", "level:int"}},
      {"place_building", {"x:int", "y:int", "name:str", "facing:str", "level:int", "variant:int", "page:str"}},
      {"can_place_building", {"x:int", "y:int", "name:str", "facing:str", "level:int", "page:str"}},
      {"remove_building", {"x:int", "y:int", "level:int", "page:str"}},
      {"get_building", {"x:int", "y:int", "level:int", "page:str"}},
      {"building_cells", {"page:str"}},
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
        r["tile"_key] = self_of(self).get_tile(coord_param(p), page_param(p), face_param(p));
        return r;
      },
      "Tile id at {x, y} of {page} (default: the active one; 0 = empty). Also takes {face} (floor, bottom, "
      "top, north, south, east, west, ramp_north, ramp_south, ramp_east, ramp_west) and {level}; 0 for a face the "
      "map cannot hold. Returns \"tile\".");
  method_of(
      "set_tiles",
      [](dynamic& self, const dynamic& p) -> dynamic {
        dynamic r;
        r["previous"_key] = self_of(self).set_tiles(
            unpack_cells(ints_param(p, "cells"_key)), ints_param(p, "ids"_key), page_param(p), face_param(p));
        return r;
      },
      "Write exact tile {ids} at {cells} (flat [x0, y0, x1, y1, ...]) of {page} (default: the active one). Returns "
      "\"previous\" ids. Also takes {face} and {level} on a map of whole scene cells (walls, ramps and "
      "upper levels; subdivided maps take level-0 floors only).");
  method_of(
      "get_block",
      [](dynamic& self, const dynamic& p) -> dynamic {
        const tilemap_component& map = self_of(self);
        const tile_coord c = coord_param(p);
        const int32_t level = p.get_as<int32_t>("level"_key, 0);
        const block_ref b = map.block_at(c, level, page_param(p));
        const uint8_t walls = map.thin_wall_sides(c, level, page_param(p));
        dynamic r;
        r["shape"_key] = std::string{b.thin() && !walls ? "" : block_shape_name(b.shape)};
        r["turns"_key] = static_cast<int32_t>(b.turns);
        r["flipped"_key] = b.flipped;
        r["collision"_key] = std::string{block_collision_name(b.collision)};
        r["color"_key] = static_cast<int32_t>(b.color);
        std::string sides;
        for (tile_face side : {tile_face::south, tile_face::west, tile_face::north, tile_face::east})
          if (walls & block_side_bit(side))
            sides += (sides.empty() ? "" : " ") + std::string{tile_face_name(side)};
        r["sides"_key] = sides;
        return r;
      },
      "The block at {x, y} of {level} (spec/71_block_shapes): \"shape\" (\"\" for none, \"thin_wall\", \"cube\", "
      "\"wedge\", ...), \"color\" (0 = none), \"turns\", \"flipped\", \"collision\" and a thin wall's \"sides\" (\"south west\").");
  method_of(
      "set_blocks",
      [](dynamic& self, const dynamic& p) -> dynamic {
        const std::string name = p.get_as<std::string>("shape"_key, "cube");
        const auto shape = name.empty() ? std::optional<uint16_t>{0} : parse_block_shape(name);
        if (!shape)
          throw std::runtime_error("genie::tilemap_component: unknown block shape \"" + name + "\"");
        block_ref b;
        if (!name.empty()) {
          b = {*shape, static_cast<uint8_t>(p.get_as<int32_t>("turns"_key, 0) & 3), p.get_as<bool>("flipped"_key, false),
              block_collision::standard, static_cast<uint8_t>(std::clamp(p.get_as<int32_t>("color"_key, 1), 0, 63))};
          const std::string mode = p.get_as<std::string>("collision"_key, "standard");
          const auto collision = parse_block_collision(mode);
          if (!collision)
            throw std::runtime_error("genie::tilemap_component: unknown block collision \"" + mode + "\"");
          b.collision = *collision;
          if (b.thin()) {
            b.turns = 0;
            b.flipped = false;
            std::istringstream sides(p.get_as<std::string>("sides"_key, "south west north east"));
            for (std::string side; sides >> side;)
              if (const auto face = parse_tile_face(side))
                b.shape |= block_side_bit(*face);
          }
        }
        self_of(self).set_blocks(unpack_cells(ints_param(p, "cells"_key)), p.get_as<int32_t>("level"_key, 0), b,
            page_param(p));
        return {};
      },
      "Fill {cells} (flat [x0, y0, ...]) of {level} with the block {shape} (\"cube\", \"wedge\", \"stairs\", "
      "\"cylinder\", ...; \"\" removes blocks) in {color} (1..63 of the map's palette, 0 = only tiles), turned "
      "{turns} quarters to the right. Also {flipped}, {collision} (standard, solid, from_tiles, none) and, for "
      "\"thin_wall\", its {sides} (\"south west\").");
  method_of(
      "block_height",
      [](dynamic& self, const dynamic& p) -> dynamic {
        dynamic r;
        r["height"_key] = self_of(self).block_height_at(
            {p.get_as<float>("x"_key, 0.0f), p.get_as<float>("y"_key, 0.0f)}, p.get_as<int32_t>("level"_key, 0));
        return r;
      },
      "World height of the surface at world point {x, y} on {level}: the top of the block or ramp there, else the "
      "level's floor. Returns \"height\".");
  method_of(
      "place_building",
      [](dynamic& self, const dynamic& p) -> dynamic {
        auto& tm = self_of(self);
        const page_scope scope{tm, page_param(p)};
        const auto& ts = loaded_tileset(tm);
        const placed_building b = building_param(tm, ts, p);
        const bool free = !building_blocked(tm.buildings(&ts), b);
        if (free)
          apply_writes(tm, building_writes(tm, b));
        dynamic r;
        r["placed"_key] = free;
        return r;
      },
      "Place the tileset's building {name} (spec/75_buildings) with the north-west of its cells at {x, y} of {level}, "
      "its front to {facing} (\"South\", \"West\", \"North\", \"East\"); {variant} -1 (default) picks one. It "
      "replaces blocks and walls in its box. Returns \"placed\": false, changing nothing, where another building is in "
      "the way.");
  method_of(
      "can_place_building",
      [](dynamic& self, const dynamic& p) -> dynamic {
        auto& tm = self_of(self);
        const page_scope scope{tm, page_param(p)};
        const auto& ts = loaded_tileset(tm);
        dynamic r;
        r["free"_key] = !building_blocked(tm.buildings(&ts), building_param(tm, ts, p));
        return r;
      },
      "Whether place_building would place {name} at {x, y} of {level}. Returns \"free\".");
  method_of(
      "remove_building",
      [](dynamic& self, const dynamic& p) -> dynamic {
        auto& tm = self_of(self);
        const page_scope scope{tm, page_param(p)};
        const placed_building* b =
            tm.buildings(&loaded_tileset(tm)).at(coord_param(p), p.get_as<int32_t>("level"_key, 0));
        if (b)
          apply_writes(tm, {{b->at, b->face(), 0}});
        dynamic r;
        r["removed"_key] = b != nullptr;
        return r;
      },
      "Remove the building covering {x, y} on {level}. Returns \"removed\".");
  method_of(
      "get_building",
      [](dynamic& self, const dynamic& p) -> dynamic {
        auto& tm = self_of(self);
        const placed_building* b = tm.buildings(&loaded_tileset(tm), page_param(p))
                                       .at(coord_param(p), p.get_as<int32_t>("level"_key, 0));
        dynamic r;
        if (!b)
          return r;
        r["name"_key] = b->group->name;
        r["facing"_key] = std::string{building_facing_name(b->turns)};
        r["variant"_key] = b->variant();
        r["x"_key] = b->at.x;
        r["y"_key] = b->at.y;
        r["level"_key] = b->level;
        r["size"_key] = std::vector<int32_t>(b->size.begin(), b->size.end());
        return r;
      },
      "The building covering {x, y} on {level}: \"name\", \"facing\", \"variant\", its north-west cell \"x\", \"y\", its "
      "lowest \"level\" and \"size\" [cells along x, along y, levels] as it stands. Nothing where there is none.");
  method_of(
      "building_cells",
      [](dynamic& self, const dynamic& p) -> dynamic {
        auto& tm = self_of(self);
        std::vector<int32_t> cells;
        for (const placed_building& b : tm.buildings(&loaded_tileset(tm), page_param(p)).all())
          cells.insert(cells.end(), {b.at.x, b.at.y, b.level});
        dynamic r;
        r["cells"_key] = cells;
        return r;
      },
      "Every building's north-west cell and lowest level. Returns \"cells\" [x, y, level, ...].");
  method_of(
      "set_page",
      [](dynamic& self, const dynamic& p) -> dynamic {
        self_of(self).set_page(p.get_as<std::string>("name"_key, ""));
        return {};
      },
      "Show page {name} (empty: the default page).");
  method_of(
      "add_page",
      [](dynamic& self, const dynamic& p) -> dynamic {
        const field* chunks = p.findField("chunks"_key);
        self_of(self).add_page(p.get_as<std::string>("name"_key, ""), p.get_as<int32_t>("index"_key, -1),
            chunks && chunks->is<dynamic_ptr>() ? chunks->as<dynamic_ptr>() : dynamic_ptr{});
        return {};
      },
      "Add page {name} at {index} (default: last), empty.");
  method_of(
      "duplicate_page",
      [](dynamic& self, const dynamic& p) -> dynamic {
        self_of(self).duplicate_page(p.get_as<std::string>("source"_key, ""), p.get_as<std::string>("name"_key, ""));
        return {};
      },
      "Add page {name} after page {source}, with its tiles.");
  method_of(
      "rename_page",
      [](dynamic& self, const dynamic& p) -> dynamic {
        self_of(self).rename_page(p.get_as<std::string>("old_name"_key, ""), p.get_as<std::string>("name"_key, ""));
        return {};
      },
      "Rename page {old_name} to {name}.");
  method_of(
      "remove_page",
      [](dynamic& self, const dynamic& p) -> dynamic {
        self_of(self).remove_page(p.get_as<std::string>("name"_key, ""));
        return {};
      },
      "Remove page {name}.");
  method_of(
      "page_names",
      [](dynamic& self, const dynamic&) -> dynamic {
        auto pages = dynamic_ptr{key_t{0U}, {}};
        size_t i = 0;
        for (const std::string& name : self_of(self).page_names())
          (*pages)[i++] = name;
        dynamic r;
        r["pages"_key] = pages;
        return r;
      },
      "The named pages, in order. Returns \"pages\".");
  method_of(
      "center_flip_pivot",
      [](dynamic& self, const dynamic&) -> dynamic {
        auto& tm = self_of(self);
        tm.center_flip_pivot(session_tileset(tm));
        return {};
      },
      "Set \"flip_pivot\" to the centre of the painted cells of all pages.");
  method_of(
      "restart",
      [](dynamic& self, const dynamic&) -> dynamic {
        self_of(self).restart();
        return {};
      },
      "Replay the active page from its first frame.");
  method_of(
      "paint_group",
      [](dynamic& self, const dynamic& p) -> dynamic {
        auto& tm = self_of(self);
        const page_scope scope{tm, page_param(p)};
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
        const page_scope scope{tm, page_param(p)};
        const auto& ts = loaded_tileset(tm);
        stamp_region region{};
        const std::vector<int32_t> given = ints_param(p, "region"_key);
        if (given.size() == region.size())
          std::copy(given.begin(), given.end(), region.begin());
        const tile_group* block = ts.group(p.get_as<int32_t>("group"_key, 0));
        if (block && block->block_depth) {
          if (!tm.takes_structure(&ts))
            throw std::runtime_error("genie::tilemap_component: a block stamp needs a map that takes walls");
          return write_faces(tm, place_wall_stamp(ts, coord_param(p), view_heading::north, block->id,
                                     p.get_as<int32_t>("variant"_key, -1), tm.seed(), region,
                                     p.get_as<int32_t>("level"_key, 0)));
        }
        return paint_reply(tm, place_stamp(tm, ts, coord_param(p), p.get_as<int32_t>("group"_key, 0),
            p.get_as<int32_t>("variant"_key, -1), tm.seed(), region));
      },
      "Place stamp group {group} (or its part {region} [col, row, cols, rows]) with its anchor at {x, y}; {variant} -1 (default) picks a random one. A block "
      "stamp stands on {level} (default 0) and takes a map with walls. Returns the "
      "changed \"cells\"/\"ids\".");
  method_of(
      "erase",
      [](dynamic& self, const dynamic& p) -> dynamic {
        auto& tm = self_of(self);
        if (const face_ref at = face_param(p); !at.is_default()) {
          const std::vector<tile_coord> cells = unpack_cells(ints_param(p, "cells"_key));
          const tileset_asset* ts = session_tileset(tm);
          if (!ts || p.get_as<bool>("single_piece"_key, false))
            return set_wall(tm, cells, 0, page_param(p), at);
          const page_scope scope{tm, page_param(p)};
          std::vector<wall_write> writes;
          for (tile_coord c : cells)
            writes.push_back({c, at, 0});
          return write_faces(tm, with_whole_blocks(tm, *ts, std::move(writes)));
        }
        const page_scope scope{tm, page_param(p)};
        const auto& ts = loaded_tileset(tm);
        return paint_reply(tm, erase_cells(tm, ts, unpack_cells(ints_param(p, "cells"_key)),
            !p.get_as<bool>("single_piece"_key, false)));
      },
      "Clear {cells}; a cell of an intact stamp or block clears the whole one unless {single_piece}. Returns the changed "
      "\"cells\"/\"ids\".");
  method_of(
      "fill",
      [](dynamic& self, const dynamic& p) -> dynamic {
        auto& tm = self_of(self);
        if (const face_ref at = face_param(p); !at.is_default()) {
          // A wall face fills the run of one value along its line.
          const int32_t tile = p.get_as<int32_t>("tile"_key, 0);
          if (!tile)
            throw std::runtime_error("genie::tilemap_component: filling a wall needs a tile");
          return set_wall(tm, wall_run(tm, coord_param(p), page_param(p), at), tile, page_param(p), at);
        }
        const page_scope scope{tm, page_param(p)};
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
        const std::string name = p.get_as<std::string>("name"_key, "");
        // Runtime state of a sibling vision map (spec/52_visibility), known
        // for empty cells too.
        if (name == "visible" || name == "explored" || name == "illuminated") {
          const object* owner = tm.owner();
          const auto* vm = owner ? dynamic_cast<const vision_map_component*>(
                                       owner->find_component("VisionMapComponent"_key))
                                 : nullptr;
          if (vm) {
            const tile_coord c = coord_param(p);
            r["value"_key] = name == "visible" ? vm->is_visible(c)
                : name == "explored"           ? vm->is_explored(c)
                                               : vm->is_illuminated(c);
          }
          return r;
        }
        tileset_asset* ts = session_tileset(tm);
        if (id && ts && ts->state() == "loaded"_key)
          if (auto v = ts->property(id, name))
            r["value"_key] = property_field(*v);
        return r;
      },
      "Resolved property {name} of the tile at {x, y}. Returns \"value\" (absent when empty). On a tilemap with a "
      "Vision Map, \"visible\", \"explored\" and \"illuminated\" are answered for any cell.");
  method_of(
      "bounds",
      [](dynamic& self, const dynamic& p) -> dynamic {
        dynamic r;
        if (auto b = self_of(self).bounds(page_param(p), face_param(p)))
          r["bounds"_key] = std::vector<int32_t>(b->begin(), b->end());
        return r;
      },
      "Inclusive used-cell bounds. Returns \"bounds\" [x0, y0, x1, y1] (absent when empty).");
  method_of(
      "world_to_edge",
      [](dynamic& self, const dynamic& p) -> dynamic {
        auto& tm = self_of(self);
        const tile_edge e = tm.world_to_edge(
            session_tileset(tm), {p.get_as<float>("x"_key, 0.0f), p.get_as<float>("y"_key, 0.0f)});
        dynamic r;
        r["cell"_key] = std::vector<int32_t>{e.cell.x, e.cell.y};
        r["face"_key] = std::string{tile_face_name(e.face)};
        return r;
      },
      "The wall slot nearest to world point {x, y}. Returns \"cell\" [x, y] and \"face\".");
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
