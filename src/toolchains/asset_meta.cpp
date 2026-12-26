// MIT License © 2026 Binary Dice Games
/// @file asset_meta.cpp
#include "src/toolchains/asset_meta.hpp"

#include <nlohmann/json.hpp>

#include <fstream>
#include <iterator>

namespace bdg::genie::toolchains {

using namespace bdg::bison;

namespace {

/// @brief Parses one `"sources"` array entry into @p out.
/// @return `true` on success; `false` (with @p error set) if @p entry isn't
///         an object, or its `"role"`/`"path"` strings are missing/empty.
bool parse_source_entry(
    const dynamic_ptr& entry,
    const std::filesystem::path& meta_path,
    asset_meta_source& out,
    std::string& error) {
  if (!entry) {
    error = meta_path.string() + ": a \"sources\" entry is not an object";
    return false;
  }
  out.role = entry->get_as<std::string>("role"_key, "");
  out.relative_path = entry->get_as<std::string>("path"_key, "");
  if (out.role.empty() || out.relative_path.empty()) {
    error = meta_path.string() +
        ": each \"sources\" entry needs a non-empty \"role\" and \"path\"";
    return false;
  }
  return true;
}

/// @brief Parses the `"import"` section of the `.meta` @p text. With
///        nlohmann_json: bison keeps only hashes of the option names.
/// @return `false` (with @p error set) if it is malformed.
bool parse_import(const std::string& text, const std::filesystem::path& meta_path, asset_import& out,
    std::string& error) {
  const auto fail = [&](const std::string& what) {
    error = meta_path.string() + ": " + what;
    return false;
  };
  const auto doc = nlohmann::json::parse(text, nullptr, /*allow_exceptions=*/false);
  if (!doc.is_object() || !doc.contains("import") || !doc["import"].is_object())
    return fail("\"import\" must be an object");
  for (const auto& [key, value] : doc["import"].items()) {
    if (key == "importer" && value.is_string()) {
      out.importer = value.get<std::string>();
    } else if (key == "sources" && value.is_array()) {
      for (const auto& source : value) {
        if (!source.is_string() || source.get<std::string>().empty())
          return fail("an entry of \"import\".\"sources\" is not a path");
        out.sources.push_back(source.get<std::string>());
      }
    } else if (key == "options" && value.is_object()) {
      out.options = value.dump();
    } else {
      return fail("unknown or malformed \"import\".\"" + key + "\"");
    }
  }
  if (out.importer.empty())
    return fail("\"import\" needs an \"importer\"");
  if (out.sources.empty())
    return fail("\"import\" needs at least one of \"sources\"");
  return true;
}

} // namespace

std::optional<asset_meta> parse_asset_meta(
    const std::filesystem::path& meta_path,
    std::string& error) {
  std::ifstream file(meta_path);
  std::string text(
      (std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  if (!file || text.empty()) {
    error = "could not read " + meta_path.string();
    return std::nullopt;
  }

  dynamic_ptr raw;
  try {
    raw = extensions::from_json(text);
  } catch (const std::exception& e) {
    error = meta_path.string() + ": invalid JSON (" + e.what() + ")";
    return std::nullopt;
  }
  if (!raw) {
    error = meta_path.string() + ": empty metadata document";
    return std::nullopt;
  }

  asset_meta meta;
  if (raw->findField("import"_key)) {
    meta.import_section.emplace();
    if (!parse_import(text, meta_path, *meta.import_section, error))
      return std::nullopt;
  }
  meta.toolchain = raw->get_as<std::string>("toolchain"_key, "");
  const bool import_only =
      meta.import_section && !raw->findField("toolchain"_key) && !raw->findField("sources"_key);
  if (meta.toolchain.empty() && !import_only) {
    error = meta_path.string() + ": missing required \"toolchain\" field";
    return std::nullopt;
  }

  const auto* sources_field = raw->findField<dynamic_ptr>("sources"_key);
  if (import_only) {
    // Not an asset itself: nothing to bake.
  } else if (!sources_field || !*sources_field || (*sources_field)->size() == 0) {
    error =
        meta_path.string() + ": missing or empty required \"sources\" array";
    return std::nullopt;
  }
  const dynamic_ptr sources_array = import_only ? dynamic_ptr{} : *sources_field;
  for (size_t i = 0; sources_array && i < sources_array->size(); ++i) {
    field& entry_field = (*sources_array)[i];
    if (!entry_field.is<dynamic_ptr>()) {
      error = meta_path.string() + ": a \"sources\" entry is not an object";
      return std::nullopt;
    }
    asset_meta_source src;
    if (!parse_source_entry(
            entry_field.as<dynamic_ptr>(), meta_path, src, error))
      return std::nullopt;
    meta.sources.push_back(std::move(src));
  }

  meta.output_name = raw->get_as<std::string>("output_name"_key, "");
  if (meta.output_name.empty())
    meta.output_name = meta_path.stem().string();

  if (raw->findField("thumbnail"_key)) {
    const auto* f = raw->findField<bool>("thumbnail"_key);
    if (!f) {
      error = meta_path.string() + ": \"thumbnail\" must be true or false";
      return std::nullopt;
    }
    meta.thumbnail = *f;
  }

  meta.raw = raw;
  return meta;
}

} // namespace bdg::genie::toolchains
