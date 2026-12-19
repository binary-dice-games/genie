// MIT License © 2026 Binary Dice Games
/// @file component.cpp
/// @brief Registers the Component prototype in the "genie" bison namespace.
#include "src/scene/component.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/editor/editor_icons.hpp"

#include <array>
#include <atomic>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

/// Aliased base class keys (few: written at registration, read per lookup).
std::array<std::atomic<uint32_t>, 8> g_aliases{};

} // namespace

void register_component_alias(key_t base) {
  for (auto& slot : g_aliases) {
    uint32_t expected = 0;
    if (slot.load() == base.id || slot.compare_exchange_strong(expected, base.id) || expected == base.id)
      return;
  }
}

bool has_component_alias(key_t base) {
  for (const auto& slot : g_aliases) {
    const uint32_t id = slot.load(std::memory_order_relaxed);
    if (id == 0)
      return false;
    if (id == base.id)
      return true;
  }
  return false;
}

void register_component() {
  auto proto = dynamic_ptr{"Component"_rkey, {}};
  // Every field/method of this class and its subclasses is reachable from
  // game scripts (spec/23_scripting/DESIGN.md section 7.4).
  (*proto)[dynamic::CLASS].addAttribute(attr<Scriptable>());
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("component")));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("Base class for scene-object components."));
  dynamic::addClass(
      "genie"_key, std::move(proto), key_t{0U}, dynamic::make_factory<component>("genie"_key, "Component"_key));
}

} // namespace bdg::genie
