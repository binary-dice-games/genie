// MIT License © 2026 Binary Dice Games
/**
 * @file extension_registry.hpp
 * @brief The process-wide list of installed extensions and the dispatch of
 *        their process-level hooks.
 */
#pragma once

#include "src/extensions/extension.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace bdg::genie::extension_registry {

/**
 * @brief Install @p ext under @p id; hooks run in id order.
 *
 * Applications install before `register_engine_classes()`; engine code never
 * does.
 * @return false (and drops @p ext) when @p id is already installed.
 */
bool install(const std::string& id, std::unique_ptr<extension> ext);

/// @brief Test-only: uninstall @p id. Its classes stay registered.
void remove(const std::string& id);

/// @brief Installed extensions, in id order.
std::vector<std::shared_ptr<extension>> installed();

/// @brief Call `register_classes()` of each extension not yet registered.
/// @throws std::runtime_error naming the extension that failed.
void register_classes();

/// @brief Run @p fn, logging (once per extension, hook and message) instead
///        of propagating whatever it throws.
void guarded(const extension& ext, const char* hook, const std::function<void()>& fn);

} // namespace bdg::genie::extension_registry
