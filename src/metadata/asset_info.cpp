// MIT License © 2026 Binary Dice Games
/// @file asset_info.cpp
#include "src/metadata/asset_info.hpp"

#include "src/metadata/tags.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>

namespace bdg::genie::metadata {

namespace {

using ojson = nlohmann::ordered_json;

std::vector<std::string> str_array(const ojson& j) {
  std::vector<std::string> out;
  if (j.is_array())
    for (const auto& v : j)
      if (v.is_string())
        out.push_back(v.get<std::string>());
  return out;
}

std::string checked_text(const nlohmann::json& v, const char* name) {
  if (!v.is_string())
    throw std::invalid_argument(std::string{"'"} + name + "' must be a string");
  std::string s = v.get<std::string>();
  if (s.size() > kMaxText)
    throw std::invalid_argument(std::string{"'"} + name + "' is longer than 2000 characters");
  return s;
}

std::vector<std::string> checked_tags(const nlohmann::json& v, const char* name) {
  if (!v.is_array())
    throw std::invalid_argument(std::string{"'"} + name + "' must be an array of strings");
  std::vector<std::string> raw;
  for (const auto& t : v) {
    if (!t.is_string())
      throw std::invalid_argument(std::string{"'"} + name + "' must be an array of strings");
    raw.push_back(t.get<std::string>());
  }
  return normalize_tags(raw, true);
}

} // namespace

asset_info parse_asset_info(const std::string& text) {
  ojson j;
  try {
    j = ojson::parse(text);
  } catch (const std::exception& e) {
    throw info_error(std::string{"malformed .info file: "} + e.what());
  }
  if (!j.is_object())
    throw info_error("malformed .info file: not an object");
  if (j.value("format", 1) > 1)
    throw info_error("the .info file has a newer format than this build understands");
  asset_info info;
  info.description = j.value("description", std::string{});
  info.tags = normalize_tags(str_array(j.value("tags", ojson::array())));
  info.notes = j.value("notes", std::string{});
  info.related = str_array(j.value("related", ojson::array()));
  info.license = j.value("license", std::string{});
  info.authored_by = j.value("authored_by", std::string{"human"});
  if (j.contains("parts") && j["parts"].is_object())
    for (auto it = j["parts"].begin(); it != j["parts"].end(); ++it) {
      part_info p;
      p.description = it.value().value("description", std::string{});
      p.tags = normalize_tags(str_array(it.value().value("tags", ojson::array())));
      info.parts[it.key()] = std::move(p);
    }
  static const char* known[] = {"format", "description", "tags", "notes", "related", "license", "authored_by", "parts"};
  for (auto it = j.begin(); it != j.end(); ++it)
    if (std::find(std::begin(known), std::end(known), it.key()) == std::end(known))
      info.extra[it.key()] = it.value();
  return info;
}

asset_info read_asset_info(const std::filesystem::path& file) {
  std::error_code ec;
  if (!std::filesystem::is_regular_file(file, ec))
    return {};
  std::ifstream in(file, std::ios::binary);
  std::stringstream ss;
  ss << in.rdbuf();
  return parse_asset_info(ss.str());
}

std::string serialize_asset_info(const asset_info& info) {
  ojson j = ojson::object();
  j["format"] = 1;
  if (!info.description.empty())
    j["description"] = info.description;
  if (!info.tags.empty())
    j["tags"] = info.tags;
  if (!info.notes.empty())
    j["notes"] = info.notes;
  if (!info.related.empty())
    j["related"] = info.related;
  if (!info.license.empty())
    j["license"] = info.license;
  j["authored_by"] = info.authored_by;
  if (!info.parts.empty()) {
    ojson parts = ojson::object();
    for (const auto& [name, p] : info.parts) {
      ojson pj = ojson::object();
      if (!p.description.empty())
        pj["description"] = p.description;
      if (!p.tags.empty())
        pj["tags"] = p.tags;
      parts[name] = std::move(pj);
    }
    j["parts"] = std::move(parts);
  }
  for (auto it = info.extra.begin(); it != info.extra.end(); ++it)
    j[it.key()] = it.value();
  return j.dump(2) + "\n";
}

bool apply_patch(asset_info& info, const nlohmann::json& patch, const std::string& part) {
  if (!patch.is_object())
    throw std::invalid_argument("the patch must be an object");
  asset_info next = info;
  auto edit_tags = [&](std::vector<std::string>& tags) {
    if (patch.contains("tags"))
      tags = checked_tags(patch["tags"], "tags");
    if (patch.contains("add_tags")) {
      auto add = checked_tags(patch["add_tags"], "add_tags");
      auto merged = tags;
      merged.insert(merged.end(), add.begin(), add.end());
      tags = normalize_tags(merged, true);
    }
    if (patch.contains("remove_tags")) {
      for (const auto& r : checked_tags(patch["remove_tags"], "remove_tags"))
        tags.erase(std::remove(tags.begin(), tags.end(), r), tags.end());
    }
  };
  if (!part.empty()) {
    part_info& p = next.parts[part];
    if (patch.contains("description"))
      p.description = checked_text(patch["description"], "description");
    edit_tags(p.tags);
    if (p.description.empty() && p.tags.empty())
      next.parts.erase(part);
  } else {
    if (patch.contains("description"))
      next.description = checked_text(patch["description"], "description");
    if (patch.contains("notes"))
      next.notes = checked_text(patch["notes"], "notes");
    if (patch.contains("license"))
      next.license = checked_text(patch["license"], "license");
    edit_tags(next.tags);
    if (patch.contains("related")) {
      if (!patch["related"].is_array())
        throw std::invalid_argument("'related' must be an array of asset paths");
      next.related.clear();
      for (const auto& r : patch["related"]) {
        if (!r.is_string())
          throw std::invalid_argument("'related' must be an array of asset paths");
        next.related.push_back(r.get<std::string>());
      }
      if (next.related.size() > 16)
        throw std::invalid_argument("more than 16 related assets");
    }
  }
  if (patch.contains("authored_by")) {
    const std::string a = patch["authored_by"].is_string() ? patch["authored_by"].get<std::string>() : "";
    if (a != "human" && a != "ai")
      throw std::invalid_argument("'authored_by' must be \"human\" or \"ai\"");
    next.authored_by = a;
  }
  const bool changed = serialize_asset_info(next) != serialize_asset_info(info);
  info = std::move(next);
  return changed;
}

void write_asset_info(const std::filesystem::path& file, const asset_info& info) {
  namespace fs = std::filesystem;
  std::error_code ec;
  if (info.empty() && info.extra.empty()) {
    fs::remove(file, ec);
    return;
  }
  fs::create_directories(file.parent_path(), ec);
  const fs::path tmp = file.string() + ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out)
      throw std::runtime_error("cannot write " + tmp.string());
    out << serialize_asset_info(info);
  }
  fs::rename(tmp, file, ec);
  if (ec) {
    fs::remove(file, ec);
    fs::rename(tmp, file, ec);
    if (ec)
      throw std::runtime_error("cannot replace " + file.string());
  }
}

} // namespace bdg::genie::metadata
