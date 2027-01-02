// MIT License © 2026 Binary Dice Games
/// @file asset_manager.cpp
/// @brief Registers and implements the async asset loader.
#include "src/assets/asset_manager.hpp"
#include "src/baked/baked_file.hpp"
#include "src/baked/baked_scene.hpp"
#include "src/baked/document_text.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/toolchains/scene_toolchain.hpp"
#endif // GENIE_PLAYER_ONLY
#include "src/packaging/vfs.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/logging/genie_log.hpp"
#include "src/perf/perf_monitor.hpp"

#include "src/scene/ref_param.hpp"

#include <context/file_service.hpp>

#include <chrono>
#include <fstream>
#include <stdexcept>
#include <utility>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;

// ── asset_manager ─────────────────────────────────────────────────────────────

asset_manager_ptr asset_manager::instantiate(std::filesystem::path resource_dir, wish::sync_context_ptr session) {
  return std::make_shared<asset_manager>(
      dynamic::instantiate("genie"_key, "__GenieAssetManager"_key), std::move(resource_dir), std::move(session));
}

asset_manager::asset_manager(dynamic&& base, std::filesystem::path resource_dir, wish::sync_context_ptr session)
    : dynamic(std::move(base)), resource_dir_(std::move(resource_dir)), session_(std::move(session)) {}

std::string asset_manager::resolve_or_throw(const std::string& path) const {
  auto resolved = wish::file_service::resolve_path(path, resource_dir_, /*allow_absolute=*/false);
  if (resolved.empty()) {
    if (path.empty())
      throw std::runtime_error("genie::asset_manager: path must not be empty");
    throw std::runtime_error("genie::asset_manager: path escapes the resource directory: " + path);
  }
  return resolved.string();
}

asset_ptr asset_manager::load(const std::string& path, key_t klass, load_callback on_complete) {
  {
    auto lk = by_path_.rlock();
    if (auto collection = lk->find(klass); collection != lk->end()) {
      if (auto it = collection->second.find(path); it != collection->second.end())
        return it->second;
    }
  }
  std::string key = resolve_or_throw(path);

  asset_ptr obj;
  {
    auto lk = assets_.wlock();
    auto& collection = (*lk)[klass];
    if (auto it = collection.find(key); it != collection.end()) {
      (*by_path_.wlock())[klass][path] = it->second;
      return it->second;
    }

    // create_instance() dispatches through klass's registered factory, so
    // `obj` comes back as its concrete C++ subtype (texture_asset, and
    // eventually sound_asset/shader_asset/mesh_asset) even though this
    // function only ever sees it through the common `asset` base fields.
    obj = std::static_pointer_cast<asset>(dynamic::create_instance("genie"_key, klass));
    // create_instance() falls back to a class-0 placeholder (rather than a
    // null dynamic_ptr -- see find_singleton_service()'s comment on this
    // exact footgun in context.cpp) when `klass` isn't registered in the
    // "genie" namespace; CLASS only comes back equal to `klass` itself once
    // a real prototype was found.
    if ((*obj)[dynamic::CLASS].as<key_t>().id != klass.id)
      throw std::runtime_error("genie::asset_manager: unknown asset class");
    (*obj)["name"_key] = key_t{key};
    (*obj)["path"_key] = path;
    (*obj)["state"_key] = "loading"_key;
    collection[key] = obj;
  }

  bool claimed = (*in_flight_->wlock())[klass].insert(key).second;
  if (claimed) {
    // Captured directly (not via a strong ref to `this`): see in_flight_'s
    // comment on why the background task must never hold a shared_ptr back
    // to asset_manager.
    std::shared_ptr<synchronized<in_flight_map>> in_flight = in_flight_;
    std::shared_ptr<std::atomic<int>> decode_count = decode_count_;
    std::weak_ptr<wish::sync_context> weak_session = session_;
    asset_ptr asset_to_update = obj;
    std::filesystem::path resolved_path{key};

    pool_.submit([in_flight, decode_count, importing = importing_, weak_session, klass, key, asset_to_update, resolved_path,
                     on_complete = std::move(on_complete)]() -> load_pool::finisher {
      perf::background_scope perf_scope(perf::background_id::asset_decode);
      decode_count->fetch_add(1, std::memory_order_relaxed);

      // asset_to_update->write_lock() covers load_contents() (asset_to_update
      // knows how to load its own kind of content -- image decode for
      // texture_asset, ...; asset_manager only orchestrates caching,
      // scheduling, and session state) and the "state" flip below: the
      // calling thread that got this asset back from load() is free to
      // read its fields/members (e.g. sprite_component::resolved_shader()
      // reading a still-loading shader's "state") at any point, so every
      // write here must run under the same lock those reads take -- see
      // asset::write_lock()'s doc comment.
      bool ok = false;
      {
        auto asset_lock = asset_to_update->write_lock();
        try {
          ok = asset_to_update->load_contents(resolved_path);
        } catch (const std::exception& e) {
          log_error(kLogAssets, resolved_path.string() + ": " + e.what());
        }
        asset_to_update->mark_content_changed();
        (*asset_to_update)["state"_key] = ok ? "loaded"_key : "failed"_key;
      }
      if (ok)
        log_debug(kLogAssets, "loaded " + resolved_path.string());
      else if (*importing && !vfs::exists(resolved_path))
        log_info(kLogAssets, resolved_path.string() + " is not baked yet: its import runs in the background");
      else
        log_error(kLogAssets, "failed to load " + resolved_path.string() + vfs::describe_missing(resolved_path));

      // What takes the session's lock, or is the caller's code, runs on the
      // finisher thread (see load_pool).
      return [in_flight, weak_session, klass, key, asset_to_update, ok, on_complete] {
        if (auto sess = weak_session.lock()) {
          auto lock = wish::context_wlock{*sess};
          lock->dirty.store(wish::kDirtySettleFrames, std::memory_order_release);
        }

        // Invoked from a background thread, after `state` has settled and
        // outside of both locks above -- never on the thread that called
        // load().
        if (on_complete) {
          try {
            on_complete(asset_to_update, ok);
          } catch (const std::exception& e) {
            log_error(kLogAssets, std::string{"load callback failed: "} + e.what());
          }
        }

        (*in_flight->wlock())[klass].erase(key);
      };
    });
  }

  return obj;
}

asset_ptr asset_manager::load_sync(const std::string& path, key_t klass) {
  std::string key = resolve_or_throw(path);

  asset_ptr obj;
  {
    auto lk = assets_.wlock();
    auto& collection = (*lk)[klass];
    if (auto it = collection.find(key); it != collection.end()) {
      obj = it->second;
    } else {
      obj = std::static_pointer_cast<asset>(dynamic::create_instance("genie"_key, klass));
      if (!obj || (*obj)[dynamic::CLASS].as<key_t>().id != klass.id)
        throw std::runtime_error("genie::asset_manager: unknown asset class");
      (*obj)["name"_key] = key_t{key};
      (*obj)["path"_key] = path;
      (*obj)["state"_key] = "loading"_key;
      collection[key] = obj;
    }
  }

  auto asset_lock = obj->write_lock();
  if (obj->get_as<key_t>("state"_key, key_t{0U}) == "loaded"_key)
    return obj;
  decode_count_->fetch_add(1, std::memory_order_relaxed);
  const bool ok = obj->load_contents(std::filesystem::path{key});
  obj->mark_content_changed();
  (*obj)["state"_key] = ok ? "loaded"_key : "failed"_key;
  if (ok)
    log_debug(kLogAssets, "loaded " + key);
  else if (*importing_ && !vfs::exists(key))
    log_info(kLogAssets, key + " is not baked yet: its import runs in the background");
  else
    log_error(kLogAssets, "failed to load " + key);
  return obj;
}

void asset_manager::unload(const std::string& name, key_t klass) {
  std::string key;
  try {
    key = resolve_or_throw(name);
  } catch (const std::runtime_error&) {
    return;
  }
  auto lk = assets_.wlock();
  if (auto it = lk->find(klass); it != lk->end())
    it->second.erase(key);
  (*by_path_.wlock())[klass].clear();
  entries_epoch_.fetch_add(1, std::memory_order_acq_rel);
}

asset_ptr asset_manager::add(const std::string& path, asset_ptr a) {
  if (!a)
    throw std::runtime_error("genie::asset_manager: add() needs an asset");
  std::string key = resolve_or_throw(path);
  key_t klass;
  {
    auto lk = a->write_lock();
    klass = (*a)[dynamic::CLASS].as<key_t>();
    (*a)["name"_key] = key_t{key};
    (*a)["path"_key] = path;
    if (a->get_as<key_t>("state"_key, key_t{0U}) == "unloaded"_key)
      (*a)["state"_key] = "loaded"_key;
  }
  auto lk = assets_.wlock();
  (*lk)[klass][key] = a;
  (*by_path_.wlock())[klass].clear();
  entries_epoch_.fetch_add(1, std::memory_order_acq_rel);
  return a;
}

size_t asset_manager::loading_count() const {
  size_t n = 0;
  auto lock = in_flight_->rlock();
  for (const auto& [klass, keys] : *lock)
    n += keys.size();
  return n;
}

size_t asset_manager::reload_all(std::optional<std::filesystem::file_time_type> since) {
  std::vector<std::pair<std::string, asset_ptr>> loaded;
  {
    auto lk = assets_.rlock();
    for (const auto& [klass, collection] : *lk)
      for (const auto& [key, a] : collection)
        loaded.emplace_back(key, a);
  }
  size_t count = 0;
  for (const auto& [key, a] : loaded) {
    if (!a || !vfs::exists(key))
      continue;
    if (since) {
      std::error_code ec;
      const auto written = std::filesystem::last_write_time(key, ec);
      if (ec || written < *since)
        continue;
    }
    auto asset_lock = a->write_lock();
    const bool ok = a->load_contents(key);
    a->mark_content_changed();
    (*a)["state"_key] = ok ? "loaded"_key : "failed"_key;
    ++count;
  }
  return count;
}

void asset_manager::reload(const std::filesystem::path& file) {
  std::vector<std::pair<std::string, asset_ptr>> loaded;
  {
    auto lk = assets_.rlock();
    for (const auto& [klass, collection] : *lk)
      for (const auto& [key, a] : collection)
        loaded.emplace_back(key, a);
  }
  for (const auto& [key, a] : loaded) {
    std::error_code ec;
    if (!a || !std::filesystem::equivalent(key, file, ec))
      continue;
    auto asset_lock = a->write_lock();
    const bool ok = a->load_contents(key);
    a->mark_content_changed();
    (*a)["state"_key] = ok ? "loaded"_key : "failed"_key;
  }
}

std::filesystem::path asset_manager::file_path(const std::string& path) const {
  if (path.empty())
    return {};
  return wish::file_service::resolve_path(path, resource_dir_, /*allow_absolute=*/false);
}

bool asset_manager::write_back_copy(const std::string& path) const {
  if (sources_.empty())
    return false;
  const auto baked = file_path(path);
  std::error_code ec;
  if (baked.empty() || !std::filesystem::is_regular_file(baked, ec))
    return false;
  const auto rel = std::filesystem::path{path}.lexically_normal();
  if (rel.is_absolute() || (!rel.empty() && *rel.begin() == ".."))
    return false;
  const auto source = sources_.resolve(rel);
  std::filesystem::create_directories(source.parent_path(), ec);
  // A scene's source is JSON (spec/40 "Baked scenes"), rebuilt from the
  // baked file; its .meta names the scene toolchain.
  const bool is_scene = source.extension() == ".scene";
  if (is_scene) {
#ifndef GENIE_PLAYER_ONLY
    std::string error;
    try {
      const auto bytes = baked::read_file(baked);
      const std::string text = baked::document_text(baked::decode_scene(bytes.data(), bytes.size()));
      if (toolchains::save_scene_source(sources_, path, text, error))
        return true;
    } catch (const std::exception& e) {
      error = e.what();
    }
    log_error(kLogAssets, "cannot write source " + source.string() + ": " + error);
#endif // GENIE_PLAYER_ONLY
    return false;
  }
  std::filesystem::copy_file(baked, source, std::filesystem::copy_options::overwrite_existing, ec);
  if (ec) {
    log_error(kLogAssets, "cannot write source " + source.string() + ": " + ec.message());
    return false;
  }
  const auto meta = source.parent_path() / (source.stem().string() + ".meta");
  if (!std::filesystem::exists(meta, ec)) {
    std::ofstream out(meta, std::ios::trunc);
    out << "{\"toolchain\": \"copy\", \"sources\": [{\"role\": \"file\", \"path\": \""
        << source.filename().generic_string() << "\"}]}\n";
    if (!out) {
      log_error(kLogAssets, "cannot write " + meta.string());
      return false;
    }
  }
  return true;
}

asset_ptr asset_manager::find(const std::string& name, key_t klass) const {
  std::string key;
  try {
    key = resolve_or_throw(name);
  } catch (const std::runtime_error&) {
    return nullptr;
  }
  auto lk = assets_.rlock();
  auto collection_it = lk->find(klass);
  if (collection_it == lk->end())
    return nullptr;
  auto it = collection_it->second.find(key);
  return it != collection_it->second.end() ? it->second : nullptr;
}

// ── registration ──────────────────────────────────────────────────────────────

void register_asset_manager() {
  auto proto = dynamic_ptr{"__GenieAssetManager"_rkey, {}};
  proto->addMethod(
      "load"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            set_ref_result(
                result,
                "asset"_key,
                static_cast<asset_manager&>(self).load(
                    p.as<std::string>("path"_key), key_param(p, "class"_key)));
            return result;
          },
          attr<DisplayName>("load"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"path:str", "class:key"}),
          attr<Description>("Resolve a sandboxed path and return its (possibly still-loading) asset of "
                            "the given class, starting a background load if not already cached. Never "
                            "blocks. Params: \"path\" (string), \"class\" (key_t, e.g. \"TextureAsset\").")});
  proto->addMethod(
      "load_sync"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            set_ref_result(
                result,
                "asset"_key,
                static_cast<asset_manager&>(self).load_sync(
                    p.as<std::string>("path"_key), key_param(p, "class"_key)));
            return result;
          },
          attr<DisplayName>("load_sync"),
          attr<Description>("Like load(), but loads on the calling thread and returns once \"state\" has "
                            "settled (\"loaded\" or \"failed\"). Params: \"path\" (string), \"class\" "
                            "(key_t).")});
  proto->addMethod(
      "add"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            auto a = std::dynamic_pointer_cast<asset>(
                resolve_ref_param(p, "asset"_key));
            static_cast<asset_manager&>(self).add(
                p.as<std::string>("path"_key), a);
            return dynamic{};
          },
          attr<DisplayName>("add"),
          attr<Description>(
              "Register an already-built asset (e.g. an asset a client instantiated "
              "and filled over RMI) under a sandboxed lookup path, in its own class's "
              "cache. Params: \"path\" (string), \"asset\" (asset object, or its RMI "
              "object id).")});
  proto->addMethod(
      "unload"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<asset_manager&>(self).unload(
                p.as<std::string>("name"_key), key_param(p, "class"_key));
            return dynamic{};
          },
          attr<DisplayName>("unload"),
          attr<Description>(
              "Remove a previously loaded asset of the given class so subsequent find() "
              "calls for it return null. Params: \"name\" (string), \"class\" (key_t).")});
  proto->addMethod(
      "find"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            if (auto found = static_cast<asset_manager&>(self).find(
                    p.as<std::string>("name"_key), key_param(p, "class"_key)))
              set_ref_result(result, "asset"_key, found);
            return result;
          },
          attr<DisplayName>("find"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"name:str", "class:key"}),
          attr<Description>("Look up a previously requested asset of the given class by its load() path. "
                            "Params: \"name\" (string), \"class\" (key_t). Returns null if never loaded.")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Asset Manager"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Per-session async asset loader: load()/unload()/find() each independently "
                        "cache per registered asset class (texture_asset today, more kinds later), "
                        "keyed by resolved sandbox path. load() never blocks -- it returns a "
                        "\"loading\"-state asset immediately and decodes off the calling thread."));
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
