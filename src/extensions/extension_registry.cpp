// MIT License © 2026 Binary Dice Games
/// @file extension_registry.cpp
/// @brief Installed extensions, component class registration, error policy.
#include "src/extensions/extension_registry.hpp"

#include "src/logging/genie_log.hpp"

#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

struct entry {
  std::shared_ptr<extension> ext;
  bool registered = false;
};

struct registry_state {
  // Recursive: register_classes() holds it while register_component_class()
  // records owners.
  std::recursive_mutex mtx;
  std::map<std::string, entry> entries;
  std::map<hash_t, std::string> class_owners;
  std::string registering; ///< name of the extension inside register_classes()
  std::set<std::string> logged;
};

registry_state& state() {
  static registry_state s;
  return s;
}

} // namespace

namespace extension_registry {

bool install(const std::string& id, std::unique_ptr<extension> ext) {
  auto& s = state();
  std::lock_guard lk{s.mtx};
  if (!ext || s.entries.count(id))
    return false;
  s.entries.emplace(id, entry{std::move(ext)});
  return true;
}

void remove(const std::string& id) {
  auto& s = state();
  std::lock_guard lk{s.mtx};
  s.entries.erase(id);
}

std::vector<std::shared_ptr<extension>> installed() {
  auto& s = state();
  std::lock_guard lk{s.mtx};
  std::vector<std::shared_ptr<extension>> out;
  for (const auto& [id, e] : s.entries)
    out.push_back(e.ext);
  return out;
}

void register_classes() {
  auto& s = state();
  std::lock_guard lk{s.mtx};
  for (auto& [id, e] : s.entries) {
    if (e.registered)
      continue;
    s.registering = e.ext->name();
    try {
      e.ext->register_classes();
    } catch (const std::exception& ex) {
      s.registering.clear();
      throw std::runtime_error("extension '" + std::string{e.ext->name()} + "': " + ex.what());
    }
    s.registering.clear();
    e.registered = true;
  }
}

void guarded(const extension& ext, const char* hook, const std::function<void()>& fn) {
  std::string error;
  try {
    fn();
    return;
  } catch (const std::exception& e) {
    error = e.what();
  } catch (...) {
    error = "unknown exception";
  }
  const std::string message = "extension '" + std::string{ext.name()} + "' " + hook + ": " + error;
  auto& s = state();
  {
    std::lock_guard lk{s.mtx};
    if (!s.logged.insert(message).second)
      return;
  }
  log_error(kLogScene, message);
}

} // namespace extension_registry

void register_component_class(dynamic_ptr proto, dynamic::factory_fn factory) {
  auto& s = state();
  std::lock_guard lk{s.mtx};
  const key_t klass = proto->as<key_t>(dynamic::CLASS);
  const std::string name = lookup_registered_key_name(klass.id).value_or(std::to_string(klass.id));
  const std::string owner = s.registering.empty() ? "an extension" : s.registering;
  bool taken = false;
  {
    auto lp = dynamic::getRegistry().rlock();
    auto ns = lp->find(key_t{"genie"});
    taken = ns != lp->end() && ns->second.count(klass) != 0;
  }
  if (taken) {
    auto it = s.class_owners.find(klass.id);
    throw std::runtime_error("component class '" + name + "' of '" + owner + "' is already registered by " +
        (it == s.class_owners.end() ? std::string{"the engine"} : "'" + it->second + "'"));
  }
  if (!dynamic::addClass("genie"_key, std::move(proto), "Component"_key, std::move(factory)))
    throw std::runtime_error("component class '" + name + "' of '" + owner + "' could not be registered");
  s.class_owners[klass.id] = owner;
}

} // namespace bdg::genie
