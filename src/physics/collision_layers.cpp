// MIT License © 2026 Binary Dice Games
/// @file collision_layers.cpp
/// @brief Implements collision_layers.
#include "src/physics/collision_layers.hpp"

#include "src/config/config.hpp"
#include "src/logging/genie_log.hpp"

#include <algorithm>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

constexpr std::uint64_t kDefaultLayer = 0x1;
/// The bit of the first named layer, after `Default` and `kRampBlocks`.
constexpr std::size_t kFirstBit = 2;

std::string trimmed(const std::string& s) {
  const auto first = s.find_first_not_of(" \t");
  return first == std::string::npos ? std::string{} : s.substr(first, s.find_last_not_of(" \t") - first + 1);
}

} // namespace

collision_layers::collision_layers(const std::vector<std::string>& names) {
  for (const std::string& raw : names) {
    const std::string name = trimmed(raw);
    if (name.empty() || name == "Default" || name == "None" ||
        std::find(names_.begin(), names_.end(), name) != names_.end())
      continue;
    if (names_.size() == kMaxLayers) {
      log_warning(kLogPhysics, "physics.layers: more than 32 layers, '" + name + "' and later ones are ignored");
      break;
    }
    names_.push_back(name);
  }
}

collision_layers collision_layers::from_config() {
  std::vector<std::string> names;
  // Arrays load as an indexed dynamic.
  const auto* physics = config::root().findField<dynamic_ptr>("physics"_key);
  const auto* list = physics && *physics ? (*physics)->findField<dynamic_ptr>("layers"_key) : nullptr;
  if (list && *list)
    for (hash_t i = 0; const auto* name = (*list)->findField<std::string>(key_t{i}); ++i)
      names.push_back(*name);
  return collision_layers{names};
}

std::uint64_t collision_layers::find(const std::string& name) {
  if (name == "Default")
    return kDefaultLayer;
  const auto it = std::find(names_.begin(), names_.end(), name);
  if (it != names_.end())
    return std::uint64_t{1} << (kFirstBit + static_cast<std::size_t>(it - names_.begin()));
  if (warned_.insert(name).second)
    log_warning(kLogPhysics, "unknown collision layer '" + name + "': add it to physics.layers in the project settings");
  return 0;
}

std::uint64_t collision_layers::category(const std::string& name) {
  const std::string key = trimmed(name);
  const std::uint64_t bit = key.empty() ? kDefaultLayer : find(key);
  return bit ? bit : kDefaultLayer;
}

std::uint64_t collision_layers::mask(const std::string& names) {
  if (trimmed(names).empty())
    return ~std::uint64_t{0};
  std::uint64_t out = kQuery;
  for (std::size_t start = 0; start <= names.size();) {
    const std::size_t end = std::min(names.find(',', start), names.size());
    const std::string name = trimmed(names.substr(start, end - start));
    if (!name.empty() && name != "None")
      out |= find(name);
    start = end + 1;
  }
  // Ramp blocks are part of a tilemap.
  if (out & kDefaultLayer)
    out |= kRampBlocks;
  return out;
}

} // namespace bdg::genie
