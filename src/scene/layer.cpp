// MIT License © 2026 Binary Dice Games
/// @file layer.cpp
/// @brief Registers the Layer prototype in the "genie" bison namespace.
#include "src/scene/layer.hpp"

namespace bdg::genie {

using namespace bdg::bison;

void layer::add_object(key_t name, dynamic_ptr obj) {
  set_collection_entry(*this, "objects"_key, name, std::move(obj));
}

void register_layer() {
  auto proto = dynamic_ptr{"Layer"_key, {}};
  proto->addField(
      "objects"_key,
      field{
          dynamic_ptr{key_t{0U}, {}},
          attr<DisplayName>("Objects"),
          attr<Description>("Nested objects belonging to this layer."),
          attr<Category>("Content")});
  proto->addField(
      "order"_key,
      field{
          int32_t{0},
          attr<DisplayName>("Order"),
          attr<Description>("Depth-sort key within the owning scene. Lower values render first."),
          attr<Category>("Layout")});
  proto->addField(
      "visible"_key,
      field{
          true,
          attr<DisplayName>("Visible"),
          attr<Description>("Whether this layer is rendered."),
          attr<Category>("Behavior")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Layer"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("A depth-ordered group of objects."));
  dynamic::addClass("genie"_key, std::move(proto), key_t{0U}, dynamic::make_factory<layer>("genie"_key, "Layer"_key));
}

} // namespace bdg::genie
