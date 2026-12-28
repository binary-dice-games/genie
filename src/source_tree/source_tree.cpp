// MIT License © 2026 Binary Dice Games
/// @file source_tree.cpp
#include "src/source_tree/source_tree.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace bdg::genie {

namespace fs = std::filesystem;

namespace {

std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

/// Absolute, normalized, without a trailing separator.
fs::path clean(const fs::path& p) {
  std::error_code ec;
  fs::path out = fs::absolute(p, ec).lexically_normal();
  if (!out.has_filename() && out.has_relative_path())
    out = out.parent_path();
  return out;
}

/// Whether @p inner is @p outer or lies below it.
bool contains(const fs::path& outer, const fs::path& inner) {
  const fs::path rel = inner.lexically_relative(outer);
  return !rel.empty() && *rel.begin() != "..";
}

bool overlaps(const fs::path& a, const fs::path& b) {
  // Through the file system too: a link or another spelling of one folder.
  std::error_code ec;
  const fs::path ca = fs::weakly_canonical(a, ec);
  const fs::path cb = fs::weakly_canonical(b, ec);
  return contains(a, b) || contains(b, a) || contains(ca, cb) || contains(cb, ca);
}

/// Folder names the engine writes into a resources folder itself, or never ships.
bool reserved_name(const std::string& name) {
  const std::string n = lower(name);
  return n == "genie" || n == "res" || n == "private" || n == "sketch_library";
}

bool valid_name(const std::string& name) {
  return !name.empty() && name.front() != '.' && std::all_of(name.begin(), name.end(), [](unsigned char c) {
    return std::isalnum(c) || c == '_' || c == '.' || c == '-';
  });
}

} // namespace

source_location source_tree::locate(const fs::path& rel) const {
  const fs::path normal = rel.lexically_normal();
  if (!folders_.empty() && !normal.empty() && normal.is_relative()) {
    const std::string first = normal.begin()->generic_string();
    for (const source_folder& f : folders_)
      if (f.name == first) {
        fs::path inside;
        for (auto it = std::next(normal.begin()); it != normal.end(); ++it)
          inside /= *it;
        return {f.dir, f.name + "/", inside};
      }
  }
  return {root_, {}, rel};
}

fs::path source_tree::resolve(const fs::path& rel) const {
  const source_location at = locate(rel);
  return at.rel.empty() ? at.dir : at.dir / at.rel;
}

fs::path source_tree::relative(const fs::path& file) const {
  const fs::path full = file.lexically_normal();
  for (const source_folder& f : folders_)
    if (contains(f.dir, full)) {
      const fs::path rel = full.lexically_relative(f.dir);
      return rel == "." ? fs::path{f.name} : fs::path{f.name} / rel;
    }
  if (root_.empty())
    return {};
  const auto below = [](const fs::path& rel) { return !rel.empty() && rel != "." && *rel.begin() != ".."; };
  if (const fs::path rel = full.lexically_relative(root_.lexically_normal()); below(rel))
    return rel;
  // Another spelling of the assets folder: a link, or relative against absolute.
  std::error_code ec;
  const fs::path rel = fs::relative(full, root_, ec);
  return below(rel) ? rel : fs::path{};
}

void source_tree::for_each_file(
    const std::function<void(const fs::path& file, const std::string& rel)>& fn, const std::string& under) const {
  const auto walk = [&](const fs::path& dir, const std::string& prefix, bool is_root) {
    std::error_code ec;
    for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
      // A folder of the assets folder hidden by an external one of its name.
      if (is_root && it.depth() == 0 && !folders_.empty() && it->is_directory(ec)) {
        const std::string name = it->path().filename().generic_string();
        if (std::any_of(folders_.begin(), folders_.end(), [&](const source_folder& f) { return f.name == name; }))
          it.disable_recursion_pending();
        continue;
      }
      if (it->is_regular_file(ec))
        fn(it->path(), prefix + it->path().lexically_relative(dir).generic_string());
    }
  };

  if (root_.empty())
    return;
  if (!under.empty()) {
    const source_location at = locate(under);
    const std::string prefix = fs::path(under).lexically_normal().generic_string();
    walk(at.rel.empty() ? at.dir : at.dir / at.rel, prefix.back() == '/' ? prefix : prefix + "/", false);
    return;
  }
  walk(root_, {}, true);
  for (const source_folder& f : folders_)
    walk(f.dir, f.name + "/", false);
}

std::vector<source_folder> parse_source_folders(const std::string& manifest_text, const fs::path& project_dir,
    const fs::path& assets_dir, const fs::path& resources_dir) {
  const auto doc = nlohmann::json::parse(manifest_text, nullptr, false);
  if (!doc.is_object() || !doc.contains("folders"))
    return {};
  const auto& list = doc["folders"];
  const auto bad = [](const std::string& what) -> std::runtime_error {
    return std::runtime_error("\"folders\": " + what);
  };
  if (!list.is_array())
    throw bad("must be an array");

  const fs::path assets = clean(assets_dir);
  const fs::path resources = clean(resources_dir);
  std::vector<source_folder> out;
  for (const auto& entry : list) {
    std::string path, name;
    if (entry.is_string()) {
      path = entry.get<std::string>();
    } else if (entry.is_object() && entry.contains("path") && entry["path"].is_string() &&
               (!entry.contains("name") || entry["name"].is_string())) {
      path = entry["path"].get<std::string>();
      name = entry.value("name", std::string{});
    } else {
      throw bad("each entry must be a path or {\"path\": ..., \"name\": ...}");
    }
    if (path.empty())
      throw bad("empty path");

    // JSON text is UTF-8 whatever the system's code page is.
    const fs::path dir = clean(project_dir / fs::path(std::u8string(path.begin(), path.end())));
    if (name.empty())
      name = dir.filename().string();
    if (!valid_name(name))
      throw bad("\"" + name + "\" is not a folder name (letters, digits, '_', '-' and '.'); give a \"name\"");
    if (reserved_name(name))
      throw bad("\"" + name + "\" is reserved by the engine; give another \"name\"");
    std::error_code ec;
    if (!fs::is_directory(dir, ec))
      throw bad("no folder " + dir.generic_string());
    if (overlaps(dir, assets) || overlaps(dir, resources))
      throw bad(path + " overlaps the project's assets or resources");
    if (fs::exists(assets / name, ec))
      throw bad("\"" + name + "\" already exists in " + assets.generic_string());
    for (const source_folder& other : out) {
      if (lower(other.name) == lower(name))
        throw bad("two folders are named \"" + name + "\"");
      if (overlaps(dir, other.dir))
        throw bad(path + " overlaps the folder \"" + other.name + "\"");
    }
    out.push_back({name, dir});
  }
  return out;
}

source_tree read_source_tree(const fs::path& assets_dir, const fs::path& project_dir) {
  if (assets_dir.empty())
    return {};
  const fs::path assets = clean(assets_dir);
  const fs::path project = project_dir.empty() ? assets.parent_path() : clean(project_dir);
  const fs::path manifest = project / "genie.project";
  std::ifstream in(manifest, std::ios::binary);
  if (!in)
    return assets_dir;
  std::ostringstream text;
  text << in.rdbuf();

  const auto doc = nlohmann::json::parse(text.str(), nullptr, false);
  if (!doc.is_object() || !doc.contains("folders"))
    return assets_dir;
  const auto dir_of = [&](const char* key, const char* dflt) {
    return clean(project / (doc.contains(key) && doc[key].is_string() ? doc[key].get<std::string>() : dflt));
  };
  const fs::path declared = dir_of("assets_dir", "assets");
  std::error_code ec;
  if (declared != assets && !fs::equivalent(declared, assets, ec))
    return assets_dir;
  try {
    return {assets_dir, parse_source_folders(text.str(), project, declared, dir_of("resources_dir", "resources"))};
  } catch (const std::runtime_error& e) {
    throw std::runtime_error(manifest.generic_string() + ": " + e.what());
  }
}

} // namespace bdg::genie
