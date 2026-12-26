// MIT License © 2026 Binary Dice Games
/// @file import_lock.cpp
#include "src/toolchains/import_lock.hpp"

#include "src/toolchains/file_hash.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <system_error>

namespace bdg::genie::toolchains {

namespace {

namespace fs = std::filesystem;
using ojson = nlohmann::ordered_json;

constexpr int kLockFormat = 1;

/// @p doc on one line. A name that is not UTF-8 must not throw.
std::string line_of(const ojson& doc) {
  return doc.dump(-1, ' ', false, ojson::error_handler_t::replace);
}

ojson read_json(const fs::path& file) {
  std::ifstream in(file, std::ios::binary);
  if (!in)
    return ojson(ojson::value_t::discarded);
  return ojson::parse(in, nullptr, /*allow_exceptions=*/false);
}

} // namespace

fs::path import_lock_path(const fs::path& owner) {
  return owner.parent_path() / (owner.stem().string() + ".import.lock");
}

std::optional<import_lock> read_import_lock(const fs::path& file) {
  const ojson doc = read_json(file);
  try {
    if (!doc.is_object() || doc.at("format").get<int>() != kLockFormat)
      return std::nullopt;
    import_lock lock;
    lock.importer = doc.at("importer").get<std::string>();
    lock.version = doc.at("version").get<uint32_t>();
    lock.settings = doc.at("settings").get<std::string>();
    for (const auto& e : doc.at("inputs"))
      lock.inputs.push_back({e.at("path").get<std::string>(), e.at("hash").get<std::string>()});
    for (const auto& e : doc.at("outputs")) {
      import_lock::output out{e.at("path").get<std::string>(), e.value("hash", std::string{}), {}};
      const fs::path path = fs::path(out.path).lexically_normal();
      if (path.empty() || path.is_absolute() || path.has_root_name() || *path.begin() == "..")
        return std::nullopt; // outputs are deleted by this list: never outside the assets
      if (const auto document = e.find("document"); document != e.end())
        out.document = document->dump();
      lock.outputs.push_back(std::move(out));
    }
    return lock;
  } catch (const nlohmann::json::exception&) {
    return std::nullopt;
  }
}

std::string import_lock_text(import_lock lock) {
  const auto by_path = [](const auto& a, const auto& b) { return a.path < b.path; };
  std::sort(lock.inputs.begin(), lock.inputs.end(), by_path);
  std::sort(lock.outputs.begin(), lock.outputs.end(), by_path);
  // By hand, for one file per line: small diffs, and few merge conflicts.
  std::string out = "{\n  \"format\": " + std::to_string(kLockFormat) + ",\n  \"importer\": " +
      ojson(lock.importer).dump() + ",\n  \"version\": " + std::to_string(lock.version) + ",\n  \"settings\": " +
      ojson(lock.settings).dump() + ",\n  \"inputs\": [";
  const char* separator = "\n    ";
  for (const auto& i : lock.inputs) {
    out += separator + line_of(ojson{{"path", i.path}, {"hash", i.hash}});
    separator = ",\n    ";
  }
  out += "\n  ],\n  \"outputs\": [";
  separator = "\n    ";
  for (const auto& o : lock.outputs) {
    ojson e{{"path", o.path}};
    if (o.document.empty())
      e["hash"] = o.hash;
    else
      e["document"] = ojson::parse(o.document);
    out += separator + line_of(e);
    separator = ",\n    ";
  }
  return out + "\n  ]\n}\n";
}

std::string import_settings_hash(const asset_import& section, const std::string& name) {
  const nlohmann::json settings{{"importer", section.importer}, {"name", name}, {"sources", section.sources},
      {"options", nlohmann::json::parse(section.options)}};
  return hash_to_string(fnv_combine_string(kFnvBasis, settings.dump()));
}

std::optional<std::string> path_inside(const fs::path& root, const fs::path& path) {
  std::error_code ec;
  const fs::path base = fs::weakly_canonical(root, ec);
  if (ec)
    return std::nullopt;
  const fs::path full = fs::weakly_canonical(path, ec);
  if (ec)
    return std::nullopt;
  const fs::path rel = full.lexically_relative(base);
  if (rel.empty() || rel == "." || *rel.begin() == "..")
    return std::nullopt;
  return rel.generic_string();
}

// ── file_hash_cache ──────────────────────────────────────────────────────────

file_hash_cache::file_hash_cache(fs::path file) : file_(std::move(file)) {
  const ojson doc = read_json(file_);
  if (!doc.is_object())
    return;
  for (const auto& [path, e] : doc.items())
    if (e.is_array() && e.size() == 2 && e[0].is_string() && e[1].is_string())
      entries_[path] = {e[0].get<std::string>(), e[1].get<std::string>()};
}

std::string file_hash_cache::hash(const fs::path& path) {
  std::error_code ec;
  const auto size = fs::file_size(path, ec);
  if (ec)
    return {};
  const auto time = fs::last_write_time(path, ec);
  if (ec)
    return {};
  const std::string stamp = std::to_string(time.time_since_epoch().count()) + ":" + std::to_string(size);
  entry& e = entries_[path.generic_string()];
  if (e.stamp != stamp || e.hash.empty()) {
    e = {stamp, portable_file_hash(path)};
    changed_ = true;
  }
  return e.hash;
}

void file_hash_cache::save() {
  if (!changed_ || file_.empty())
    return;
  std::error_code ec;
  ojson doc = ojson::object();
  for (const auto& [path, e] : entries_)
    if (fs::exists(path, ec))
      doc[path] = ojson::array({e.stamp, e.hash});
  std::ofstream out(file_, std::ios::binary | std::ios::trunc);
  out << doc.dump(1, ' ', false, ojson::error_handler_t::replace) << "\n";
  changed_ = false;
}

// ── check_import ─────────────────────────────────────────────────────────────

import_state check_import(const fs::path& owner, const asset_import& section, const import_lock* lock,
    std::optional<uint32_t> version, const fs::path& project_dir, const fs::path& assets_dir, file_hash_cache& hashes) {
  import_state out;
  const auto stale = [&](std::string reason) {
    if (!out.stale)
      out.reason = std::move(reason);
    out.stale = true;
  };
  if (!lock) {
    stale("it was never imported");
    return out;
  }
  std::error_code ec;
  out.outputs_exist = true;
  for (const auto& o : lock->outputs) {
    if (!fs::is_regular_file(assets_dir / o.path, ec)) {
      out.outputs_exist = false;
      stale(o.path + " is missing");
      break;
    }
  }
  bool only_art_differs = true;
  if (lock->importer != section.importer || lock->settings != import_settings_hash(section, owner.stem().string())) {
    stale("its settings changed");
    only_art_differs = false;
  } else if (version && lock->version != *version) {
    stale("the importer changed");
  }

  std::vector<std::string> declared;
  std::string missing_declared, missing_other;
  bool declared_changed = false;
  for (const auto& source : section.sources) {
    const fs::path file = owner.parent_path() / source;
    if (const auto rel = path_inside(project_dir, file))
      declared.push_back(*rel);
    if (missing_declared.empty() && !fs::exists(file, ec))
      missing_declared = source;
  }
  for (const auto& i : lock->inputs) {
    const std::string hash = hashes.hash(project_dir / i.path);
    if (hash == i.hash)
      continue;
    const bool is_declared = std::find(declared.begin(), declared.end(), i.path) != declared.end();
    stale(i.path + (hash.empty() ? " is missing" : " changed"));
    if (is_declared)
      declared_changed = true;
    else if (hash.empty())
      missing_other = i.path;
  }
  // A file only named by another may be gone because that one no longer names
  // it: only the importer knows, unless the declared files are unchanged.
  if (only_art_differs)
    out.missing_input = !missing_declared.empty() ? missing_declared : declared_changed ? "" : missing_other;
  return out;
}

} // namespace bdg::genie::toolchains
