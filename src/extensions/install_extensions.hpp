// MIT License © 2026 Binary Dice Games
/**
 * @file install_extensions.hpp
 * @brief install_extensions() -- defined in a source CMake generates
 *        (cmake/Extensions.cmake), linked as `genie_extensions`.
 */
#pragma once

namespace bdg::genie {

/// @brief Install every extension compiled into this build. Idempotent; call
///        before `register_engine_classes()`.
void install_extensions();

} // namespace bdg::genie
