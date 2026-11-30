// MIT License © 2026 Binary Dice Games
/// @file sketch_symbols.cpp
/// @brief Symbol id -> parsed SVG with a process-wide cache.
#include "src/sketch/sketch_symbols.hpp"

#include <cstdlib>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>

namespace bdg::genie {

namespace {

struct symbol_state {
  std::mutex mtx;
  std::vector<std::filesystem::path> roots;
  std::map<std::string, std::unique_ptr<svg_document>> cache; // null entry = failed
  std::map<std::string, std::filesystem::path> index;         // exact id -> file
};

symbol_state& state() {
  static symbol_state s;
  return s;
}

bool read_file(const std::filesystem::path& p, std::string& out) {
  std::ifstream in(p, std::ios::binary);
  if (!in)
    return false;
  std::ostringstream ss;
  ss << in.rdbuf();
  out = ss.str();
  return true;
}

/// Finds the file for @p symbol under @p roots, or an empty path.
std::filesystem::path locate(const std::vector<std::filesystem::path>& roots, const std::string& symbol) {
  namespace fs = std::filesystem;
  bool lib = symbol.rfind("lib:", 0) == 0;
  std::string name = lib ? symbol.substr(4) : symbol;
  if (name.empty() || name.find("..") != std::string::npos)
    return {};
  for (const auto& root : roots) {
    std::error_code ec;
    if (!lib) {
      fs::path candidate = root / name;
      if (fs::is_regular_file(candidate, ec))
        return candidate;
      continue;
    }
    // lib:<id> -> <root>/<anything>/<id>.svg (the library groups icons in
    // category folders); a manifest, when present, is consulted first by
    // sketch_library (step 9) and resolves to a path id instead.
    fs::path direct = root / (name + ".svg");
    if (fs::is_regular_file(direct, ec))
      return direct;
    if (!fs::is_directory(root, ec))
      continue;
    for (const auto& entry : fs::recursive_directory_iterator(root, ec))
      if (entry.is_regular_file() && entry.path().extension() == ".svg" && entry.path().stem().string() == name)
        return entry.path();
  }
  return {};
}

} // namespace

void sketch_set_symbol_roots(std::vector<std::filesystem::path> roots) {
  auto& s = state();
  std::lock_guard<std::mutex> lock(s.mtx);
  s.roots = std::move(roots);
  s.cache.clear();
}

void sketch_set_symbol_paths(std::map<std::string, std::filesystem::path> paths) {
  auto& s = state();
  std::lock_guard<std::mutex> lock(s.mtx);
  s.index = std::move(paths);
  s.cache.clear();
}

std::vector<std::filesystem::path> sketch_symbol_roots() {
  auto& s = state();
  std::lock_guard<std::mutex> lock(s.mtx);
  return s.roots;
}

const svg_document* sketch_symbol_document(const std::string& symbol) {
  if (symbol.empty())
    return nullptr;
  auto& s = state();
  std::lock_guard<std::mutex> lock(s.mtx);
  if (auto it = s.cache.find(symbol); it != s.cache.end())
    return it->second.get();
  std::unique_ptr<svg_document> doc;
  std::filesystem::path path;
  if (auto it = s.index.find(symbol); it != s.index.end())
    path = it->second;
  else
    path = locate(s.roots, symbol);
  std::string data;
  if (!path.empty() && read_file(path, data)) {
    auto parsed = std::make_unique<svg_document>();
    if (parse_svg(data, *parsed, nullptr))
      doc = std::move(parsed);
  }
  return s.cache.emplace(symbol, std::move(doc)).first->second.get();
}

namespace {
std::mutex& builtin_mtx() {
  static std::mutex m;
  return m;
}
std::filesystem::path& builtin_dir_ref() {
  static std::filesystem::path p;
  return p;
}
} // namespace

std::filesystem::path sketch_builtin_dir() {
  std::lock_guard<std::mutex> lock(builtin_mtx());
  if (!builtin_dir_ref().empty())
    return builtin_dir_ref();
  if (const char* env = std::getenv("GENIE_SKETCH_DIR"))
    return env;
#ifdef GENIE_SKETCH_DEFAULT_DIR
  return GENIE_SKETCH_DEFAULT_DIR;
#else
  return {};
#endif
}

void sketch_set_builtin_dir(std::filesystem::path dir) {
  std::lock_guard<std::mutex> lock(builtin_mtx());
  builtin_dir_ref() = std::move(dir);
}

void sketch_symbols_clear() {
  auto& s = state();
  std::lock_guard<std::mutex> lock(s.mtx);
  s.cache.clear();
}

} // namespace bdg::genie
