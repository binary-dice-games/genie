// MIT License © 2026 Binary Dice Games
/// @file toolchain_registry.cpp
#include "src/toolchains/toolchain_registry.hpp"

namespace bdg::genie::toolchains {

void toolchain_registry::register_toolchain(toolchain_ptr tc) {
  if (!tc)
    return;
  toolchains_[tc->name()] = std::move(tc);
}

toolchain_ptr toolchain_registry::find(const std::string& name) const {
  auto it = toolchains_.find(name);
  return it != toolchains_.end() ? it->second : nullptr;
}

} // namespace bdg::genie::toolchains
