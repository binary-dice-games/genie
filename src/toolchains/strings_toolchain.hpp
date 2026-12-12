// MIT License © 2026 Binary Dice Games
/**
 * @file strings_toolchain.hpp
 * @brief genie::toolchains::strings_toolchain -- bakes a project's wish-format
 *        `.lang` translation files into binary `StringTable`s
 *        (spec/44_game_ui/DESIGN.md section 7.2).
 */
#pragma once

#include "src/baked/baked_strings.hpp"
#include "src/toolchains/toolchain.hpp"
#include "src/toolchains/toolchain_registry.hpp"

#include <map>
#include <string>
#include <vector>

namespace bdg::genie::toolchains {

/**
 * Registered under `"strings"`. The `.meta`:
 *
 * ```json
 * {"toolchain": "strings", "default_language": "en",
 *  "languages": [{"code": "en", "name": "English"}, {"code": "es", "name": "Español"}],
 *  "strict": false,
 *  "sources": [{"role": "en", "path": "en.lang"}, {"role": "es", "path": "es.lang"},
 *              {"role": "es/menu", "path": "menu/es.lang"}, {"role": "ja.fonts", "path": "ja.fonts"}]}
 * ```
 *
 * A source role is a language code (`"es"`), a language code and a
 * distinguishing suffix after `/` (several files of one language, merged),
 * or `"<lang>.fonts"` (per-language font replacements, `FONT = replacement`
 * lines). A `.lang` key starting with `@` is an asset override.
 *
 * Writes `<lang>.strings` per language and `<output_name>.languages`, the
 * index with the build checks' warnings. A key defined in two files of one
 * language is an error; missing keys, extra keys, differing placeholders and
 * missing plural categories are warnings, or errors with `"strict": true`.
 */
class strings_toolchain : public toolchain {
 public:
  std::string name() const override {
    return "strings";
  }

  uint32_t output_version() const override {
    return 1;
  }

  bool supports_thumbnail() const override {
    return false;
  }

  bool process(
      const toolchain_input& input,
      std::vector<std::filesystem::path>& outputs,
      std::string& error) const override;
};

/// @brief One language's merged sources, as bake_strings() takes them.
struct language_sources {
  /// Each `.lang` file's text with a name for messages.
  std::vector<std::pair<std::string, std::string>> lang_files;
  /// `.fonts` file texts.
  std::vector<std::string> font_files;
};

/// @brief The pure part of the toolchain: tables and index from sources.
/// @return false with @p error set on a hard error (duplicates; any check
///         when @p strict).
bool bake_strings(const std::map<std::string, language_sources>& sources, const std::string& default_language,
    const std::vector<baked::language_entry>& names, bool strict, std::vector<baked::string_table_record>& tables,
    baked::language_index_record& index, std::string& error);

/// @brief Registers a `strings_toolchain` into @p registry.
void register_strings_toolchain(toolchain_registry& registry);

} // namespace bdg::genie::toolchains
