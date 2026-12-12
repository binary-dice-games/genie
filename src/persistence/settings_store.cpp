// MIT License © 2026 Binary Dice Games
/**
 * @file settings_store.cpp
 * @brief genie::settings_store (spec/44_game_ui/DESIGN.md section 8.2).
 */
#include "src/persistence/settings_store.hpp"

#include "src/logging/genie_log.hpp"
#include "src/scripting/script_attributes.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <system_error>

using namespace bdg::bison;

namespace bdg::genie {

namespace {

/// @brief @p value as one of the stored types; nullopt when unsupported.
std::optional<field> normalize(const field& value) {
  if (value.is<bool>())
    return field{value.get_as<bool>()};
  if (value.is<int32_t>())
    return field{value.get_as<int32_t>()};
  if (value.is<float>())
    return field{value.get_as<float>()};
  if (value.is<std::string>())
    return field{value.get_as<std::string>()};
  if (value.is<bison::key_t>()) {
    if (auto name = lookup_registered_key_name(value.as<bison::key_t>().id))
      return field{std::string{*name}};
  }
  return std::nullopt;
}

bool same_value(const field& a, const field& b) {
  if (a.is<bool>() && b.is<bool>())
    return a.get_as<bool>() == b.get_as<bool>();
  if (a.is<int32_t>() && b.is<int32_t>())
    return a.get_as<int32_t>() == b.get_as<int32_t>();
  if (a.is<float>() && b.is<float>())
    return a.get_as<float>() == b.get_as<float>();
  if (a.is<std::string>() && b.is<std::string>())
    return a.get_as<std::string>() == b.get_as<std::string>();
  return false;
}

nlohmann::json to_json(const field& value) {
  if (value.is<bool>())
    return value.get_as<bool>();
  if (value.is<int32_t>())
    return value.get_as<int32_t>();
  if (value.is<float>())
    return value.get_as<float>();
  return value.get_as<std::string>();
}

std::optional<field> from_json(const nlohmann::json& j) {
  if (j.is_boolean())
    return field{j.get<bool>()};
  if (j.is_number_integer())
    return field{static_cast<int32_t>(j.get<int64_t>())};
  if (j.is_number())
    return field{j.get<float>()};
  if (j.is_string())
    return field{j.get<std::string>()};
  return std::nullopt;
}

} // namespace

settings_store_ptr settings_store::instantiate(std::filesystem::path file) {
  return std::make_shared<settings_store>(
      dynamic::instantiate("genie"_key, "__GenieSettingsStore"_key), std::move(file));
}

settings_store::settings_store(dynamic&& base, std::filesystem::path file)
    : dynamic(std::move(base)), file_(std::move(file)) {}

settings_store::~settings_store() {
  flush();
}

void settings_store::load() {
  std::lock_guard lock(mtx_);
  std::error_code ec;
  if (file_.empty() || !std::filesystem::is_regular_file(file_, ec))
    return;
  std::ifstream in(file_, std::ios::binary);
  std::stringstream ss;
  ss << in.rdbuf();
  nlohmann::json j = nlohmann::json::parse(ss.str(), nullptr, false);
  if (!j.is_object()) {
    log_warning(kLogScene, "settings: '" + file_.string() + "' is not a JSON object; using defaults");
    return;
  }
  for (const auto& [key, value] : j.items()) {
    if (auto f = from_json(value)) {
      values_[key] = *f;
      pending_.push_back(key);
    }
  }
  ++version_;
}

std::optional<field> settings_store::get(const std::string& key) const {
  default_provider provider;
  {
    std::lock_guard lock(mtx_);
    auto it = values_.find(key);
    if (it != values_.end())
      return std::optional<field>{std::in_place, it->second};
    provider = default_provider_;
  }
  // Outside the lock: the provider reads engine state.
  return provider ? provider(key) : std::nullopt;
}

bool settings_store::has(const std::string& key) const {
  std::lock_guard lock(mtx_);
  return values_.count(key) != 0;
}

bool settings_store::set(const std::string& key, const field& value) {
  if (key.empty())
    throw std::invalid_argument("settings: empty key");
  auto normalized = normalize(value);
  if (!normalized)
    throw std::invalid_argument("settings: '" + key + "' must be a bool, number or string");
  std::lock_guard lock(mtx_);
  auto it = values_.find(key);
  if (it != values_.end() && same_value(it->second, *normalized))
    return false;
  values_[key] = *normalized;
  if (std::find(pending_.begin(), pending_.end(), key) == pending_.end())
    pending_.push_back(key);
  ++version_;
  dirty_ = true;
  changed_at_ = std::chrono::steady_clock::now();
  return true;
}

std::vector<std::string> settings_store::keys() const {
  std::lock_guard lock(mtx_);
  std::vector<std::string> out;
  out.reserve(values_.size());
  for (const auto& [key, value] : values_)
    out.push_back(key);
  return out;
}

std::uint64_t settings_store::version() const {
  std::lock_guard lock(mtx_);
  return version_;
}

void settings_store::set_applier(applier fn) {
  std::lock_guard lock(mtx_);
  applier_ = std::move(fn);
}

void settings_store::set_default_provider(default_provider fn) {
  std::lock_guard lock(mtx_);
  default_provider_ = std::move(fn);
}

void settings_store::apply_pending(std::chrono::milliseconds write_delay) {
  std::vector<std::pair<std::string, field>> changed;
  applier fn;
  bool write = false;
  {
    std::lock_guard lock(mtx_);
    for (const std::string& key : pending_)
      changed.emplace_back(key, values_[key]);
    pending_.clear();
    fn = applier_;
    write = dirty_ && std::chrono::steady_clock::now() - changed_at_ >= write_delay;
  }
  // Outside the lock: an applier may read the store.
  if (fn) {
    for (const auto& [key, value] : changed)
      fn(key, value);
  }
  if (write)
    flush();
}

bool settings_store::flush() {
  std::lock_guard lock(mtx_);
  if (!dirty_ || file_.empty())
    return true;
  nlohmann::json j = nlohmann::json::object();
  for (const auto& [key, value] : values_)
    j[key] = to_json(value);
  std::error_code ec;
  std::filesystem::create_directories(file_.parent_path(), ec);
  // Write a sibling then rename, so a crash never leaves half a file.
  const auto tmp = std::filesystem::path(file_.string() + ".tmp");
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    out << j.dump(2);
    if (!out) {
      log_warning(kLogScene, "settings: cannot write '" + tmp.string() + "'");
      return false;
    }
  }
  std::filesystem::rename(tmp, file_, ec);
  if (ec) {
    log_warning(kLogScene, "settings: cannot replace '" + file_.string() + "': " + ec.message());
    return false;
  }
  dirty_ = false;
  return true;
}

// ── Registration ────────────────────────────────────────────────────────────

void register_settings_store() {
  auto proto = dynamic_ptr{"__GenieSettingsStore"_rkey, {}};
  proto->addMethod("get_json"_rkey,
      method{[](dynamic& self, const dynamic& p) -> dynamic {
               auto v = static_cast<settings_store&>(self).get(p.get_as<std::string>("key"_key, std::string{}));
               dynamic result;
               result["value"_key] = v ? to_json(*v).dump() : std::string{"null"};
               return result;
             },
          attr<DisplayName>("get_json"), attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"key:str"}),
          attr<Description>("A setting's value as JSON text (\"null\" when unset), for genie.settings.get().")});
  proto->addMethod("set_json"_rkey,
      method{[](dynamic& self, const dynamic& p) -> dynamic {
               const auto key = p.get_as<std::string>("key"_key, std::string{});
               nlohmann::json j = nlohmann::json::parse(p.get_as<std::string>("value"_key, std::string{}), nullptr, false);
               auto f = from_json(j);
               if (!f)
                 throw std::invalid_argument("settings: '" + key + "' must be a bool, number or string");
               dynamic result;
               result["value"_key] = static_cast<settings_store&>(self).set(key, *f);
               return result;
             },
          attr<DisplayName>("set_json"), attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"key:str", "value:str"}),
          attr<Description>("Set a setting from JSON text (bool, number or string), for genie.settings.set(). "
                            "Returns whether it changed.")});
  proto->addMethod("keys_json"_rkey,
      method{[](dynamic& self, const dynamic&) -> dynamic {
               dynamic result;
               result["value"_key] = nlohmann::json(static_cast<settings_store&>(self).keys()).dump();
               return result;
             },
          attr<DisplayName>("keys_json"), attr<Scriptable>(),
          attr<Description>("Every setting key as a JSON list, for genie.settings.keys().")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Settings Store"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
      "The player's settings (settings.json next to the save slots; spec/44_game_ui section 8.2)."));
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
