// MIT License © 2026 Binary Dice Games
/// @file sprite_meta.cpp
#include "src/editor/sprite_meta.hpp"

#include "src/editor/asset_settings_commands.hpp"

#include <cmath>
#include <fstream>
#include <iterator>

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

} // namespace sprite_meta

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
