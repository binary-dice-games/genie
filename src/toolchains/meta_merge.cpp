// MIT License © 2026 Binary Dice Games
/// @file meta_merge.cpp
#include "src/toolchains/meta_merge.hpp"

#include <algorithm>
#include <functional>
#include <utility>

namespace bdg::genie::toolchains {

namespace {

using ojson = nlohmann::ordered_json;
using value = std::optional<ojson>; ///< `nullopt`: not there.
using entries = std::vector<std::pair<std::string, ojson>>;

bool same(const value& a, const value& b) {
  return a.has_value() == b.has_value() && (!a || same_json(*a, *b));
}

entries keys_of(const value& v) {
  entries out;
  if (v && v->is_object())
    for (const auto& [key, item] : v->items())
      out.emplace_back(key, item);
  return out;
}

/// The entries of array @p v by identity; `nullopt` if one has none or shares
/// it. Something else than an array has no entries.
std::optional<entries> named_entries(const value& v) {
  entries out;
  if (!v || !v->is_array())
    return out;
  for (const auto& item : *v) {
    std::string id;
    if (item.is_object())
      for (const char* key : {"image", "name", "role"})
        if (const auto it = item.find(key); it != item.end() && it->is_string() && !it->get_ref<const std::string&>().empty())
          id += (id.empty() ? "" : ",") + it->get<std::string>();
    if (id.empty() || std::any_of(out.begin(), out.end(), [&](const auto& e) { return e.first == id; }))
      return std::nullopt;
    out.emplace_back(id, item);
  }
  return out;
}

value find(const entries& list, const std::string& id) {
  for (const auto& [key, item] : list)
    if (key == id)
      return item;
  return std::nullopt;
}

value merge(const value& base, const value& mine, const value& theirs, const std::string& path,
    std::vector<std::string>& conflicts);

/// Merges entry by entry: mine in their order, then the new ones.
entries merge_entries(const entries& base, const entries& mine, const entries& theirs,
    const std::function<std::string(const std::string&)>& path_of, std::vector<std::string>& conflicts) {
  entries out;
  for (const auto& [id, item] : mine)
    if (auto merged = merge(find(base, id), item, find(theirs, id), path_of(id), conflicts))
      out.emplace_back(id, std::move(*merged));
  for (const auto& [id, item] : theirs)
    if (!find(mine, id))
      if (auto merged = merge(find(base, id), std::nullopt, item, path_of(id), conflicts))
        out.emplace_back(id, std::move(*merged));
  return out;
}

value merge(const value& base, const value& mine, const value& theirs, const std::string& path,
    std::vector<std::string>& conflicts) {
  if (same(mine, theirs) || same(theirs, base))
    return mine;
  if (same(mine, base))
    return theirs;
  if (mine && theirs && mine->is_object() && theirs->is_object()) {
    const std::string prefix = path.empty() ? "" : path + ".";
    ojson out = ojson::object();
    for (auto& [key, item] : merge_entries(keys_of(base), keys_of(mine), keys_of(theirs),
             [&](const std::string& key) { return prefix + key; }, conflicts))
      out[key] = std::move(item);
    return out;
  }
  if (mine && theirs && mine->is_array() && theirs->is_array()) {
    const auto b = named_entries(base), m = named_entries(mine), t = named_entries(theirs);
    if (b && m && t) {
      ojson out = ojson::array();
      for (auto& [id, item] :
          merge_entries(*b, *m, *t, [&](const std::string& id) { return path + "[" + id + "]"; }, conflicts))
        out.push_back(std::move(item));
      return out;
    }
  }
  conflicts.push_back(path);
  return mine;
}

} // namespace

bool same_json(const ojson& a, const ojson& b) {
  // An ordered_json object compares its keys in order; a json one does not.
  return nlohmann::json(a) == nlohmann::json(b);
}

ojson merge_meta(const std::optional<ojson>& base, const ojson& mine, const ojson& theirs,
    std::vector<std::string>& conflicts) {
  return merge(base ? base : value{ojson::object()}, mine, theirs, "", conflicts).value_or(ojson::object());
}

} // namespace bdg::genie::toolchains
