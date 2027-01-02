// MIT License © 2026 Binary Dice Games
/// @file baked_atlas.cpp
#include "src/baked/baked_atlas.hpp"
#include "src/baked/baked_tree.hpp"
#include "src/math/direction_set.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <iterator>
#include <map>
#include <numeric>
#include <set>
#include <stdexcept>
#include <unordered_map>

namespace bdg::genie::baked {

using namespace bdg::bison;
using json = nlohmann::json;

namespace {

constexpr format kAtlasFormat{{'G', 'A', 'T', 'L'}, kAtlasFormatVersion, "atlas"};

/// Numbers stored per direction set: seven of its fields, then the first image
/// of each slot.
constexpr size_t kSetFields = 7;
constexpr size_t kSetInts = kSetFields + kDirectionSlots;

/// The members of a set being built, by their slot: an image range each.
struct set_members {
  std::array<atlas_sequence_record, kDirectionSlots> ranges{};
  uint16_t slots = 0;
  bool mirror = false;
  bool declared = false;
};

/// (set name, animated) -> members; ordered, so the sets come out sorted.
using set_map = std::map<std::pair<std::string, bool>, set_members>;

/// An image's collider values as it is drawn, mirrored or not.
std::optional<atlas_collider_record> drawn_collider(const atlas_image_record& img, bool mirrored) {
  auto c = img.collider;
  if (c && mirrored && !c->values.empty()) {
    const float width = c->shape == "box" && c->values.size() == 4 ? c->values[2] : 0.0f;
    c->values[0] = static_cast<float>(img.w) - c->values[0] - width;
  }
  return c;
}

/// Compares every slot with slot 0, frame by frame.
void set_flags(const atlas_data& data, atlas_set_record& set) {
  set.same_box = set.same_collider = true;
  for (int32_t frame = 0; frame < set.count; ++frame) {
    const auto shown = [&](size_t slot) -> const atlas_image_record& {
      return data.images[static_cast<size_t>(set.first[slot] + frame)];
    };
    const auto mirrored = [&](size_t slot) { return (set.mirrored >> slot & 1) != 0; };
    const auto pivot_x = [&](size_t slot) { return mirrored(slot) ? 1.0f - shown(slot).pivot_x : shown(slot).pivot_x; };
    for (size_t slot = 1; slot < kDirectionSlots; ++slot) {
      if (shown(slot).w != shown(0).w || shown(slot).h != shown(0).h || shown(slot).pivot_y != shown(0).pivot_y ||
          pivot_x(slot) != pivot_x(0))
        set.same_box = false;
      if (drawn_collider(shown(slot), mirrored(slot)) != drawn_collider(shown(0), mirrored(0)))
        set.same_collider = false;
    }
  }
  set.same_collider = set.same_collider && set.same_box;
}

/// Groups the direction-named images and animations of @p data into sets.
void build_sets(atlas_data& data, const std::vector<atlas_direction_rule>& rules, std::vector<std::string>* warnings) {
  set_map sets;
  std::map<std::string, bool> declared; // name -> has a member, or needs none
  for (const atlas_direction_rule& rule : rules)
    declared[rule.image] = !rule.required;

  const auto add = [&](const std::string& name, bool animated, int32_t first, int32_t count) {
    // A declared set takes its members first, whatever else the name reads as;
    // of several, the one that leaves the longest direction.
    auto rule = declared.end();
    size_t rule_slot = 0;
    for (size_t slot = 0; slot < kDirectionNames.size(); ++slot) {
      const std::string ending = "-" + std::string{kDirectionNames[slot]};
      if (!name.ends_with(ending))
        continue;
      const auto found = declared.find(name.substr(0, name.size() - ending.size()));
      if (found != declared.end() && (rule == declared.end() || found->first.size() < rule->first.size())) {
        rule = found;
        rule_slot = slot;
      }
    }
    if (rule != declared.end()) {
      rule->second = true;
      set_members& set = sets[{rule->first, animated}];
      set.declared = true;
      set.slots = static_cast<uint16_t>(set.slots | 1u << rule_slot);
      set.ranges[rule_slot] = {name, first, count};
      return;
    }
    if (const auto split = split_direction(name)) {
      set_members& set = sets[{std::string{split->first}, animated}];
      set.slots = static_cast<uint16_t>(set.slots | 1u << split->second);
      set.ranges[static_cast<size_t>(split->second)] = {name, first, count};
    }
  };
  std::set<std::string> stills, animations;
  for (size_t i = 0; i < data.images.size(); ++i) {
    if (data.images[i].frame >= 0)
      continue; // a frame belongs to its animation
    stills.insert(data.images[i].name);
    add(data.images[i].name, false, static_cast<int32_t>(i), 1);
  }
  for (const atlas_sequence_record& s : data.sequences) {
    animations.insert(s.name);
    add(s.name, true, s.first, s.count);
  }
  for (const auto& [name, used] : declared)
    if (!used)
      throw std::runtime_error("\"directions\" entry \"" + name + "\" matches no image");
  for (const atlas_direction_rule& rule : rules)
    for (const bool animated : {false, true})
      if (const auto it = sets.find({rule.image, animated}); it != sets.end())
        it->second.mirror = rule.mirror;

  const auto warn = [&](const std::string& text) {
    if (warnings)
      warnings->push_back(text);
  };
  data.sets.clear();
  for (const auto& [key, members] : sets) {
    const auto& [name, animated] = key;
    const std::string what = std::string{animated ? "animation" : "image"} + " \"" + name + "\"";
    if (!members.declared && std::popcount(members.slots) < 2)
      continue;
    if ((animated ? animations : stills).contains(name)) {
      warn(what + " exists, so its -<direction> variants form no set: rename it or them");
      continue;
    }
    const atlas_sequence_record* reference = nullptr;
    bool same_frames = true;
    for (const atlas_sequence_record& range : members.ranges) {
      if (range.count == 0)
        continue;
      if (!reference)
        reference = &range;
      same_frames = same_frames && range.count == reference->count;
      for (int32_t f = 0; same_frames && f < range.count; ++f)
        same_frames = data.images[static_cast<size_t>(range.first + f)].frame ==
            data.images[static_cast<size_t>(reference->first + f)].frame;
    }
    if (!same_frames) {
      warn("the directions of " + what + " have different frame numbers and form no set");
      continue;
    }
    atlas_set_record set;
    set.name = name;
    set.animated = animated;
    set.count = reference->count;
    const auto sources = fill_direction_slots(members.slots, members.mirror);
    for (size_t slot = 0; slot < kDirectionSlots; ++slot) {
      set.first[slot] = members.ranges[static_cast<size_t>(sources[slot].slot)].first;
      if (sources[slot].mirrored)
        set.mirrored = static_cast<uint16_t>(set.mirrored | 1u << slot);
      const int opposite = (kDirectionSlots - static_cast<int>(slot)) % kDirectionSlots;
      if ((members.slots >> slot & 1) != 0 || (members.mirror && (members.slots >> opposite & 1) != 0))
        set.members = static_cast<uint16_t>(set.members | 1u << slot);
    }
    set.directions = directions_shown(members.slots);
    set_flags(data, set);
    data.sets.push_back(std::move(set));
  }
}

} // namespace

void build_atlas_tables(
    atlas_data& data, const std::vector<atlas_direction_rule>& rules, std::vector<std::string>* warnings) {
  // Of images with one name the last wins, as in a map.
  std::unordered_map<std::string, size_t> last;
  for (size_t i = 0; i < data.images.size(); ++i)
    last[data.images[i].name] = i;
  // Each animation goes where its first image is.
  std::vector<std::vector<atlas_image_record>> groups;
  std::unordered_map<std::string, size_t> group_of;
  for (size_t i = 0; i < data.images.size(); ++i) {
    atlas_image_record& img = data.images[i];
    if (img.name.empty() || img.page < 0 || img.w <= 0 || img.h <= 0 || last[img.name] != i)
      continue;
    if (!img.anim.empty()) {
      const auto [it, added] = group_of.try_emplace(img.anim, groups.size());
      if (!added) {
        groups[it->second].push_back(std::move(img));
        continue;
      }
    }
    groups.emplace_back().push_back(std::move(img));
  }
  data.images.clear();
  data.sequences.clear();
  for (auto& group : groups) {
    std::sort(group.begin(), group.end(), [](const atlas_image_record& a, const atlas_image_record& b) {
      return a.frame != b.frame ? a.frame < b.frame : a.name < b.name;
    });
    if (!group.front().anim.empty())
      data.sequences.push_back(
          {group.front().anim, static_cast<int32_t>(data.images.size()), static_cast<int32_t>(group.size())});
    std::move(group.begin(), group.end(), std::back_inserter(data.images));
  }
  std::sort(data.sequences.begin(), data.sequences.end(),
      [](const atlas_sequence_record& a, const atlas_sequence_record& b) { return a.name < b.name; });
  data.images_by_name.resize(data.images.size());
  std::iota(data.images_by_name.begin(), data.images_by_name.end(), 0);
  std::sort(data.images_by_name.begin(), data.images_by_name.end(), [&](int32_t a, int32_t b) {
    return data.images[static_cast<size_t>(a)].name < data.images[static_cast<size_t>(b)].name;
  });
  build_sets(data, rules, warnings);
}

std::vector<uint8_t> encode_atlas(const atlas_data& data) {
  auto root = node();
  (*root)[key_t{"page_width"}] = data.page_width;
  (*root)[key_t{"page_height"}] = data.page_height;
  (*root)[key_t{"filter"}] = data.filter;
  (*root)[key_t{"mip_levels"}] = data.mip_levels;
  (*root)[key_t{"albedo_pages"}] = data.albedo_pages;
  (*root)[key_t{"normal_pages"}] = data.normal_pages;
  (*root)[key_t{"images"}] = make_list(data.images, [](const atlas_image_record& img) {
    auto n = node();
    (*n)[key_t{"name"}] = img.name;
    (*n)[key_t{"rect"}] = std::vector<int32_t>{img.page, img.x, img.y, img.w, img.h};
    (*n)[key_t{"anim"}] = img.anim;
    (*n)[key_t{"frame"}] = img.frame;
    (*n)[key_t{"pivot"}] = std::vector<float>{img.pivot_x, img.pivot_y};
    if (img.slice) {
      auto s = node();
      (*s)[key_t{"source"}] = img.slice->source;
      (*s)[key_t{"grid"}] = std::vector<int32_t>{img.slice->col, img.slice->row, img.slice->cols, img.slice->rows};
      (*n)[key_t{"slice"}] = s;
    }
    if (img.border != std::array<int32_t, 4>{})
      (*n)[key_t{"border"}] = std::vector<int32_t>{img.border.begin(), img.border.end()};
    if (!img.points.empty())
      (*n)[key_t{"points"}] = make_list(img.points, [](const atlas_point_record& pt) {
        auto p = node();
        (*p)[key_t{"name"}] = pt.name;
        (*p)[key_t{"pos"}] = std::vector<float>{pt.x, pt.y};
        return p;
      });
    if (img.collider) {
      auto c = node();
      (*c)[key_t{"shape"}] = img.collider->shape;
      (*c)[key_t{"values"}] = img.collider->values;
      (*n)[key_t{"collider"}] = c;
    }
    if (img.occluder) {
      auto o = node();
      (*o)[key_t{"shape"}] = img.occluder->shape;
      (*o)[key_t{"values"}] = img.occluder->values;
      (*n)[key_t{"occluder"}] = o;
    }
    if (img.diamond)
      (*n)[key_t{"diamond"}] = true;
    return n;
  });
  (*root)[key_t{"images_by_name"}] = data.images_by_name;
  std::vector<std::string> names;
  std::vector<int32_t> ranges; // first and count of each sequence
  for (const atlas_sequence_record& s : data.sequences) {
    names.push_back(s.name);
    ranges.insert(ranges.end(), {s.first, s.count});
  }
  (*root)[key_t{"sequence_names"}] = make_string_list(names);
  (*root)[key_t{"sequences"}] = ranges;
  names.clear();
  std::vector<int32_t> sets; // kSetInts per set
  for (const atlas_set_record& s : data.sets) {
    names.push_back(s.name);
    sets.insert(sets.end(), {s.animated, s.count, s.mirrored, s.same_box, s.same_collider, s.directions, s.members});
    sets.insert(sets.end(), s.first.begin(), s.first.end());
  }
  (*root)[key_t{"set_names"}] = make_string_list(names);
  (*root)[key_t{"sets"}] = sets;
  return write(kAtlasFormat, *root);
}

atlas_data decode_atlas(const uint8_t* bytes, size_t size) {
  return decode(kAtlasFormat, bytes, size, [](const dynamic& root) {
    atlas_data data;
    data.page_width = get<int32_t>(root, "page_width");
    data.page_height = get<int32_t>(root, "page_height");
    data.filter = get<std::string>(root, "filter");
    data.mip_levels = get_or<int32_t>(root, "mip_levels", 0);
    data.albedo_pages = get<int32_t>(root, "albedo_pages");
    data.normal_pages = get<int32_t>(root, "normal_pages");
    read_list(root, "images", [&](const dynamic& n) {
      atlas_image_record img;
      img.name = get<std::string>(n, "name");
      const auto r = get<std::vector<int32_t>>(n, "rect");
      if (r.size() != 5)
        malformed("image rect");
      img.page = r[0];
      img.x = r[1];
      img.y = r[2];
      img.w = r[3];
      img.h = r[4];
      img.anim = get<std::string>(n, "anim");
      img.frame = get<int32_t>(n, "frame");
      const auto p = get<std::vector<float>>(n, "pivot");
      if (p.size() != 2)
        malformed("image pivot");
      img.pivot_x = p[0];
      img.pivot_y = p[1];
      if (n.findField(key_t{"slice"})) {
        const dynamic& s = child(n, "slice");
        atlas_slice_record sl;
        sl.source = get<std::string>(s, "source");
        const auto g = get<std::vector<int32_t>>(s, "grid");
        if (g.size() != 4)
          malformed("slice grid");
        sl.col = g[0];
        sl.row = g[1];
        sl.cols = g[2];
        sl.rows = g[3];
        img.slice = sl;
      }
      if (n.findField(key_t{"border"})) {
        const auto b = get<std::vector<int32_t>>(n, "border");
        if (b.size() != 4)
          malformed("image border");
        std::copy(b.begin(), b.end(), img.border.begin());
      }
      if (n.findField(key_t{"points"}))
        read_list(n, "points", [&](const dynamic& p) {
          atlas_point_record pt;
          pt.name = get<std::string>(p, "name");
          const auto pos = get<std::vector<float>>(p, "pos");
          if (pos.size() != 2)
            malformed("point position");
          pt.x = pos[0];
          pt.y = pos[1];
          img.points.push_back(std::move(pt));
        });
      if (n.findField(key_t{"collider"})) {
        const dynamic& c = child(n, "collider");
        atlas_collider_record col;
        col.shape = get<std::string>(c, "shape");
        col.values = get<std::vector<float>>(c, "values");
        img.collider = std::move(col);
      }
      if (n.findField(key_t{"occluder"})) {
        const dynamic& o = child(n, "occluder");
        atlas_occluder_record occ;
        occ.shape = get<std::string>(o, "shape");
        occ.values = get<std::vector<float>>(o, "values");
        img.occluder = std::move(occ);
      }
      img.diamond = n.findField(key_t{"diamond"}) != nullptr;
      data.images.push_back(std::move(img));
    });
    // Readers index these tables without looking again.
    const auto count = static_cast<int32_t>(data.images.size());
    data.images_by_name = get<std::vector<int32_t>>(root, "images_by_name");
    if (data.images_by_name.size() != data.images.size() ||
        std::any_of(data.images_by_name.begin(), data.images_by_name.end(), [&](int32_t i) { return i < 0 || i >= count; }))
      malformed("name table");
    const std::vector<std::string> names = read_string_list(root, "sequence_names");
    const auto ranges = get<std::vector<int32_t>>(root, "sequences");
    if (ranges.size() != names.size() * 2)
      malformed("sequences");
    for (size_t i = 0; i < names.size(); ++i) {
      const int32_t first = ranges[2 * i], frames = ranges[2 * i + 1];
      if (first < 0 || frames <= 0 || first > count - frames)
        malformed("sequence range");
      data.sequences.push_back({names[i], first, frames});
    }
    const std::vector<std::string> set_names = read_string_list(root, "set_names");
    const auto sets = get<std::vector<int32_t>>(root, "sets");
    if (sets.size() != set_names.size() * kSetInts)
      malformed("direction sets");
    for (size_t i = 0; i < set_names.size(); ++i) {
      const int32_t* v = &sets[i * kSetInts];
      atlas_set_record set{
          set_names[i], v[0] != 0, v[1], {}, static_cast<uint16_t>(v[2]), static_cast<uint16_t>(v[6]), v[5], v[3] != 0, v[4] != 0};
      std::copy(v + kSetFields, v + kSetInts, set.first.begin());
      for (const int32_t first : set.first)
        if (first < 0 || set.count <= 0 || first > count - set.count)
          malformed("direction set range");
      data.sets.push_back(std::move(set));
    }
    return data;
  });
}

atlas_data atlas_from_json(const std::string& text) {
  json doc;
  try {
    doc = json::parse(text);
  } catch (const std::exception& e) {
    throw std::runtime_error(std::string{"invalid JSON ("} + e.what() + ")");
  }
  if (!doc.is_object())
    throw std::runtime_error("an atlas manifest must be a JSON object");
  atlas_data data;
  auto int_of = [](const json& j, const char* key, int32_t fallback) {
    auto it = j.find(key);
    return it != j.end() && it->is_number_integer() ? it->get<int32_t>() : fallback;
  };
  auto str_of = [](const json& j, const char* key, const std::string& fallback) {
    auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : fallback;
  };
  const int32_t square = int_of(doc, "page_size", 0);
  data.page_width = int_of(doc, "page_width", square);
  data.page_height = int_of(doc, "page_height", square);
  if (data.page_width <= 0 || data.page_height <= 0)
    throw std::runtime_error("\"page_size\", or \"page_width\" and \"page_height\", must be positive integers");
  data.filter = str_of(doc, "filter", "linear");
  data.mip_levels = int_of(doc, "mip_levels", 0);
  if (auto c = doc.find("channels"); c != doc.end() && c->is_object()) {
    data.albedo_pages = int_of(*c, "albedo", 0);
    data.normal_pages = int_of(*c, "normal", 0);
  }
  if (auto images = doc.find("images"); images != doc.end() && images->is_array()) {
    for (const auto& e : *images) {
      if (!e.is_object())
        continue;
      atlas_image_record img;
      img.name = str_of(e, "name", "");
      img.page = int_of(e, "page", -1);
      img.x = int_of(e, "x", 0);
      img.y = int_of(e, "y", 0);
      img.w = int_of(e, "w", 0);
      img.h = int_of(e, "h", 0);
      img.anim = str_of(e, "anim", "");
      img.frame = int_of(e, "frame", -1);
      if (auto p = e.find("pivot"); p != e.end() && p->is_array() && p->size() == 2 && (*p)[0].is_number() &&
          (*p)[1].is_number()) {
        img.pivot_x = (*p)[0].get<float>();
        img.pivot_y = (*p)[1].get<float>();
      }
      if (auto s = e.find("slice"); s != e.end() && s->is_object())
        img.slice = atlas_slice_record{
            str_of(*s, "source", ""), int_of(*s, "col", -1), int_of(*s, "row", -1), int_of(*s, "cols", 0),
            int_of(*s, "rows", 0)};
      if (auto b = e.find("border"); b != e.end() && b->is_array() && b->size() == 4)
        for (size_t k = 0; k < 4; ++k)
          img.border[k] = (*b)[k].is_number() ? (*b)[k].get<int32_t>() : 0;
      if (auto pts = e.find("points"); pts != e.end() && pts->is_array())
        for (const auto& pt : *pts) {
          auto pos = pt.is_object() ? pt.find("pivot") : pt.end();
          if (!pt.is_object() || pos == pt.end() || !pos->is_array() || pos->size() != 2)
            continue;
          img.points.push_back({str_of(pt, "name", ""), (*pos)[0].get<float>(), (*pos)[1].get<float>()});
        }
      if (auto c = e.find("collider"); c != e.end() && c->is_object() && c->contains("values"))
        img.collider = atlas_collider_record{str_of(*c, "shape", ""), (*c)["values"].get<std::vector<float>>()};
      if (auto o = e.find("occluder"); o != e.end() && o->is_object() && o->contains("values"))
        img.occluder = atlas_occluder_record{str_of(*o, "shape", ""), (*o)["values"].get<std::vector<float>>()};
      img.diamond = e.value("diamond", false);
      data.images.push_back(std::move(img));
    }
  }
  std::vector<atlas_direction_rule> rules;
  if (auto d = doc.find("directions"); d != doc.end() && d->is_array())
    for (const auto& e : *d)
      if (e.is_object())
        rules.push_back({str_of(e, "image", ""), e.value("mirror", false)});
  build_atlas_tables(data, rules);
  return data;
}

} // namespace bdg::genie::baked
