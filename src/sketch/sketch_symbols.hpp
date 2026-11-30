// MIT License © 2026 Binary Dice Games
/**
 * @file sketch_symbols.hpp
 * @brief Resolves a Symbol element's `symbol` id to a parsed SVG
 *        (spec/32_sketch_layer/DESIGN.md sections 5.3, 7).
 *
 * An id is either `lib:<id>` (an entry of the symbol library, see
 * `sketch_library.hpp`) or a path relative to one of the registered roots.
 * Parsed documents are cached; failures are cached too so a missing file is
 * not re-read every frame (call `sketch_symbols_clear()` after changing roots
 * or files).
 */
#pragma once

#include "src/sketch/svg_shapes.hpp"

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace bdg::genie {

/// @brief Replaces the directories symbols are looked up in (searched in
///        order, so a project root listed first overrides the built-in one),
///        and clears the cache.
void sketch_set_symbol_roots(std::vector<std::filesystem::path> roots);

/// @brief The registered roots.
std::vector<std::filesystem::path> sketch_symbol_roots();

/// @brief The parsed SVG for @p symbol, or nullptr when it cannot be found or
///        parsed. The pointer stays valid until the next `sketch_symbols_clear()`
///        / `sketch_set_symbol_roots()`.
const svg_document* sketch_symbol_document(const std::string& symbol);

/// @brief Installs an exact `lib:` id -> file index (built by `sketch_library`);
///        ids not in it fall back to a search by file stem in the roots.
void sketch_set_symbol_paths(std::map<std::string, std::filesystem::path> paths);

/// @brief Directory holding the built-in sketch resources (`library/`,
///        `fonts/`): set by the app, else `$GENIE_SKETCH_DIR`, else the
///        source-tree `resources/sketch` this build was configured from.
std::filesystem::path sketch_builtin_dir();
void sketch_set_builtin_dir(std::filesystem::path dir);

/// @brief Drops every cached document.
void sketch_symbols_clear();

} // namespace bdg::genie
