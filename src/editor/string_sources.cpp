// MIT License © 2026 Binary Dice Games
/**
 * @file string_sources.cpp
 * @brief Localization source discovery and `.lang` edits.
 */
#include "src/editor/string_sources.hpp"
#include "src/packaging/vfs.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/i18n/localization_manager.hpp"
#include "src/logging/genie_log.hpp"
#include "src/server/genie_context.hpp"
#include "src/toolchains/rebake.hpp"
#include "src/toolchains/strings_toolchain.hpp"

#include <i18n/translations.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace bdg::genie {

namespace fs = std::filesystem;

namespace {

std::string read_file(const fs::path& file) {
  std::ifstream in(file, std::ios::binary);
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

std::string trim(std::string_view s) {
  const auto b = s.find_first_not_of(" \t\r");
  if (b == std::string_view::npos)
    return {};
  const auto e = s.find_last_not_of(" \t\r");
  return std::string{s.substr(b, e - b + 1)};
}

/// The key a `.lang` line defines, or empty for comments and other lines.
std::string line_key(std::string_view line) {
  const std::string t = trim(line);
  if (t.empty() || t[0] == '#' || t[0] == ';')
    return {};
  const auto eq = t.find('=');
  return eq == std::string::npos ? std::string{} : trim(std::string_view{t}.substr(0, eq));
}

} // namespace

std::vector<string_source> find_string_sources(const fs::path& assets_dir) {
  std::vector<string_source> out;
  std::error_code ec;
  if (assets_dir.empty() || !fs::is_directory(assets_dir, ec))
    return out;
  for (auto it = fs::recursive_directory_iterator(assets_dir, ec); !ec && it != fs::recursive_directory_iterator();
       it.increment(ec)) {
    if (!it->is_regular_file(ec) || it->path().extension() != ".meta")
      continue;
    const auto meta = nlohmann::json::parse(read_file(it->path()), nullptr, false);
    if (!meta.is_object() || meta.value("toolchain", std::string{}) != "strings" || !meta.contains("sources"))
      continue;
    const std::string default_language = meta.value("default_language", std::string{"en"});
    for (const auto& s : meta["sources"]) {
      if (!s.is_object())
        continue;
      const std::string role = s.value("role", std::string{});
      const std::string path = s.value("path", std::string{});
      if (role.empty() || path.empty() || role.find(".fonts") != std::string::npos)
        continue;
      out.push_back({it->path(), it->path().parent_path() / path, role.substr(0, role.find('/')), default_language});
    }
  }
  std::sort(out.begin(), out.end(), [](const string_source& a, const string_source& b) { return a.file < b.file; });
  return out;
}

std::vector<string_source> string_sources_of(const fs::path& assets_dir, const std::string& path) {
  auto out = find_string_sources(assets_dir);
  const fs::path folder = (assets_dir / path).lexically_normal().parent_path();
  std::erase_if(out, [&](const string_source& s) { return s.meta.lexically_normal().parent_path() != folder; });
  return out;
}

bool is_valid_string_key(const std::string& key) {
  if (key.empty() || key[0] == '#')
    return false;
  return std::all_of(key.begin(), key.end(), [&](char c) {
    return static_cast<unsigned char>(c) > ' ' && c != '=' && c != ';' && (c != '#' || key[0] == '@');
  });
}

language_strings read_language_strings(const std::vector<string_source>& sources, const std::string& language) {
  language_strings out;
  for (const auto& src : sources) {
    if (src.language != language)
      continue;
    const std::string text = read_file(src.file);
    const wish::translation_map map = wish::parse_translations(text);
    std::istringstream lines(text);
    for (std::string line; std::getline(lines, line);) {
      const std::string key = line_key(line);
      if (key.empty())
        continue;
      if (const std::string* value = map.find(key)) {
        out.values[key] = *value;
        out.files[key] = src.file;
      }
    }
  }
  return out;
}

std::string escape_lang_value(const std::string& value) {
  std::string out;
  out.reserve(value.size());
  for (char c : value) {
    if (c == '\\')
      out += "\\\\";
    else if (c == '\n')
      out += "\\n";
    else if (c == '\t')
      out += "\\t";
    else if (c != '\r')
      out += c;
  }
  return out;
}

std::string set_lang_entry(const std::string& text, const std::string& key, const std::optional<std::string>& value) {
  std::vector<std::string> lines;
  std::istringstream in(text);
  for (std::string line; std::getline(in, line);)
    lines.push_back(std::move(line));
  std::optional<size_t> last;
  for (size_t i = 0; i < lines.size(); ++i)
    if (line_key(lines[i]) == key)
      last = i;
  const std::string entry = value ? key + " = " + escape_lang_value(*value) : std::string{};
  std::string out;
  bool written = false;
  for (size_t i = 0; i < lines.size(); ++i) {
    if (line_key(lines[i]) == key) {
      // Earlier duplicates are dropped: the last one won anyway.
      if (value && last && i == *last) {
        out += entry + "\n";
        written = true;
      }
      continue;
    }
    out += lines[i] + "\n";
  }
  if (value && !written)
    out += entry + "\n";
  return out;
}

// ── set_strings_file_command ─────────────────────────────────────────────────

set_strings_file_command::set_strings_file_command(
    string_source source, std::string text, std::string previous, std::string label)
    : source_(std::move(source)),
      text_(std::move(text)),
      previous_(std::move(previous)),
      label_text_(std::move(label)) {}

void set_strings_file_command::redo(context& ctx) {
  apply(ctx, text_);
}

void set_strings_file_command::undo(context& ctx) {
  apply(ctx, previous_);
}

void set_strings_file_command::apply(context& ctx, const std::string& text) {
  {
    std::ofstream out(source_.file, std::ios::binary | std::ios::trunc);
    out << text;
    if (!out) {
      log_error(kLogAssets, "cannot write " + source_.file.string());
      return;
    }
  }
  const fs::path assets_dir = ctx.asset_manager ? ctx.asset_manager->source_dir() : fs::path{};
  std::string error;
  if (assets_dir.empty() ||
      !toolchains::rebake(assets_dir, ctx.resource_dir, source_.meta, toolchains::register_strings_toolchain, error))
    log_error(kLogAssets, "strings bake failed for " + source_.meta.string() + ": " + error);
  if (ctx.localization_manager)
    ctx.localization_manager->reload();
}

std::unique_ptr<editor_command> make_set_string_command(const fs::path& assets_dir, const std::string& language,
    const std::string& key, const std::optional<std::string>& value) {
  return make_set_string_command(find_string_sources(assets_dir), language, key, value);
}

std::unique_ptr<editor_command> make_set_string_command(const std::vector<string_source>& sources,
    const std::string& language, const std::string& key, const std::optional<std::string>& value) {
  const auto strings = read_language_strings(sources, language);
  const string_source* target = nullptr;
  if (auto it = strings.files.find(key); it != strings.files.end()) {
    for (const auto& s : sources)
      if (s.file == it->second && s.language == language)
        target = &s;
  } else {
    for (const auto& s : sources)
      if (!target && s.language == language)
        target = &s;
  }
  if (!target)
    throw std::runtime_error("the project has no strings source for language \"" + language + "\"");
  const std::string previous = read_file(target->file);
  std::string text = set_lang_entry(previous, key, value);
  return std::make_unique<set_strings_file_command>(*target, std::move(text), previous,
      (value ? "Set string " : "Remove string ") + key + " (" + language + ")");
}

} // namespace bdg::genie
