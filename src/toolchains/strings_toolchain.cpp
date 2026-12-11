// MIT License © 2026 Binary Dice Games
/// @file strings_toolchain.cpp
#include "src/toolchains/strings_toolchain.hpp"
#include "src/baked/baked_file.hpp"
#include "src/i18n/i18n_text.hpp"

#include <i18n/translations.hpp>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <memory>
#include <set>

namespace bdg::genie::toolchains {

using namespace bdg::bison;

namespace {

/// The plural base of a key (`ITEMS.one` -> `ITEMS`), or empty.
std::string plural_base(const std::string& key, std::string* category) {
  static const char* kCategories[] = {"zero", "one", "two", "few", "many", "other"};
  const size_t dot = key.rfind('.');
  if (dot == std::string::npos)
    return {};
  const std::string tail = key.substr(dot + 1);
  for (const char* c : kCategories) {
    if (tail == c) {
      if (category)
        *category = tail;
      return key.substr(0, dot);
    }
  }
  return {};
}

std::string read_text(const std::filesystem::path& path, std::string& error) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    error = path.string() + ": cannot read";
    return {};
  }
  return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

} // namespace

bool bake_strings(const std::map<std::string, language_sources>& sources, const std::string& default_language,
    const std::vector<baked::language_entry>& names, bool strict, std::vector<baked::string_table_record>& tables,
    baked::language_index_record& index, std::string& error) {
  if (!wish::is_valid_language_code(default_language) || default_language.empty()) {
    error = "invalid \"default_language\" \"" + default_language + "\"";
    return false;
  }
  if (!sources.count(default_language)) {
    error = "no source for the default language \"" + default_language + "\"";
    return false;
  }
  std::vector<std::string> warnings;
  tables.clear();
  for (const auto& [lang, src] : sources) {
    if (!wish::is_valid_language_code(lang) || lang.empty()) {
      error = "invalid language code \"" + lang + "\"";
      return false;
    }
    baked::string_table_record table;
    table.language = lang;
    std::map<std::string, std::pair<std::string, std::string>> merged; // key -> (value, file)
    for (const auto& [file_name, text] : src.lang_files) {
      std::vector<std::string> dups;
      for (auto& [key, value] : i18n::parse_lang_entries(text, &dups)) {
        auto [it, inserted] = merged.emplace(key, std::make_pair(value, file_name));
        if (!inserted) {
          error = lang + ": key " + key + " is defined in both " + it->second.second + " and " + file_name;
          return false;
        }
      }
      for (const std::string& d : dups)
        warnings.push_back(file_name + ": key " + d + " is defined more than once (the last wins)");
    }
    for (auto& [key, vf] : merged) {
      if (!key.empty() && key.front() == '@')
        table.assets.emplace_back(key.substr(1), vf.first);
      else
        table.entries.emplace_back(key, vf.first);
    }
    for (const std::string& text : src.font_files)
      for (auto& [font, replacement] : i18n::parse_lang_entries(text))
        table.fonts.emplace_back(font, replacement);
    tables.push_back(std::move(table));
  }

  // Build checks against the default language (DESIGN 7.2).
  const auto& base = *std::find_if(
      tables.begin(), tables.end(), [&](const baked::string_table_record& t) { return t.language == default_language; });
  std::map<std::string, std::string> base_entries(base.entries.begin(), base.entries.end());
  std::set<std::string> base_plural_bases;
  for (auto& [key, value] : base.entries)
    if (std::string b = plural_base(key, nullptr); !b.empty())
      base_plural_bases.insert(b);
  for (const baked::string_table_record& t : tables) {
    std::map<std::string, std::string> entries(t.entries.begin(), t.entries.end());
    // Plural categories this language needs, for every plural key.
    std::set<std::string> plural_bases;
    for (auto& [key, value] : t.entries)
      if (std::string b = plural_base(key, nullptr); !b.empty())
        plural_bases.insert(b);
    for (const std::string& b : plural_bases)
      for (const std::string& cat : i18n::plural_categories(t.language))
        if (!entries.count(b + "." + cat))
          warnings.push_back(t.language + ": plural key " + b + " lacks the \"" + cat + "\" form");
    if (t.language == default_language)
      continue;
    for (auto& [key, value] : t.entries) {
      auto it = base_entries.find(key);
      std::string category;
      const std::string b = plural_base(key, &category);
      if (it == base_entries.end()) {
        // Plural forms differ between languages: only the base must exist.
        if (b.empty() || !base_plural_bases.count(b))
          warnings.push_back(t.language + ": key " + key + " is not in the default language " + default_language);
        continue;
      }
      if (i18n::placeholders(value) != i18n::placeholders(it->second))
        warnings.push_back(t.language + ": key " + key + " has different placeholders than " + default_language);
    }
    for (auto& [key, value] : base.entries) {
      if (entries.count(key))
        continue;
      const std::string b = plural_base(key, nullptr);
      if (!b.empty() && plural_bases.count(b))
        continue; // the language has the key, with its own plural forms
      warnings.push_back(t.language + ": missing key " + key);
    }
  }
  if (strict && !warnings.empty()) {
    error = warnings.front() + (warnings.size() > 1 ? " (and " + std::to_string(warnings.size() - 1) + " more)" : "");
    return false;
  }

  index = {};
  index.default_language = default_language;
  for (const baked::string_table_record& t : tables) {
    baked::language_entry e{t.language, t.language};
    for (const baked::language_entry& n : names)
      if (n.code == t.language && !n.name.empty())
        e.name = n.name;
    index.languages.push_back(std::move(e));
  }
  // The default language first, then the order of "languages", then the rest.
  std::stable_sort(index.languages.begin(), index.languages.end(),
      [&](const baked::language_entry& a, const baked::language_entry& b) {
        auto rank = [&](const std::string& code) {
          if (code == default_language)
            return -1;
          for (size_t i = 0; i < names.size(); ++i)
            if (names[i].code == code)
              return static_cast<int>(i);
          return static_cast<int>(names.size());
        };
        return rank(a.code) < rank(b.code);
      });
  index.warnings = std::move(warnings);
  return true;
}

bool strings_toolchain::process(
    const toolchain_input& input,
    std::vector<std::filesystem::path>& outputs,
    std::string& error) const {
  const dynamic& meta = *input.meta;
  const std::string default_language = meta.get_as<std::string>("default_language"_key, std::string{"en"});
  const bool strict = meta.get_as<bool>("strict"_key, false);
  std::vector<baked::language_entry> names;
  if (const field* list = meta.findField("languages"_key)) {
    if (!list->is<dynamic_ptr>() || !list->as<dynamic_ptr>()) {
      error = "strings toolchain: \"languages\" must be an array of {code, name} objects";
      return false;
    }
    const dynamic_ptr& arr = list->as<dynamic_ptr>();
    for (size_t i = 0; i < arr->size(); ++i) {
      const field& f = (*arr)[i];
      if (!f.is<dynamic_ptr>() || !f.as<dynamic_ptr>()) {
        error = "strings toolchain: \"languages\" entries must be objects";
        return false;
      }
      const dynamic& entry = *f.as<dynamic_ptr>();
      names.push_back({entry.get_as<std::string>("code"_key, std::string{}),
          entry.get_as<std::string>("name"_key, std::string{})});
    }
  }

  std::map<std::string, language_sources> sources;
  // Roles in a stable order so merged messages are deterministic.
  std::map<std::string, std::filesystem::path> roles(input.sources.begin(), input.sources.end());
  for (const auto& [role, path] : roles) {
    std::string text = read_text(path, error);
    if (!error.empty())
      return false;
    constexpr std::string_view kFonts = ".fonts";
    if (role.size() > kFonts.size() && role.compare(role.size() - kFonts.size(), kFonts.size(), kFonts) == 0) {
      sources[role.substr(0, role.size() - kFonts.size())].font_files.push_back(std::move(text));
      continue;
    }
    const std::string lang = role.substr(0, role.find('/'));
    sources[lang].lang_files.emplace_back(path.filename().string(), std::move(text));
  }

  std::vector<baked::string_table_record> tables;
  baked::language_index_record index;
  if (!bake_strings(sources, default_language, names, strict, tables, index, error))
    return false;
  for (const baked::string_table_record& t : tables) {
    const auto out = input.output_dir / (t.language + ".strings");
    if (!baked::write_file(out, baked::encode_string_table(t), error))
      return false;
    outputs.push_back(out);
  }
  const auto index_out = input.output_dir / (input.output_name + ".languages");
  if (!baked::write_file(index_out, baked::encode_language_index(index), error))
    return false;
  outputs.push_back(index_out);
  return true;
}

void register_strings_toolchain(toolchain_registry& registry) {
  registry.register_toolchain(std::make_shared<strings_toolchain>());
}

} // namespace bdg::genie::toolchains
