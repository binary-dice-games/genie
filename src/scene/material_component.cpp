// MIT License © 2026 Binary Dice Games
/// @file material_component.cpp
/// @brief Registers the MaterialComponent prototype and implements
///        material_component's cached asset resolution.
#include "src/scene/material_component.hpp"

namespace bdg::genie {

using namespace bdg::bison;

void material_component::set_material_name(const std::string& name) {
  (*this)["material_name"_key] = name;
  resolved_material_.reset();
}

material_asset* material_component::resolved_material(asset_manager& manager) {
  if (!resolved_material_) {
    const auto& name = (*this)["material_name"_key].as<std::string>();
    if (name.empty())
      return nullptr;
    resolved_material_ = std::dynamic_pointer_cast<material_asset>(manager.find(name, "MaterialAsset"_key));
  }
  return resolved_material_.get();
}

void register_material_component() {
  auto proto = dynamic_ptr{"MaterialComponent"_key, {}};
  proto->addField(
      "material_name"_key,
      field{
          std::string{""},
          attr<DisplayName>("Material"),
          attr<Description>("Lookup name of the material_asset this component references."),
          attr<Category>("Content")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Material Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("References a material_asset by name."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<material_component>("genie"_key, "MaterialComponent"_key));
}

} // namespace bdg::genie
