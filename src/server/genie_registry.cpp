// MIT License © 2026 Binary Dice Games
/// @file genie_registry.cpp
/// @brief Implementation of register_engine_classes().
#include "src/server/genie_registry.hpp"

#include "src/assets/asset.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/assets/material_asset.hpp"
#include "src/assets/texture_asset.hpp"

namespace bdg::genie {

void register_engine_classes() {
  // Dependency order: asset before its subclasses.
  register_asset();
  register_texture_asset();
  register_material_asset();
  register_asset_manager();
}

} // namespace bdg::genie
