// MIT License © 2026 Binary Dice Games
/// @file sketch_library.cpp
/// @brief Symbol library manifest and search (spec/32_sketch_layer/DESIGN.md 7).
#include "src/sketch/sketch_library.hpp"

#include "src/sketch/sketch_symbols.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

namespace bdg::genie {

namespace fs = std::filesystem;

namespace {

std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
  return s;
}

std::string titled(std::string stem) {
  std::replace(stem.begin(), stem.end(), '_', ' ');
  std::replace(stem.begin(), stem.end(), '-', ' ');
  if (!stem.empty())
    stem[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(stem[0])));
  return stem;
}

std::vector<std::string> tokens(const std::string& q) {
  std::vector<std::string> out;
  std::string cur;
  for (char c : q) {
    if (std::isalnum(static_cast<unsigned char>(c)))
      cur += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    else if (!cur.empty()) {
      out.push_back(cur);
      cur.clear();
    }
  }
  if (!cur.empty())
    out.push_back(cur);
  return out;
}

} // namespace

std::size_t sketch_library::load(const std::vector<fs::path>& roots) {
  entries_.clear();
  warnings_.clear();
  std::map<std::string, std::size_t> by_id;
  auto put = [&](sketch_symbol_entry e) {
    if (auto it = by_id.find(e.id); it != by_id.end()) {
      entries_[it->second] = std::move(e); // later root overrides
    } else {
      by_id[e.id] = entries_.size();
      entries_.push_back(std::move(e));
    }
  };

  for (const auto& root : roots) {
    std::error_code ec;
    if (!fs::is_directory(root, ec))
      continue;
    std::set<fs::path> manifest_files;
    fs::path manifest = root / "manifest.json";
    if (fs::is_regular_file(manifest, ec)) {
      try {
        std::ifstream in(manifest);
        nlohmann::json j = nlohmann::json::parse(in);
        for (const auto& s : j.value("symbols", nlohmann::json::array())) {
          sketch_symbol_entry e;
          e.id = s.value("id", std::string{});
          fs::path file = root / s.value("file", std::string{});
          if (e.id.empty() || !fs::is_regular_file(file, ec)) {
            warnings_.push_back("manifest entry '" + e.id + "' in " + root.string() + " names a missing file");
            continue;
          }
          e.file = fs::weakly_canonical(file, ec);
          e.name = s.value("name", titled(file.stem().string()));
          e.category = s.value("category", std::string{"Other"});
          e.tags = s.value("tags", std::vector<std::string>{});
          if (s.contains("default_size") && s["default_size"].is_array() && s["default_size"].size() == 2) {
            e.default_size[0] = s["default_size"][0].get<float>();
            e.default_size[1] = s["default_size"][1].get<float>();
          }
          e.default_role = s.value("default_role", std::string{});
          e.description = s.value("description", std::string{});
          manifest_files.insert(e.file);
          put(std::move(e));
        }
      } catch (const std::exception& ex) {
        warnings_.push_back("cannot read " + manifest.string() + ": " + ex.what());
      }
    }
    // SVGs the manifest does not mention still appear.
    for (const auto& entry : fs::recursive_directory_iterator(root, ec)) {
      if (!entry.is_regular_file() || entry.path().extension() != ".svg")
        continue;
      fs::path canon = fs::weakly_canonical(entry.path(), ec);
      if (manifest_files.count(canon))
        continue;
      sketch_symbol_entry e;
      e.id = "lib:" + entry.path().stem().string();
      e.file = canon;
      e.name = titled(entry.path().stem().string());
      fs::path rel = fs::relative(entry.path().parent_path(), root, ec);
      e.category = (rel.empty() || rel == ".") ? "Other" : titled(rel.begin()->string());
      put(std::move(e));
    }
  }

  std::map<std::string, fs::path> index;
  for (const auto& e : entries_)
    index[e.id] = e.file;
  sketch_set_symbol_paths(std::move(index));
  return entries_.size();
}

const sketch_symbol_entry* sketch_library::find(const std::string& id) const {
  for (const auto& e : entries_)
    if (e.id == id)
      return &e;
  return nullptr;
}

std::vector<std::string> sketch_library::categories() const {
  std::vector<std::string> out;
  for (const auto& e : entries_)
    if (std::find(out.begin(), out.end(), e.category) == out.end())
      out.push_back(e.category);
  return out;
}

std::vector<const sketch_symbol_entry*> sketch_library::search(const std::string& query, const std::string& category) const {
  auto toks = tokens(query);
  std::vector<std::pair<int, const sketch_symbol_entry*>> scored;
  for (const auto& e : entries_) {
    if (!category.empty() && lower(e.category) != lower(category))
      continue;
    std::string name = lower(e.name + " " + e.id);
    std::string tags;
    for (const auto& t : e.tags)
      tags += lower(t) + " ";
    std::string desc = lower(e.description);
    int score = 0;
    bool all = true;
    for (const auto& t : toks) {
      int s = 0;
      if (name.find(t) != std::string::npos)
        s = 3;
      else if (tags.find(t) != std::string::npos)
        s = 2;
      else if (desc.find(t) != std::string::npos)
        s = 1;
      if (!s) {
        all = false;
        break;
      }
      score += s;
    }
    if (all && !toks.empty() && toks.size() == 1 && (lower(e.name) == toks[0] || lower(e.id) == "lib:" + toks[0]))
      score += 5; // an exact name or id beats a partial hit
    if (all)
      scored.emplace_back(score, &e);
  }
  std::stable_sort(scored.begin(), scored.end(), [](const auto& a, const auto& b) {
    return a.first != b.first ? a.first > b.first : a.second->name < b.second->name;
  });
  std::vector<const sketch_symbol_entry*> out;
  for (auto& p : scored)
    out.push_back(p.second);
  return out;
}

} // namespace bdg::genie
