// MIT License © 2026 Binary Dice Games
/**
 * @file package_catalog.cpp
 * @brief `catalog.json` reading and writing.
 */
#include "src/packaging/package_catalog.hpp"

#include <nlohmann/json.hpp>

#include <fstream>
#include <stdexcept>

namespace bdg::genie {

using json = nlohmann::ordered_json;

const catalog_package* package_catalog::find_package(const std::string& name) const {
  for (const auto& p : packages)
    if (p.name == name)
      return &p;
  return nullptr;
}

std::string package_catalog::package_of(const std::string& path) const {
  auto it = files.find(path);
  return it == files.end() ? std::string{} : it->second;
}

std::string package_catalog::to_json() const {
  json j;
  j["format"] = format;
  j["build_id"] = build_id;
  j["startup_package"] = startup_package;
  j["packages"] = json::array();
  for (const auto& p : packages)
    j["packages"].push_back(
        {{"name", p.name}, {"file", p.file}, {"size", p.size}, {"build_id", p.build_id}, {"description", p.description}});
  j["scenes"] = json::array();
  for (const auto& [path, pkgs] : scenes)
    j["scenes"].push_back({{"path", path}, {"packages", pkgs}});
  j["files"] = json::array();
  for (const auto& [path, pkg] : files)
    j["files"].push_back({{"path", path}, {"package", pkg}});
  return j.dump(2) + "\n";
}

package_catalog package_catalog::from_json(const std::string& text) {
  json j;
  try {
    j = json::parse(text);
  } catch (const std::exception& e) {
    throw std::runtime_error(std::string("catalog is not valid JSON: ") + e.what());
  }
  if (!j.is_object())
    throw std::runtime_error("catalog must be a JSON object");
  package_catalog c;
  try {
    c.format = j.at("format").get<int>();
    if (c.format > kCatalogFormat)
      throw std::runtime_error("catalog format " + std::to_string(c.format) + " is newer than this engine reads (" +
                               std::to_string(kCatalogFormat) + ")");
    c.build_id = j.value("build_id", std::string{});
    c.startup_package = j.at("startup_package").get<std::string>();
    for (const auto& p : j.at("packages"))
      c.packages.push_back({p.at("name").get<std::string>(), p.at("file").get<std::string>(),
          p.value("size", std::uint64_t{0}), p.value("build_id", std::string{}), p.value("description", std::string{})});
    for (const auto& s : j.value("scenes", json::array()))
      c.scenes[s.at("path").get<std::string>()] = s.at("packages").get<std::vector<std::string>>();
    for (const auto& f : j.value("files", json::array()))
      c.files[f.at("path").get<std::string>()] = f.at("package").get<std::string>();
  } catch (const nlohmann::json::exception& e) {
    throw std::runtime_error(std::string("invalid catalog: ") + e.what());
  }
  return c;
}

package_catalog package_catalog::read(const std::filesystem::path& file) {
  std::ifstream in(file, std::ios::binary);
  if (!in)
    throw std::runtime_error("cannot read package catalog: " + file.generic_string());
  std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  try {
    return from_json(text);
  } catch (const std::exception& e) {
    throw std::runtime_error(file.generic_string() + ": " + e.what());
  }
}

void write_file_atomically(const std::filesystem::path& file, const std::string& text) {
  std::error_code ec;
  std::filesystem::create_directories(file.parent_path(), ec);
  auto temp = file;
  temp += ".tmp";
  {
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out << text;
    if (!out)
      throw std::runtime_error("cannot write " + temp.generic_string());
  }
  std::filesystem::rename(temp, file, ec);
  if (ec) {
    std::filesystem::remove(file, ec);
    std::filesystem::rename(temp, file, ec);
  }
  if (ec) {
    std::filesystem::remove(temp, ec);
    throw std::runtime_error("cannot replace " + file.generic_string());
  }
}

} // namespace bdg::genie
