// MIT License © 2026 Binary Dice Games
/// @file component.cpp
/// @brief Registers the Component prototype in the "genie" bison namespace.
#include "src/scene/component.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scripting/script_attributes.hpp"

#include "src/rmi/shared/constants.hpp"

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

object* component::owner_object() const {
  auto ud = getUserdata();
  if (ud.get() != owner_ud_held_.get()) {
    owner_ud_ = dynamic_cast<const component_owner*>(ud.get());
    owner_ud_held_ = std::move(ud);
  }
  return owner_ud_ ? owner_ud_->owner : nullptr;
}

void component::queue_sprite_sync() const {
  if (object* owner = owner_object())
    if (layer* owning = owner->owning_layer())
      owning->queue_sprite_sync(*owner);
}

void component::mark_owner_dirty() const {
  if (object* owner = owner_object())
    if (layer* owning = owner->owning_layer())
      owning->mark_dirty(*owner);
}

void component::note_field_write(key_t key) const {
  if (key == "position"_key || key == "rotation"_key || key == "scale"_key || key == "sort_offset"_key ||
      key == "sort_order"_key || key == "width"_key || key == "height"_key || key == "pivot"_key)
    mark_owner_dirty();
  else
    queue_sprite_sync();
}

void register_component() {
  auto proto = dynamic_ptr{"Component"_rkey, {}};
  // Every field/method of this class and its subclasses is reachable from
  // game scripts (spec/23_scripting/DESIGN.md section 7.4).
  (*proto)[dynamic::CLASS].addAttribute(attr<Scriptable>());
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("component")));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("Base class for scene-object components."));
  // A remote "set" writes fields directly: report it like any other change,
  // so culling and sprite synchronization see it (bison's __setter hook runs
  // before the patch is applied; both act later).
  proto->addMethod(rmi::shared::constants::HOOK_SETTER, method{[](dynamic& self, const dynamic& p) -> dynamic {
                     if (auto owner = std::dynamic_pointer_cast<component_owner>(self.getUserdata());
                         owner && owner->owner) {
                       auto ud = std::dynamic_pointer_cast<object_parent>(owner->owner->getUserdata());
                       if (ud && ud->owning_layer)
                         ud->owning_layer->mark_dirty(*owner->owner);
                     }
                     dynamic patch;
                     p.forEach([&patch](key_t k, const field& f) {
                       if (k != dynamic::CLASS && k != dynamic::PARENT && k != dynamic::NAMESPACE)
                         patch[k] = f;
                     });
                     return patch;
                   }});
  dynamic::addClass(
      "genie"_key, std::move(proto), key_t{0U}, dynamic::make_factory<component>("genie"_key, "Component"_key));
}

} // namespace bdg::genie
