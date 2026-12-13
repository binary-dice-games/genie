// MIT License © 2026 Binary Dice Games
/// @file sprite_meta.cpp
#include "src/editor/sprite_meta.hpp"

#include "src/editor/asset_settings_commands.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/server/genie_context.hpp"

#include <cmath>
#include <fstream>
#include <iterator>
#include <map>
#include <vector>

namespace bdg::genie {

namespace sprite_meta {

namespace {

/// @brief @p v rounded to 1/100: an integer when whole, so hand-edited
///        files stay readable.
ojson number(float v) {
  const double r = std::round(static_cast<double>(v) * 100.0) / 100.0;
  if (r == std::floor(r) && std::abs(r) < 1e9)
    return static_cast<int64_t>(r);
  return r;
}

bool is_entry(const ojson& e, const std::string& image) {
  return e.is_object() && e.value("image", std::string{}) == image;
}

/// The exact `"pivots"` entry of (@p image, @p name), or null.
ojson* find_pivot(ojson& meta, const std::string& image, const std::string& name) {
  auto it = meta.find("pivots");
  if (it == meta.end() || !it->is_array())
    return nullptr;
  for (auto& e : *it)
    if (is_entry(e, image) && e.value("name", std::string{}) == name)
      return &e;
  return nullptr;
}

} // namespace

bool has_pivot(const ojson& meta, const std::string& image, const std::string& name) {
  return find_pivot(const_cast<ojson&>(meta), image, name) != nullptr;
}

void set_pivot(ojson& meta, const std::string& image, const std::string& name, vec2 px) {
  ojson* e = find_pivot(meta, image, name);
  if (!e) {
    if (!meta.contains("pivots") || !meta["pivots"].is_array())
      meta["pivots"] = ojson::array();
    ojson entry = ojson::object();
    entry["image"] = image;
    if (!name.empty())
      entry["name"] = name;
    meta["pivots"].push_back(std::move(entry));
    e = &meta["pivots"].back();
  }
  e->erase("pivot");
  (*e)["pivot_px"] = ojson::array({number(px.x), number(px.y)});
}

bool remove_pivot(ojson& meta, const std::string& image, const std::string& name) {
  auto it = meta.find("pivots");
  if (it == meta.end() || !it->is_array())
    return false;
  for (auto e = it->begin(); e != it->end(); ++e)
    if (is_entry(*e, image) && e->value("name", std::string{}) == name) {
      it->erase(e);
      if (it->empty())
        meta.erase("pivots");
      return true;
    }
  return false;
}

bool rename_pivot(ojson& meta, const std::string& image, const std::string& from, const std::string& to) {
  if (to.empty() || from.empty() || find_pivot(meta, image, to))
    return false;
  ojson* e = find_pivot(meta, image, from);
  if (!e)
    return false;
  (*e)["name"] = to;
  return true;
}

std::string unused_pivot_name(const ojson& meta, const std::string& image, const atlas_image_entry* entry) {
  auto used = [&](const std::string& n) {
    if (has_pivot(meta, image, n))
      return true;
    if (entry)
      for (const auto& p : entry->points)
        if (p.name == n)
          return true;
    return false;
  };
  if (!used("pivot"))
    return "pivot";
  for (int i = 2;; ++i)
    if (!used("pivot" + std::to_string(i)))
      return "pivot" + std::to_string(i);
}

bool has_collider(const ojson& meta, const std::string& image) {
  auto it = meta.find("colliders");
  if (it == meta.end() || !it->is_array())
    return false;
  for (const auto& e : *it)
    if (is_entry(e, image))
      return true;
  return false;
}

void set_collider(ojson& meta, const std::string& image, const std::optional<atlas_collider>& collider) {
  if (!meta.contains("colliders") || !meta["colliders"].is_array())
    meta["colliders"] = ojson::array();
  ojson& list = meta["colliders"];
  bool others = false;
  for (auto e = list.begin(); e != list.end();) {
    if (is_entry(*e, image)) {
      e = list.erase(e);
    } else {
      others = true;
      ++e;
    }
  }
  ojson entry = ojson::object();
  entry["image"] = image;
  if (!collider) {
    // Without an entry a base or animation entry would still apply.
    if (!others) {
      meta.erase("colliders");
      return;
    }
    entry["none"] = true;
  } else if (collider->shape == atlas_collider::kind::Box) {
    const rect& b = collider->box;
    entry["box_px"] = ojson::array({number(b.min.x), number(b.min.y), number(b.max.x - b.min.x), number(b.max.y - b.min.y)});
  } else {
    entry["circle_px"] = ojson::array({number(collider->centre.x), number(collider->centre.y), number(collider->radius)});
  }
  list.push_back(std::move(entry));
}

namespace {

/// How specifically a `.meta` entry's `"image"` matches @p image: exact 3,
/// its animation 2, its base name 1, not at all 0.
int rank_of(const ojson& e, const std::string& image, const std::string& anim) {
  const std::string rule = e.is_object() ? e.value("image", std::string{}) : std::string{};
  if (rule.empty())
    return 0;
  if (rule == image)
    return 3;
  if (rule == anim)
    return 2;
  // The base name is the part of the image's name before a '_'.
  return image.rfind(rule + "_", 0) == 0 ? 1 : 0;
}

/// @p e[key] as @p n numbers, else empty.
std::vector<float> numbers(const ojson& e, const char* key, size_t n) {
  auto it = e.find(key);
  if (it == e.end() || !it->is_array() || it->size() != n)
    return {};
  std::vector<float> out;
  for (const auto& v : *it) {
    if (!v.is_number())
      return {};
    out.push_back(v.get<float>());
  }
  return out;
}

} // namespace

void apply_to_entry(const ojson& meta, const std::string& image, atlas_image_entry& entry) {
  // Pieces of sliced images carry no authored pivots or collider.
  if (entry.slice)
    return;
  const vec2 size = entry.pixel_size;
  const auto normalized = [&](const ojson& e) -> std::optional<vec2> {
    if (auto px = numbers(e, "pivot_px", 2); !px.empty() && size.x > 0 && size.y > 0)
      return vec2{px[0] / size.x, px[1] / size.y};
    if (auto p = numbers(e, "pivot", 2); !p.empty())
      return vec2{p[0], p[1]};
    return std::nullopt;
  };

  std::map<std::string, std::pair<const ojson*, int>> pivots;
  if (auto it = meta.find("pivots"); it != meta.end() && it->is_array())
    for (const auto& e : *it)
      if (const int rank = rank_of(e, image, entry.anim); rank > 0) {
        auto& best = pivots[e.value("name", std::string{})];
        if (rank > best.second)
          best = {&e, rank};
      }
  const auto fallback = numbers(meta, "default_pivot", 2);
  entry.pivot = fallback.empty() ? vec2{0.5f, 0.5f} : vec2{fallback[0], fallback[1]};
  entry.points.clear();
  for (const auto& [name, best] : pivots) {
    const auto p = normalized(*best.first);
    if (!p)
      continue;
    if (name.empty())
      entry.pivot = *p;
    else
      entry.points.push_back({name, *p});
  }

  const ojson* collider = nullptr;
  int collider_rank = 0;
  if (auto it = meta.find("colliders"); it != meta.end() && it->is_array())
    for (const auto& e : *it)
      if (const int rank = rank_of(e, image, entry.anim); rank > collider_rank) {
        collider = &e;
        collider_rank = rank;
      }
  entry.collider.reset();
  if (!collider)
    return;
  atlas_collider c;
  if (auto b = numbers(*collider, "box_px", 4); !b.empty()) {
    c.box = rect{{b[0], b[1]}, {b[0] + b[2], b[1] + b[3]}};
    entry.collider = c;
  } else if (auto r = numbers(*collider, "circle_px", 3); !r.empty()) {
    c.shape = atlas_collider::kind::Circle;
    c.centre = {r[0], r[1]};
    c.radius = r[2];
    entry.collider = c;
  }
}

} // namespace sprite_meta

atlas_image_entry current_sprite_entry(context& ctx, const std::string& path, atlas_image_entry entry) {
  const auto hash = path.find('#');
  if (hash == std::string::npos || !ctx.editor_manager || !ctx.editor_manager->unbaked_assets().contains(path))
    return entry;
  const asset_files files = find_asset_files(ctx, path);
  if (auto meta = files.meta.empty() ? std::nullopt : read_json_file(files.meta))
    sprite_meta::apply_to_entry(*meta, path.substr(hash + 1), entry);
  return entry;
}

std::unique_ptr<editor_command> make_sprite_meta_command(context& ctx, const std::string& path,
    const std::string& setting, const std::function<bool(nlohmann::ordered_json& meta, const std::string& image)>& mutate) {
  const auto hash = path.find('#');
  if (hash == std::string::npos || hash + 1 >= path.size())
    return nullptr;
  const asset_files files = find_asset_files(ctx, path);
  if (files.meta.empty())
    return nullptr;
  auto doc = read_json_file(files.meta);
  if (!doc || !mutate(*doc, path.substr(hash + 1)))
    return nullptr;
  std::ifstream in(files.meta, std::ios::binary);
  std::string previous{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  std::vector<set_asset_files_command::change> changes{{files.meta, doc->dump(2) + "\n", std::move(previous)}};
  return std::make_unique<set_asset_files_command>(path, setting, std::move(changes), files.baked, files.meta);
}

} // namespace bdg::genie
