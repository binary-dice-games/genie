// MIT License © 2026 Binary Dice Games
/// @file material_component.cpp
/// @brief Registers the MaterialComponent prototype and implements
///        material_component's cached asset resolution.
#include "src/scene/material_component.hpp"
#include "src/net/net_attributes.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/assets/asset_ref.hpp"
#include "src/editor/editor_icons.hpp"

#include <stdexcept>

namespace bdg::genie {

using namespace bdg::bison;

void material_component::set_material_name(const std::string& name) {
  *ensured_field(*this, material_name_field_, "material_name"_key) = name;
  resolved_material_.reset();
}

material_asset* material_component::resolved_material(asset_manager& manager) {
  if (!resolved_material_) {
    const auto& name = cached_field(*this, material_name_field_, "material_name"_key)->as<std::string>();
    if (name.empty())
      return nullptr;
    // A material is a ".mat" file: load() returns the cached asset, or
    // starts loading the file the first time it is named.
    try {
      resolved_material_ = std::dynamic_pointer_cast<material_asset>(manager.load(name, "MaterialAsset"_key));
    } catch (const std::runtime_error&) {
      return nullptr; // empty or sandbox-escaping path
    }
  }
  return resolved_material_.get();
}

void register_material_component() {
  auto proto = dynamic_ptr{"MaterialComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("material"));
  proto->addField(
      "material_name"_rkey,
      field{
          std::string{""},
          attr<Replicated>(),
          attr<DisplayName>("Material"),
          attr<Description>("Lookup name of the material_asset this component references."),
          attr<Category>("Content"),
          // Assigned through the Inspector's drop slot, not a free-text row.
          attr<Hidden>(),
          attr<AssetRef>("MaterialAsset", "set_material_name")});
  proto->addMethod(
      "set_material_name"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<material_component&>(self).set_material_name(p.as<std::string>("name"_key));
            return dynamic{};
          },
          attr<DisplayName>("set_material_name"),
          attr<Description>("Set the material lookup name and invalidate the cached resolved material. "
                            "Params: \"name\" (string).")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Material Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Rendering"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("material"), 5));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("References a material_asset by name."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<material_component>("genie"_key, "MaterialComponent"_key));
}

} // namespace bdg::genie
