// MIT License © 2026 Binary Dice Games
/// @file asset.cpp
/// @brief Registers the Asset prototype in the "genie" bison namespace.
#include "src/assets/asset.hpp"

namespace bdg::genie {

using namespace bdg::bison;

void register_asset() {
  auto proto = dynamic_ptr{"Asset"_rkey, {}};
  proto->addField(
      "name"_rkey,
      field{
          key_t{0U},
          attr<DisplayName>("Name"),
          attr<Description>("Unique name this asset is looked up by."),
          attr<Category>("Identity"),
          attr<Hidden>()}); // a path hash: meaningless as an Inspector field
  proto->addField(
      "state"_rkey,
      field{
          "unloaded"_key,
          attr<DisplayName>("State"),
          attr<Description>("Load state: one of unloaded/loading/loaded/failed."),
          attr<Category>("Behavior"),
          attr<Hidden>()}); // runtime state, not an editable property
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Asset"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("Base class for loadable resources."));
  dynamic::addClass(
      "genie"_key, std::move(proto), key_t{0U}, dynamic::make_factory<asset>("genie"_key, "Asset"_key));
}

} // namespace bdg::genie
