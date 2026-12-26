// MIT License © 2026 Binary Dice Games
/**
 * @file string_sources.hpp
 * @brief The project's localization sources (`.lang` files under a `strings`
 *        toolchain `.meta`) and undoable edits of them, shared by the MCP
 *        string tools and the editor (spec/44_game_ui/DESIGN.md sections 7.1
 *        and 10).
 */
#pragma once

#include "src/editor/editor_command.hpp"

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace bdg::genie {

/// @brief One `.lang` source of a `strings` asset.
struct string_source {
  std::filesystem::path meta; ///< The `strings` toolchain `.meta`.
  std::filesystem::path file; ///< The `.lang` file.
  std::string language;       ///< Language code (the role before any '/').
  std::string default_language = "en"; ///< The `.meta`'s.
};

/// @brief Every `.lang` source of every `strings` `.meta` under
///        @p assets_dir, sorted by path. `.fonts` maps are skipped.
std::vector<string_source> find_string_sources(const std::filesystem::path& assets_dir);

/// @brief The sources the baked table or index @p path (a resource path, e.g.
///        "i18n/es.strings") is made of, in every language: those of its
///        folder. Empty for a file baked elsewhere, e.g. in a package.
std::vector<string_source> string_sources_of(const std::filesystem::path& assets_dir, const std::string& path);

/// @brief Whether @p key can be written to a `.lang` line: not empty, without
///        white space, '=' or ';', and with '#' only in an asset override
///        ("@textures/ui.atlas#logo").
bool is_valid_string_key(const std::string& key);

/// @brief The entries of every source of @p language in @p sources, merged
///        (a later file wins on a duplicate key), with each key's file.
struct language_strings {
  std::map<std::string, std::string> values;
  std::map<std::string, std::filesystem::path> files;
};
language_strings read_language_strings(const std::vector<string_source>& sources, const std::string& language);

/// @brief @p value with `\`, newlines and tabs escaped for a `.lang` line.
std::string escape_lang_value(const std::string& value);

/**
 * @brief @p text with `KEY = value` set: the last line defining @p key is
 *        rewritten (comments and the rest are kept), or a line is appended.
 *        With a nullopt @p value, the key's lines are removed.
 */
std::string set_lang_entry(const std::string& text, const std::string& key, const std::optional<std::string>& value);

/**
 * @brief Replaces a `.lang` file's text, rebakes its `strings` asset in
 *        process and reloads the session's string tables; undo writes the
 *        previous text back the same way.
 */
class set_strings_file_command : public editor_command {
 public:
  set_strings_file_command(string_source source, std::string text, std::string previous, std::string label);

  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override { return label_text_; }
  history_kind kind() const override { return history_kind::property; }
  /// @brief The file is written at once and no scene changes.
  bool edits_scene() const override { return false; }

 private:
  void apply(context& ctx, const std::string& text);
  string_source source_;
  std::string text_;
  std::string previous_;
  std::string label_text_;
};

/**
 * @brief The command that sets (or, with nullopt, removes) @p key in
 *        @p language: in the file that already defines it, else the first
 *        source of the language.
 * @throws std::runtime_error when the project has no source for @p language.
 */
std::unique_ptr<editor_command> make_set_string_command(const std::filesystem::path& assets_dir,
    const std::string& language, const std::string& key, const std::optional<std::string>& value);

/// @brief The same with only @p sources to write to.
std::unique_ptr<editor_command> make_set_string_command(const std::vector<string_source>& sources,
    const std::string& language, const std::string& key, const std::optional<std::string>& value);

} // namespace bdg::genie
