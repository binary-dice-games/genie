// MIT License © 2026 Binary Dice Games
/**
 * @file localization_manager.hpp
 * @brief genie::localization_manager -- the per-session language and string
 *        tables for game content, registered as
 *        `"__GenieLocalizationManager"` (spec/44_game_ui/DESIGN.md section
 *        7.3).
 */
#pragma once

#include "src/baked/baked_strings.hpp"

#include "src/bison/bison_object.hpp"

#include <i18n/translations.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace bdg::genie {

class event_manager;
class file_system;

class localization_manager;
class scene;
class sprite_component;
using localization_manager_ptr = std::shared_ptr<localization_manager>;

/**
 * @brief Loads the baked `StringTable`s of the project (the `strings`
 *        toolchain's `i18n/<lang>.strings` and `i18n/strings.languages`,
 *        through the session's virtual file system) and translates game text
 *        in the current language.
 *
 * Texts follow wish's convention (extern/wish/docs/i18n.md): a string whose
 * whole value starts with `$$` is a key; a `wish::make_message()` string is
 * a key with arguments; anything else is shown as it is. Lookup: the current
 * language's table, then the project's default language (wish's fallback
 * chain), then the bare key.
 *
 * The language is resolved against the shipped languages: an exact match
 * (`pt-BR`), then its base language (`pt`), then the project default. The
 * pseudo-language `qps` (DESIGN 7.8) shows the default language
 * pseudo-localized.
 *
 * Every language change bumps `revision()` and publishes `language_changed`
 * (`params["language"]`), so text caches re-resolve (DESIGN 7.4).
 *
 * Threading: called on the render thread (text layout, scripts) and from
 * RMI dispatch; the two never run at once for one session (session rlock vs
 * wlock), and the tables are swapped as immutable snapshots.
 */
class localization_manager : public bison::dynamic {
 public:
  /// @brief Default path of the language index, relative to the resources.
  static constexpr const char* kDefaultIndexPath = "i18n/strings.languages";

  /// @brief A new manager over @p files (may be null: no tables).
  static localization_manager_ptr instantiate(std::shared_ptr<file_system> files, std::shared_ptr<event_manager> events);

  explicit localization_manager(bison::dynamic&& base);

  /// @brief (Re)read the index and the current language's tables. Called
  ///        lazily by every lookup until an index is found, and by poll()
  ///        when the mounted packages change.
  void reload();

  /// @brief Once per frame: reload when the mounted packages changed while
  ///        no index was found yet.
  void poll();

  /// @brief The language in use: a shipped code, `qps`, or (no index) the
  ///        requested code.
  std::string language() const;

  /// @brief The code last passed to set_language() (before resolution).
  std::string requested_language() const;

  /**
   * @brief Switch the language. @p code is resolved (see the class
   *        comment); an empty code selects the project default.
   * @throws std::invalid_argument for a code with characters other than
   *         letters, digits, `-` and `_` (wish::is_valid_language_code()).
   */
  void set_language(const std::string& code);

  /**
   * @brief Choose the language at startup (DESIGN 7.3): @p requested when
   *        not empty (`--lang`), else the saved choice (set_saved_language()),
   *        else the first of the system's preferred languages
   *        (`SDL_GetPreferredLocales()`) that is shipped, else the default.
   * @throws std::invalid_argument for an invalid @p requested.
   */
  void startup_language(const std::string& requested);

  /// @brief Source of the saved language choice (the player settings,
  ///        `locale.language`); empty function or result: none.
  void set_saved_language(std::function<std::string()> saved);
  /// @brief Called after every set_language() with the new requested code,
  ///        to save it (the player settings).
  void set_on_language_chosen(std::function<void(const std::string&)> chosen);

  /// @brief The system's preferred languages, most preferred first
  ///        (`"es-ES"`, `"en"`).
  static std::vector<std::string> system_languages();

  /// @brief The shipped languages (code and native name), default first.
  std::vector<baked::language_entry> languages() const;
  /// @brief The project's default language (`"en"` without an index).
  std::string default_language() const;

  /**
   * @brief Translate @p text: a `$$KEY`, a make_message() string, or plain
   *        text (unchanged). With @p args, the result is formatted with
   *        i18n::format_message() (`{0}`, `{0:n}`, `{0:p}`); an argument that
   *        is itself a `$$KEY` is translated first.
   */
  std::string translate(std::string_view text, const std::vector<std::string>& args = {}) const;

  /**
   * @brief Translate plural key @p key (`"$$ITEMS"` or `"ITEMS"`) for
   *        @p count: `ITEMS.<category>` (CLDR, DESIGN 7.5), else
   *        `ITEMS.other`, else `ITEMS`. `{0}` is @p count unless @p args are
   *        given.
   */
  std::string translate_plural(std::string_view key, int64_t count, const std::vector<std::string>& args = {}) const;

  /// @brief Whether the current tables (or the default language) define
  ///        @p key (without `$$`).
  bool has_key(std::string_view key) const;

  /// @brief Font @p name, or its replacement for the current language
  ///        (`<lang>.fonts`, DESIGN 7.6).
  std::string resolve_font(const std::string& name) const;
  /// @brief Asset path @p path, or its `@path` override for the current
  ///        language (DESIGN 7.7). `"<atlas>#<image>"` references are
  ///        matched whole first, then by their atlas part.
  std::string resolve_asset(const std::string& path) const;

  /// @brief Whether the current language has any `@` asset override.
  bool has_asset_overrides() const;

  /// @brief Bumped by every language or table change; caches compare it.
  uint64_t revision() const;

  /// @brief Override the index path (tests, projects with another layout).
  void set_index_path(std::string path);

 private:
  struct tables {
    baked::language_index_record index;
    bool has_index = false;
    std::string language;   ///< Resolved code in use.
    std::string requested;
    std::shared_ptr<const wish::translation_map> current; ///< chained to the default
    std::shared_ptr<const wish::translation_map> fallback; ///< default language only
    std::unordered_map<std::string, std::string> fonts;
    std::unordered_map<std::string, std::string> assets;
  };

  std::shared_ptr<const tables> snapshot() const;
  std::shared_ptr<const tables> load(const std::string& requested) const;
  std::string resolve(const tables& t, const std::string& code) const;
  void publish(const std::string& language);
  std::string lookup(const tables& t, std::string_view key) const;

  std::function<std::string()> saved_language_;
  std::function<void(const std::string&)> on_chosen_;
  std::shared_ptr<file_system> files_;
  std::shared_ptr<event_manager> events_;
  std::string index_path_ = kDefaultIndexPath;
  mutable bison::synchronized<std::shared_ptr<const tables>> tables_;
  mutable std::atomic<uint64_t> revision_{1};
  mutable std::atomic<bool> loaded_{false};
  size_t mounts_seen_ = static_cast<size_t>(-1);
};

/// @brief `localize_mesh_images()` for one mesh.
void localize_mesh_image(sprite_component& mesh, const localization_manager& l10n);

/**
 * @brief Applies @p l10n's `@` asset overrides (DESIGN 7.7) to the images of
 *        every `SpriteComponent` of @p sc (`sprite_component::
 *        set_localized_image()`), and drops overrides no longer in effect.
 *        Cheap when the language has no overrides and none were applied.
 *        Called each frame before images are resolved.
 */
void localize_mesh_images(scene& sc, const localization_manager& l10n);

/// @brief Register `localization_manager` as `"__GenieLocalizationManager"`
///        (its methods `Scriptable`, reachable over RMI).
void register_localization_manager();

} // namespace bdg::genie
