// MIT License © 2026 Binary Dice Games
/**
 * @file rebake.hpp
 * @brief Bake one asset in-process: the path the editor takes after editing
 *        a source (spec/40_binary_baked_assets/DESIGN.md "Editors write
 *        sources, toolchains write baked files"), and the helper tests use to
 *        produce baked fixtures from JSON source text instead of
 *        hand-writing baked files.
 */
#pragma once

#include "src/source_tree/source_tree.hpp"
#include "src/toolchains/toolchain_registry.hpp"

#include <filesystem>
#include <functional>
#include <string>

namespace bdg::genie::toolchains {

/**
 * @brief Write a minimal one-source `.meta` at @p meta unless it exists.
 * @param toolchain  The `"toolchain"` name.
 * @param role       The single source's role.
 * @param source     Source file name, relative to the `.meta`'s folder.
 */
bool write_meta_if_missing(
    const std::filesystem::path& meta,
    const std::string& toolchain,
    const std::string& role,
    const std::string& source);

/// @brief Registers the toolchain(s) a rebake may need (e.g.
///        `register_animation_toolchain`). Only those are linked in, so the
///        engine never pulls the image-packing toolchains.
using toolchain_registrar = std::function<void(toolchain_registry&)>;

/**
 * @brief Rebake the single asset declared by @p meta (under @p assets_dir)
 *        into @p output_dir with the toolchains @p registrar registers,
 *        ignoring the staleness cache.
 * @return false with @p error set if the bake failed.
 */
bool rebake(
    const source_tree& sources,
    const std::filesystem::path& output_dir,
    const std::filesystem::path& meta,
    const toolchain_registrar& registrar,
    std::string& error);

/**
 * @brief Bake source text into @p output_dir without a source tree: write
 *        @p text to a scratch `<name><source_ext>` with a one-source `.meta`
 *        and run @p toolchain on it, so the baked files land at
 *        `<output_dir>/<name>.<ext>`. @p name may contain folders
 *        ("animations/hero"). Uses every built-in toolchain (defined in
 *        `bake_source.cpp`, for tests and tools only).
 * @return false with @p error set if the bake failed.
 */
bool bake_source_text(
    const std::string& toolchain,
    const std::string& role,
    const std::string& source_ext,
    const std::string& text,
    const std::filesystem::path& output_dir,
    const std::string& name,
    std::string& error);

} // namespace bdg::genie::toolchains
