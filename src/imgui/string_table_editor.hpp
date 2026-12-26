// MIT License © 2026 Binary Dice Games
/**
 * @file string_table_editor.hpp
 * @brief The `StringTableEditor` UI element: the Inspector's preview of a
 *        localization file, where its strings are added, edited and removed
 *        (spec/09_editor/DESIGN.md "Asset previews").
 */
#pragma once

#ifdef WISH_IMGUI_ENABLED

#include "src/editor/string_sources.hpp"

#include <context/context.hpp>
#include <imgui/imgui_renderer.hpp>
#include <ui/ui_element.hpp>

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace bdg::genie {

class context;

/// @brief Register "StringTableEditor" in the "wish" bison namespace. Fields:
///        `"asset"` (path of a baked `.strings` or `.languages`) and
///        `"height"` (of the table in pixels). Safe to call more than once.
void register_string_table_editor_element();

/// @brief Draws a `StringTableEditor`. @p s must be a `genie::context`.
void render_string_table_editor(
    bdg::wish::imgui_renderer& r, const bdg::wish::ui_element& node, const bdg::wish::context& s);

/**
 * @brief The strings of the file shown (`context::string_table_editor`),
 *        beside those of the default language.
 *
 * They are read from the project's `.lang` sources, and every edit rewrites
 * one and rebakes it as an undoable command. A file without sources (from a
 * package) shows its baked strings and refuses edits.
 */
class string_table_editor {
 public:
  /// @brief One key in the shown and the default language.
  struct row {
    std::string key;
    std::optional<std::string> value; ///< nullopt: not translated.
    std::optional<std::string> base;  ///< In the default language.
  };

  /// @brief Shows the asset @p path; reads it again when its files or the
  ///        session's strings changed. Call once per frame.
  void show(context& gs, const std::string& path);

  const std::vector<row>& rows() const { return rows_; } ///< Sorted by key.
  const std::string& language() const { return language_; }
  const std::string& default_language() const { return default_language_; }
  /// @brief The languages to choose from; only a `.languages` index has more
  ///        than one.
  const std::vector<std::string>& languages() const { return languages_; }
  /// @brief Shows @p language, one of `languages()`, from the next show() on.
  void set_language(const std::string& language);
  bool editable() const { return !sources_.empty(); }
  /// @brief The font the project shows the language in (its `.fonts` map), as
  ///        a resource path; empty for the usual one.
  const std::string& font() const { return font_; }

  /// @brief Sets @p key of the shown language to @p text, written as in a
  ///        `.lang` file (`\n` is a new line). One undo step; none if nothing
  ///        changes.
  void set(context& gs, const std::string& key, const std::string& text);
  /// @brief Adds a key to the shown language.
  /// @return Why it was refused, or "" when it was added.
  std::string add(context& gs, const std::string& key, const std::string& text);
  /// @brief Removes @p key from the shown language, or from all of them. One
  ///        undo step.
  void remove(context& gs, const std::string& key, bool all_languages);

  // ── State of the widgets ──
  std::string filter;
  bool only_missing = false;
  std::string new_key, new_text;
  std::string error;      ///< Of the last add().
  std::string active_key; ///< Whose text is being typed.

 private:
  /// What the rows were read from: files with their times.
  using stamp = std::vector<std::pair<std::filesystem::path, std::filesystem::file_time_type>>;
  stamp stamp_of(const context& gs) const;
  void read(context& gs);

  std::string path_;
  std::string language_, default_language_;
  std::vector<std::string> languages_;
  std::vector<string_source> sources_;
  std::vector<row> rows_;
  std::string font_;
  stamp stamp_;
  std::uint64_t revision_ = 0; ///< Of the localization manager.
  bool stale_ = true;
};

} // namespace bdg::genie

#endif // WISH_IMGUI_ENABLED
