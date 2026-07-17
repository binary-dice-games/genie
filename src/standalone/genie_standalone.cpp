// MIT License © 2026 Binary Dice Games
/// @file genie_standalone.cpp
/// @brief Implementation of genie::standalone.
#include "src/standalone/genie_standalone.hpp"

#include "src/server/genie_registry.hpp"

namespace bdg::genie {

void standalone::start() {
  register_engine_classes();
  wish::standalone::start();
}

} // namespace bdg::genie
