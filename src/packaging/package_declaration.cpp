// MIT License © 2026 Binary Dice Games
/**
 * @file package_declaration.cpp
 * @brief Package declarations and file assignment (spec/36 section 3).
 */
#include "src/packaging/package_declaration.hpp"

#include "src/toolchains/asset_processor.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <set>

namespace bdg::genie {

namespace {

bool ends_with(const std::string& s, const std::string& suffix) {
  return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool string_array(const nlohmann::json& j, const char* key, std::vector<std::string>& out, std::string& error) {
  if (!j.contains(key))
    return true;
  const auto& a = j[key];
  if (!a.is_array()) {
    error = std::string("\"") + key + "\" must be an array of strings";
    return false;
  }
  for (const auto& v : a) {
    if (!v.is_string()) {
      error = std::string("\"") + key + "\" must be an array of strings";
      return false;
    }
    out.push_back(v.get<std::string>());
  }
  return true;
}

/// @brief Glob matcher over pattern[pi..] and path[si..].
bool glob_at(const std::string& p, std::size_t pi, const std::string& s, std::size_t si) {
  while (pi < p.size()) {
    if (p.compare(pi, 2, "**") == 0) {
      std::size_t next = pi + 2;
      if (next < p.size() && p[next] == '/')
        ++next; // "**/" also matches zero directories
      for (std::size_t k = si; k <= s.size(); ++k)
        if (glob_at(p, next, s, k))
          return true;
      return false;
    }
    if (p[pi] == '*') {
      for (std::size_t k = si; k <= s.size(); ++k) {
        if (glob_at(p, pi + 1, s, k))
          return true;
        if (k < s.size() && s[k] == '/')
          break;
      }
      return false;
    }
    if (si >= s.size())
      return false;
    if (p[pi] == '?') {
      if (s[si] == '/')
        return false;
    } else if (p[pi] != s[si]) {
      return false;
    }
    ++pi;
    ++si;
  }
  return si == s.size();
}

bool any_glob(const std::vector<std::string>& globs, const std::string& path) {
  return std::any_of(globs.begin(), globs.end(), [&](const std::string& g) { return glob_match(g, path); });
}

std::string parent_dir(const std::string& rel) {
  const auto slash = rel.find_last_of('/');
  return slash == std::string::npos ? std::string{} : rel.substr(0, slash);
}

/// @brief Whether directory @p dir is @p inner or encloses it.
bool encloses(const std::string& dir, const std::string& inner) {
  return dir.empty() || inner == dir || (inner.size() > dir.size() && inner.compare(0, dir.size(), dir) == 0 &&
                                            inner[dir.size()] == '/');
}

} // namespace

bool valid_package_name(const std::string& name) {
  if (name.empty() || name.size() > 128 || name.front() == '.')
    return false;
  return std::all_of(name.begin(), name.end(), [](unsigned char c) {
    return std::isalnum(c) || c == '_' || c == '.' || c == '-';
  });
}

bool glob_match(const std::string& pattern, const std::string& path) {
  return glob_at(pattern, 0, path, 0);
}

bool is_editor_only_file(const std::string& rel) {
  if (rel.rfind("private/", 0) == 0 || rel.rfind(".genie/", 0) == 0)
    return true;
  // ".genie_...": the asset processor's caches and import staging folder.
  if (rel.rfind(".genie_", 0) == 0 || ends_with(rel, ".thumbnail.png") ||
      (rel.find(".scene.preview.") != std::string::npos && ends_with(rel, ".png")) || ends_with(rel, ".info"))
    return true;
  return rel.find(".thumbnails/") != std::string::npos || rel.rfind(".thumbnails", 0) == 0;
}

std::optional<package_declaration> parse_package_declaration(
    const std::filesystem::path& meta_file, const std::filesystem::path& assets_dir, std::string& error) {
  const std::string file_name = meta_file.filename().string();
  if (!ends_with(file_name, kPackageMetaSuffix)) {
    error = meta_file.generic_string() + ": not a package declaration";
    return std::nullopt;
  }
  package_declaration d;
  d.name = file_name.substr(0, file_name.size() - std::string(kPackageMetaSuffix).size());
  d.meta_file = meta_file;
  std::error_code ec;
  d.dir = std::filesystem::relative(meta_file.parent_path(), assets_dir, ec).generic_string();
  if (d.dir == ".")
    d.dir.clear();
  const std::string where = meta_file.generic_string() + ": ";
  if (!valid_package_name(d.name)) {
    error = where + "invalid package name \"" + d.name + "\"";
    return std::nullopt;
  }
  std::ifstream in(meta_file, std::ios::binary);
  std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  nlohmann::json j = nlohmann::json::object();
  if (!text.empty()) {
    try {
      j = nlohmann::json::parse(text);
    } catch (const std::exception& e) {
      error = where + "not valid JSON: " + e.what();
      return std::nullopt;
    }
  }
  if (!j.is_object()) {
    error = where + "must be a JSON object";
    return std::nullopt;
  }
  std::string key_error;
  if (!string_array(j, "exclude", d.exclude, key_error) || !string_array(j, "include", d.include, key_error)) {
    error = where + key_error;
    return std::nullopt;
  }
  if (j.contains("compression")) {
    if (!j["compression"].is_string()) {
      error = where + "\"compression\" must be a string";
      return std::nullopt;
    }
    d.compression = j["compression"].get<std::string>();
    if (d.compression != "auto" && d.compression != "store" && d.compression != "deflate") {
      error = where + "\"compression\" must be auto, store or deflate";
      return std::nullopt;
    }
  }
  if (j.contains("description")) {
    if (!j["description"].is_string()) {
      error = where + "\"description\" must be a string";
      return std::nullopt;
    }
    d.description = j["description"].get<std::string>();
  }
  return d;
}

std::vector<package_declaration> scan_package_declarations(
    const std::filesystem::path& assets_dir, std::vector<std::string>& errors) {
  std::vector<package_declaration> out;
  std::error_code ec;
  if (!std::filesystem::is_directory(assets_dir, ec))
    return out;
  std::vector<std::filesystem::path> files;
  for (auto it = std::filesystem::recursive_directory_iterator(assets_dir, ec);
       !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec))
    if (it->is_regular_file(ec) && ends_with(it->path().filename().string(), kPackageMetaSuffix))
      files.push_back(it->path());
  std::sort(files.begin(), files.end());
  std::map<std::string, std::filesystem::path> seen;
  for (const auto& f : files) {
    std::string error;
    auto d = parse_package_declaration(f, assets_dir, error);
    if (!d) {
      errors.push_back(error);
      continue;
    }
    auto [it, inserted] = seen.emplace(d->name, f);
    if (!inserted) {
      errors.push_back("package \"" + d->name + "\" is declared twice: " + it->second.generic_string() + " and " +
                       f.generic_string());
      continue;
    }
    out.push_back(std::move(*d));
  }
  std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
  return out;
}

file_assignment assign_files(const std::vector<package_declaration>& decls, const std::filesystem::path& assets_dir,
    const std::filesystem::path& resources_dir) {
  (void)assets_dir;
  file_assignment out;
  // Every baked file, with the directory of the .meta that produced it.
  std::map<std::string, std::string> baked; // output -> meta dir
#ifdef GENIE_PLAYER_ONLY
  // The asset cache is the baker's: a player has no file assignment for a
  // loose project (packaged ones read the catalog).
  (void)resources_dir;
#else
  for (const auto& rec : toolchains::read_asset_cache(resources_dir))
    for (const auto& o : rec.outputs)
      if (!is_editor_only_file(o))
        baked.emplace(o, parent_dir(rec.meta_path));

#endif // GENIE_PLAYER_ONLY
  // Nearest enclosing declaration per meta dir.
  auto nearest = [&](const std::string& meta_dir) -> const package_declaration* {
    const package_declaration* best = nullptr;
    for (const auto& d : decls)
      if (encloses(d.dir, meta_dir) && (!best || d.dir.size() > best->dir.size()))
        best = &d;
    return best;
  };

  for (const auto& [file, meta_dir] : baked) {
    const auto* d = nearest(meta_dir);
    if (!d)
      continue;
    const std::string local = d->dir.empty() ? file : (encloses(d->dir, file) ? file.substr(d->dir.size() + 1) : file);
    if (any_glob(d->exclude, local) || any_glob(d->exclude, file))
      continue;
    out.owner[file] = d->name;
  }
  for (const auto& d : decls) {
    for (const auto& [file, meta_dir] : baked) {
      if (!any_glob(d.include, file))
        continue;
      auto it = out.owner.find(file);
      if (it == out.owner.end()) {
        out.owner[file] = d.name;
      } else if (it->second != d.name) {
        out.errors.push_back("\"" + file + "\" is claimed by packages \"" + it->second + "\" and \"" + d.name + "\"");
      }
    }
  }
  for (const auto& d : decls)
    out.files[d.name];
  for (const auto& [file, pkg] : out.owner)
    out.files[pkg].push_back(file);
  for (const auto& [file, meta_dir] : baked)
    if (!out.owner.count(file))
      out.unassigned.push_back(file);
  return out;
}

void package_lookup::refresh(const std::filesystem::path& assets_dir, const std::filesystem::path& resources_dir) {
  std::vector<std::string> errors;
  decls_ = scan_package_declarations(assets_dir, errors);
  assignment_ = assign_files(decls_, assets_dir, resources_dir);
}

std::string package_lookup::find(const std::string& rel) const {
  auto it = assignment_.owner.find(rel);
  return it == assignment_.owner.end() ? std::string{} : it->second;
}

const package_declaration* package_lookup::declaration(const std::string& name) const {
  for (const auto& d : decls_)
    if (d.name == name)
      return &d;
  return nullptr;
}

const std::vector<std::string>& package_lookup::files_of(const std::string& package) const {
  static const std::vector<std::string> kEmpty;
  auto it = assignment_.files.find(package);
  return it == assignment_.files.end() ? kEmpty : it->second;
}

} // namespace bdg::genie
