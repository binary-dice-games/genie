// MIT License © 2026 Binary Dice Games
/**
 * @file package_manager.cpp
 * @brief Implements package_manager and registers `__GeniePackageManager`.
 */
#include "src/server/package_manager.hpp"

#include "src/events/event_manager.hpp"
#include "src/logging/genie_log.hpp"
#include "src/packaging/package_archive.hpp"
#include "src/packaging/package_links.hpp"
#include "src/scripting/script_attributes.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <mutex>
#include <stdexcept>

namespace bdg::genie {

using namespace bdg::bison;

package_manager_ptr package_manager::instantiate(file_system_ptr files) {
  auto pm = std::make_shared<package_manager>(
      dynamic::instantiate("genie"_key, "__GeniePackageManager"_key), std::move(files));
  pm->self_ = pm;
  return pm;
}

package_manager::package_manager(dynamic&& base, file_system_ptr files)
    : dynamic(std::move(base)), files_(std::move(files)) {}

package_manager::~package_manager() {
#ifndef GENIE_PLAYER_ONLY
  cancel_ = true;
  if (build_thread_.joinable())
    build_thread_.join();
#endif // GENIE_PLAYER_ONLY
}

void package_manager::configure(const project& p) {
  if (!p.packaged) {
    package_lookup lookup;
    lookup.refresh(p.sources(), p.resources_dir);
    auto s = state_.wlock();
    s->lookup = std::move(lookup);
    s->assets = p.sources();
    s->resources_dir = p.resources_dir;
    s->startup_package = p.startup_package;
    if (!p.assets_dir.empty() && !p.root.empty())
      s->source = p;
    return;
  }
  auto catalog = package_catalog::read(p.catalog_file());
  if (catalog.startup_package.empty())
    throw std::runtime_error(p.catalog_file().generic_string() + ": no startup package");
  {
    auto s = state_.wlock();
    s->packaged = true;
    s->packages_dir = p.packages_dir;
    s->packages_url = p.packages_url;
    s->startup_package = catalog.startup_package;
    s->catalog = std::move(catalog);
  }
  const std::string startup = state_.rlock()->catalog->startup_package;
  acquire(kStartupHolder, {startup});
}

bool package_manager::packaged() const {
  return state_.rlock()->packaged;
}

const package_catalog* package_manager::catalog() const {
  // The catalog is set once by configure(), before the session runs.
  auto s = state_.rlock();
  return s->catalog ? &*s->catalog : nullptr;
}

std::shared_ptr<const mount_source> package_manager::open_package(const state& s, const std::string& name) const {
  const catalog_package* entry = s.catalog->find_package(name);
  if (!entry)
    throw std::runtime_error("package \"" + name + "\" is not in the catalog");
  const auto file = s.packages_dir / entry->file;
  if (!s.packages_url.empty() && !package_present(file, *entry))
    throw std::runtime_error("package \"" + name + "\" is not downloaded yet: load its scene with " +
                             "genie.scene.load_async, or call genie.packages.download(\"" + name + "\") first");
  std::error_code ec;
  const auto size = std::filesystem::file_size(file, ec);
  if (ec)
    throw std::runtime_error("package \"" + name + "\": missing file " + file.generic_string());
  if (size != entry->size)
    throw std::runtime_error("package \"" + name + "\": " + file.generic_string() +
                             " does not match the catalog (size differs; rebuild)");
  std::string error;
  auto archive = package_archive::open_file(file, &error);
  if (!archive)
    throw std::runtime_error("package \"" + name + "\": " + error);
  if (archive->format() > kPackageFormat)
    throw std::runtime_error("package \"" + name + "\" has format " + std::to_string(archive->format()) +
                             ", newer than this engine reads (" + std::to_string(kPackageFormat) + ")");
  if (archive->build_id() != entry->build_id)
    throw std::runtime_error("package \"" + name + "\" is from another build than the catalog (rebuild)");
  return archive;
}

void package_manager::acquire(const std::string& holder, const std::vector<std::string>& names) {
  // Open outside the lock (file I/O), publish under it.
  std::vector<std::shared_ptr<const mount_source>> opened;
  {
    std::vector<std::string> to_open;
    bool is_packaged = false;
    {
      auto s = state_.rlock();
      is_packaged = s->packaged;
      if (is_packaged)
        for (const auto& n : names)
          if (!s->counts.count(n) || s->counts.at(n) == 0)
            if (!files_ || !files_->find_mount(n))
              to_open.push_back(n);
    }
    if (is_packaged) {
      auto s = state_.rlock();
      for (const auto& n : to_open)
        opened.push_back(open_package(*s, n));
    }
  }
  auto s = state_.wlock();
  for (auto& src : opened)
    if (files_ && !files_->find_mount(src->name()))
      files_->mount(src);
  auto& held = s->holders[holder];
  for (const auto& n : names) {
    ++held[n];
    ++s->counts[n];
    s->pending.erase(n);
  }
}

void package_manager::release(const std::string& holder) {
  auto s = state_.wlock();
  auto it = s->holders.find(holder);
  if (it == s->holders.end())
    return;
  for (const auto& [name, n] : it->second) {
    int& c = s->counts[name];
    c -= n;
    if (c <= 0) {
      c = 0;
      s->pending.insert(name);
    }
  }
  s->holders.erase(it);
}

void package_manager::transfer(const std::string& from, const std::string& to) {
  auto s = state_.wlock();
  std::map<std::string, int> moved;
  if (auto fit = s->holders.find(from); fit != s->holders.end()) {
    moved = std::move(fit->second);
    s->holders.erase(fit);
  }
  if (auto tit = s->holders.find(to); tit != s->holders.end()) {
    for (const auto& [name, n] : tit->second) {
      int& c = s->counts[name];
      c -= n;
      if (c <= 0) {
        c = 0;
        s->pending.insert(name);
      }
    }
    s->holders.erase(tit);
  }
  if (!moved.empty())
    s->holders[to] = std::move(moved);
}

bool package_manager::release_one(const std::string& holder, const std::string& name) {
  auto s = state_.wlock();
  auto it = s->holders.find(holder);
  if (it == s->holders.end())
    return false;
  auto pit = it->second.find(name);
  if (pit == it->second.end())
    return false;
  if (--pit->second == 0)
    it->second.erase(pit);
  if (it->second.empty())
    s->holders.erase(it);
  if (--s->counts[name] <= 0) {
    s->counts[name] = 0;
    s->pending.insert(name);
  }
  return true;
}

std::vector<std::string> package_manager::scene_packages(const std::string& path) const {
  auto s = state_.rlock();
  const std::string rel = vfs::normalize(path);
  if (!s->packaged) {
    // Loose mode: the scene's own package, as the build would assign it.
    const std::string own = s->lookup ? s->lookup->find(rel) : std::string{};
    if (own.empty() || own == s->startup_package)
      return {};
    return {own};
  }
  auto it = s->catalog->scenes.find(rel);
  if (it == s->catalog->scenes.end())
    throw std::runtime_error("scene \"" + path + "\" is not in the build's catalog");
  return it->second;
}

void package_manager::acquire_scene(const std::string& holder, const std::string& path) {
  acquire(holder, scene_packages(path));
}

void package_manager::acquire_links(const std::string& holder, const std::vector<std::string>& links) {
  std::vector<std::string> names;
  {
    auto s = state_.rlock();
    if (s->packaged || !s->lookup)
      return;
    for (const auto& n : links)
      if (n != s->startup_package && s->lookup->declaration(n) &&
          std::find(names.begin(), names.end(), n) == names.end())
        names.push_back(n);
  }
  if (!names.empty())
    acquire(holder, names);
}

void package_manager::replace(const std::string& holder, const std::vector<std::string>& names) {
  const std::string staging = "replacing:" + holder;
  acquire(staging, names);
  transfer(staging, holder);
}

package_download package_manager::download(const std::string& name) {
  std::filesystem::path dir;
  std::string url;
  catalog_package entry;
  {
    auto s = state_.rlock();
    if (!s->packaged)
      return {package_download::state::ready, 0, {}};
    const catalog_package* found = s->catalog->find_package(name);
    if (!found)
      throw std::runtime_error("unknown package \"" + name + "\"");
    entry = *found;
    dir = s->packages_dir;
    url = s->packages_url;
  }
  return start_package_download(dir, url, entry);
}

package_download package_manager::download_status(const std::string& name) const {
  auto s = state_.rlock();
  if (!s->packaged)
    return {package_download::state::ready, 0, {}};
  const catalog_package* entry = s->catalog->find_package(name);
  if (!entry)
    throw std::runtime_error("unknown package \"" + name + "\"");
  return package_download_state(s->packages_dir, s->packages_url, *entry);
}

void package_manager::mount(const std::string& name) {
  {
    auto s = state_.rlock();
    if (s->packaged && !s->catalog->find_package(name))
      throw std::runtime_error("unknown package \"" + name + "\"");
    if (!s->packaged && s->lookup && !s->lookup->declaration(name))
      throw std::runtime_error("unknown package \"" + name + "\"");
  }
  acquire(kScriptHolder, {name});
}

void package_manager::unmount(const std::string& name) {
  if (!release_one(kScriptHolder, name))
    throw std::runtime_error("package \"" + name + "\" was not mounted with mount()");
}

std::vector<std::pair<std::string, int>> package_manager::mounted() const {
  auto s = state_.rlock();
  std::vector<std::pair<std::string, int>> out;
  for (const auto& [name, c] : s->counts)
    if (c > 0 || s->pending.count(name))
      out.emplace_back(name, c);
  return out;
}

int package_manager::references(const std::string& name) const {
  auto s = state_.rlock();
  auto it = s->counts.find(name);
  return it == s->counts.end() ? 0 : it->second;
}

std::vector<std::string> package_manager::pending_unmounts() const {
  auto s = state_.rlock();
  return {s->pending.begin(), s->pending.end()};
}

std::string package_manager::find_package(const std::string& path) const {
  const std::string rel = vfs::normalize(path);
  auto s = state_.rlock();
  if (s->catalog)
    return s->catalog->package_of(rel);
  if (s->lookup)
    return s->lookup->find(rel);
  return {};
}

void package_manager::process_pending() {
  auto s = state_.wlock();
  for (const auto& name : s->pending) {
    if (s->counts[name] > 0)
      continue;
    s->counts.erase(name);
    if (files_ && files_->unmount(name))
      log_info(kLogAssets, "unmounted package \"" + name + "\"");
  }
  s->pending.clear();
}

std::vector<std::string> package_manager::package_names() const {
  auto s = state_.rlock();
  std::vector<std::string> out;
  if (s->catalog)
    for (const auto& p : s->catalog->packages)
      out.push_back(p.name);
  if (s->lookup)
    for (const auto& d : s->lookup->declarations())
      out.push_back(d.name);
  std::sort(out.begin(), out.end());
  return out;
}

std::string package_manager::startup_package() const {
  return state_.rlock()->startup_package;
}

std::vector<std::string> package_manager::visible_set_of(
    const std::string& scene_path, const std::vector<std::string>& linked) const {
  return visible_set(find_package(scene_path), startup_package(), linked);
}

void package_manager::refresh_declarations() {
  source_tree assets;
  std::filesystem::path resources;
  {
    auto s = state_.rlock();
    if (s->packaged || !s->lookup)
      return;
    assets = s->assets;
    resources = s->resources_dir;
  }
  package_lookup lookup;
  lookup.refresh(assets, resources);
  state_.wlock()->lookup = std::move(lookup);
}

std::string package_manager::declaration_file(const std::string& name) const {
  auto s = state_.rlock();
  if (!s->lookup)
    return {};
  const auto* d = s->lookup->declaration(name);
  if (!d)
    return {};
  return d->dir.empty() ? d->name + kPackageMetaSuffix : d->dir + "/" + d->name + kPackageMetaSuffix;
}

std::string package_manager::missing_file_hint(const std::string& path) const {
  const std::string pkg = find_package(path);
  if (pkg.empty())
    return {};
  auto s = state_.rlock();
  if (!s->packaged)
    return "in package \"" + pkg + "\"";
  const auto it = s->counts.find(pkg);
  const bool is_mounted = it != s->counts.end() && it->second > 0;
  return "in package \"" + pkg + "\"" + (is_mounted ? "" : ", which is not mounted (link it to the scene)");
}

// ── Registration ─────────────────────────────────────────────────────────────

std::vector<std::string> package_manager::package_files(const std::string& name) const {
  std::vector<std::string> out;
  auto s = state_.rlock();
  if (s->catalog) {
    for (const auto& [path, owner] : s->catalog->files)
      if (owner == name)
        out.push_back(path);
  } else if (s->lookup) {
    out = s->lookup->files_of(name);
  }
  std::sort(out.begin(), out.end());
  return out;
}

std::optional<project> package_manager::source_project() const {
  return state_.rlock()->source;
}

// ── Play-mode rehearsal ──────────────────────────────────────────────────────

void package_manager::set_play_filter(bool on) {
  {
    auto s = state_.wlock();
    if (s->packaged)
      return;
    s->play_filter = on;
    s->reported.clear();
  }
  if (!files_)
    return;
  if (!on) {
    files_->set_filter({});
    return;
  }
  // The filter outlives nothing: the context owns both, and a reader that
  // races session teardown finds the manager gone and allows the read.
  std::weak_ptr<package_manager> weak = self_;
  files_->set_filter([weak](const std::string& rel) -> std::optional<std::string> {
    auto self = weak.lock();
    return self ? self->play_filter_check(rel) : std::nullopt;
  });
}

bool package_manager::play_filter() const {
  return state_.rlock()->play_filter;
}

std::optional<std::string> package_manager::play_filter_check(const std::string& rel) {
  if (rel.rfind("genie/", 0) == 0)
    return std::nullopt; // engine files (icons, play snapshots, thumbnails)
  std::string package;
  {
    auto s = state_.rlock();
    if (!s->play_filter || !s->lookup)
      return std::nullopt;
    package = s->lookup->find(rel);
    if (!package.empty() && (package == s->startup_package || s->counts.count(package)))
      return std::nullopt;
    if (package.empty() && (s->reported.count(rel) || !files_->exists(rel)))
      return std::nullopt; // logged before, or only looked for (an import tries several names)
    if (s->reported.count(rel)) {
      return "\"" + rel + "\" is in package \"" + package + "\", which no loaded scene links";
    }
  }
  state_.wlock()->reported.insert(rel);
  if (package.empty()) {
    log_warning(kLogAssets, "play mode: \"" + rel + "\" is not in any package: it will not ship");
    return std::nullopt;
  }
  const std::string message = "\"" + rel + "\" is in package \"" + package +
      "\", which no loaded scene links: the player would not have it mounted";
  log_error(kLogAssets, "play mode: " + message + ". Link \"" + package +
                            "\" in the scene's Inspector (Packages) to use it.");
  return message;
}

#ifndef GENIE_PLAYER_ONLY
// ── Build ────────────────────────────────────────────────────────────────────

namespace {

package_manager::player_launcher& launcher_slot() {
  static package_manager::player_launcher launcher;
  return launcher;
}

std::mutex& launcher_mutex() {
  static std::mutex m;
  return m;
}

} // namespace
#endif // GENIE_PLAYER_ONLY

void package_manager::set_event_manager(std::shared_ptr<event_manager> events) {
  *events_.wlock() = std::move(events);
}

#ifndef GENIE_PLAYER_ONLY
void package_manager::set_processor(std::filesystem::path processor) {
  *processor_.wlock() = std::move(processor);
}

void package_manager::set_player_launcher(player_launcher launcher) {
  std::lock_guard<std::mutex> lock(launcher_mutex());
  launcher_slot() = std::move(launcher);
}

void package_manager::build(bool clean, bool run) {
  std::optional<project> source;
  {
    auto s = state_.rlock();
    if (s->packaged)
      throw std::runtime_error("this is a built (packaged) project: build its source project instead");
    source = s->source;
  }
  if (!source)
    throw std::runtime_error("no source project to build (start genie with --project)");
  {
    auto b = build_.wlock();
    if (b->state == package_build_state::running)
      throw std::runtime_error("a build is already running");
    *b = build_status{};
    b->state = package_build_state::running;
    b->stage = "start";
  }
  if (build_thread_.joinable())
    build_thread_.join(); // the previous build has ended
  cancel_ = false;
  end_reported_ = false; // after the join: the previous build sets it as it ends
  build_thread_ = std::thread([this, src = std::move(*source), clean, run]() { run_build(src, clean, run); });
}

void package_manager::cancel_build() {
  if (build_.rlock()->state == package_build_state::running)
    cancel_ = true;
}

package_manager::build_status package_manager::current_build() const {
  return *build_.rlock();
}

std::optional<std::filesystem::file_time_type> package_manager::take_built_since() {
  return std::exchange(*built_since_.wlock(), std::nullopt);
}

bool package_manager::wait_build(std::chrono::milliseconds timeout) const {
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  while (build_.rlock()->state == package_build_state::running || !end_reported_) {
    if (std::chrono::steady_clock::now() >= deadline)
      return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return true;
}

void package_manager::on_build_progress(const package_build_progress& p) {
  {
    auto b = build_.wlock();
    b->progress = std::max(b->progress, p.fraction);
    b->stage = p.stage;
    b->detail = p.detail;
    b->log.insert(b->log.end(), p.lines.begin(), p.lines.end());
  }
  auto events = *events_.rlock();
  if (!events)
    return;
  auto payload = dynamic_ptr{key_t{0U}, {}};
  (*payload)["progress"_key] = p.fraction;
  (*payload)["stage"_key] = p.stage;
  (*payload)["detail"_key] = p.detail;
  std::string lines;
  for (const auto& l : p.lines)
    lines += (lines.empty() ? "" : "\n") + l;
  (*payload)["lines"_key] = lines;
  events->send("package_build_progress"_key, key_t{0U}, payload);
}

void package_manager::run_build(project source, bool clean, bool run) {
  const auto started = std::filesystem::file_time_type::clock::now();
  package_build_options o;
  o.source = source;
  o.clean = clean;
  const auto processor = *processor_.rlock();
  if (!processor.empty())
    o.bake = [this, source, processor](std::string& error) {
      return bake_project(source, processor, [this](const std::string& line) {
        package_build_progress p;
        p.stage = "bake";
        p.fraction = build_.rlock()->progress;
        p.lines = {line};
        on_build_progress(p);
      }, error);
    };
  package_build_result result;
  try {
    package_builder builder(o, [this](const package_build_progress& p) { on_build_progress(p); });
    result = builder.run(cancel_);
  } catch (const std::exception& e) {
    result.state = package_build_state::failed;
    result.error = e.what();
  }
  if (result.state == package_build_state::succeeded) {
    refresh_declarations(); // the bake may have changed the asset cache
    if (run) {
      player_launcher launcher;
      {
        std::lock_guard<std::mutex> lock(launcher_mutex());
        launcher = launcher_slot();
      }
      std::string error = "Build and Run is not available here";
      if (!launcher || !launcher(source.build_dir, error))
        log_error(kLogAssets, "build and run: " + error);
    }
  }
  // After a failed build too: files were baked before the error.
  *built_since_.wlock() = started;
  if (!result.error.empty())
    log_error(kLogAssets, "package build " + std::string(to_string(result.state)) + ": " + result.error);
  {
    auto b = build_.wlock();
    b->result = result;
    b->error = result.error;
    if (result.state == package_build_state::succeeded)
      b->progress = 1.0f;
    b->state = result.state; // before the event: its handler may start the next build
  }
  if (auto events = *events_.rlock()) {
    auto payload = dynamic_ptr{key_t{0U}, {}};
    (*payload)["state"_key] = std::string(to_string(result.state));
    (*payload)["error"_key] = result.error;
    (*payload)["packages_written"_key] = result.packages_written;
    (*payload)["packages_skipped"_key] = result.packages_skipped;
    (*payload)["files_compressed"_key] = result.files_compressed;
    (*payload)["files_reused"_key] = result.files_reused;
    (*payload)["seconds"_key] = static_cast<float>(result.seconds);
    events->send("package_build_finished"_key, key_t{0U}, payload);
  }
  end_reported_ = true;
}
#endif // GENIE_PLAYER_ONLY

void register_package_manager() {
  auto proto = dynamic_ptr{"__GeniePackageManager"_rkey, {}};
  auto name_of = [](const dynamic& p) {
    auto n = p.get_as<std::string>("name"_key, std::string{});
    if (n.empty())
      throw std::runtime_error("\"name\" is required");
    return n;
  };
  proto->addMethod("mount"_rkey,
      method{[name_of](dynamic& self, const dynamic& p) -> dynamic {
               static_cast<package_manager&>(self).mount(name_of(p));
               return dynamic{};
             },
          attr<DisplayName>("mount"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"name:str"}),
          attr<Description>("Mount a package (one more reference). Params: \"name\" (string).")});
  proto->addMethod("unmount"_rkey,
      method{[name_of](dynamic& self, const dynamic& p) -> dynamic {
               static_cast<package_manager&>(self).unmount(name_of(p));
               return dynamic{};
             },
          attr<DisplayName>("unmount"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"name:str"}),
          attr<Description>("Drop a reference taken by mount(); unmounted at zero at the next frame. "
                            "Params: \"name\" (string).")});
  // state (and progress 0..1) of one package, as JSON text.
  auto download_json = [](package_manager& pm, const std::string& name, const package_download& d) {
    const package_catalog* catalog = pm.catalog();
    const catalog_package* entry = catalog ? catalog->find_package(name) : nullptr;
    float progress = d.status == package_download::state::ready ? 1.0f : 0.0f;
    if (entry && entry->size > 0 && d.status == package_download::state::downloading)
      progress = std::min(1.0f, float(d.received) / float(entry->size));
    dynamic result;
    result["value"_key] =
        nlohmann::json{{"state", to_string(d.status)}, {"progress", progress}, {"error", d.error}}.dump();
    return result;
  };
  proto->addMethod("download"_rkey,
      method{[name_of, download_json](dynamic& self, const dynamic& p) -> dynamic {
               auto& pm = static_cast<package_manager&>(self);
               const auto name = name_of(p);
               return download_json(pm, name, pm.download(name));
             },
          attr<DisplayName>("download"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"name:str"}),
          attr<Description>("Start downloading a package from packages_url. Params: \"name\" (string). Returns "
                            "\"value\": JSON {\"state\", \"progress\", \"error\"}.")});
  proto->addMethod("download_status"_rkey,
      method{[name_of, download_json](dynamic& self, const dynamic& p) -> dynamic {
               auto& pm = static_cast<package_manager&>(self);
               const auto name = name_of(p);
               return download_json(pm, name, pm.download_status(name));
             },
          attr<DisplayName>("download_status"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"name:str"}),
          attr<Description>("Like download, without starting one. Params: \"name\" (string).")});
  proto->addMethod("mounted"_rkey,
      method{[](dynamic& self, const dynamic&) -> dynamic {
               dynamic result;
               auto list = dynamic_ptr{bdg::bison::key_t{0U}, {}};
               size_t i = 0;
               for (const auto& [name, refs] : static_cast<package_manager&>(self).mounted()) {
                 auto row = dynamic_ptr{bdg::bison::key_t{0U}, {}};
                 (*row)["name"_key] = name;
                 (*row)["references"_key] = static_cast<int32_t>(refs);
                 (*list)[bdg::bison::key_t{static_cast<hash_t>(i++)}] = row;
               }
               result["packages"_key] = list;
               return result;
             },
          attr<DisplayName>("mounted"),
          attr<Description>("Mounted packages. Returns \"packages\": array of {\"name\", \"references\"}.")});
  proto->addMethod("mounted_json"_rkey,
      method{[](dynamic& self, const dynamic&) -> dynamic {
               nlohmann::json rows = nlohmann::json::array();
               for (const auto& [name, refs] : static_cast<package_manager&>(self).mounted())
                 rows.push_back({{"name", name}, {"references", refs}});
               dynamic result;
               result["value"_key] = rows.dump();
               return result;
             },
          attr<DisplayName>("mounted_json"),
          attr<Scriptable>(),
          attr<Description>("mounted() as JSON text, for genie.packages.mounted().")});
#ifndef GENIE_PLAYER_ONLY
  proto->addMethod("build"_rkey,
      method{[](dynamic& self, const dynamic& p) -> dynamic {
               static_cast<package_manager&>(self).build(
                   p.get_as<bool>("clean"_key, false), p.get_as<bool>("run"_key, false));
               return dynamic{};
             },
          attr<DisplayName>("build"),
          attr<Description>("Start a package build of the source project (spec/36 section 6.2). Params: \"clean\" "
                            "(bool), \"run\" (bool: launch the player on success). Throws when one is running "
                            "or the project is packaged. Progress: package_build_progress / package_build_finished "
                            "events.")});
  proto->addMethod("cancel_build"_rkey,
      method{[](dynamic& self, const dynamic&) -> dynamic {
               static_cast<package_manager&>(self).cancel_build();
               return dynamic{};
             },
          attr<DisplayName>("cancel_build"),
          attr<Description>("Stop the running build; the previous build stays intact. No-op when idle.")});
  proto->addMethod("build_status"_rkey,
      method{[](dynamic& self, const dynamic& p) -> dynamic {
               const auto st = static_cast<package_manager&>(self).current_build();
               const auto since = static_cast<size_t>(std::max(0, p.get_as<int32_t>("log_since"_key, 0)));
               nlohmann::json j{{"state", to_string(st.state)}, {"progress", st.progress}, {"stage", st.stage},
                   {"detail", st.detail}, {"error", st.error}, {"log_size", st.log.size()},
                   {"packages_written", st.result.packages_written},
                   {"packages_skipped", st.result.packages_skipped},
                   {"files_compressed", st.result.files_compressed}, {"files_reused", st.result.files_reused},
                   {"seconds", st.result.seconds}};
               nlohmann::json lines = nlohmann::json::array();
               for (size_t i = since; i < st.log.size(); ++i)
                 lines.push_back(st.log[i]);
               j["log"] = lines;
               dynamic result;
               result["value"_key] = j.dump();
               return result;
             },
          attr<DisplayName>("build_status"),
          attr<Description>("The current or last build as JSON text in \"value\": state (idle/running/succeeded/"
                            "failed/cancelled), progress, stage, detail, error, counts, and the log lines from "
                            "param \"log_since\" on (log_size: the total).")});
#endif // GENIE_PLAYER_ONLY
  proto->addMethod("packaged"_rkey,
      method{[](dynamic& self, const dynamic&) -> dynamic {
               dynamic result;
               result["packaged"_key] = static_cast<package_manager&>(self).packaged();
               return result;
             },
          attr<DisplayName>("packaged"),
          attr<Description>("Whether the session reads from packages. Returns \"packaged\" (bool).")});
  proto->addMethod("find_package"_rkey,
      method{[](dynamic& self, const dynamic& p) -> dynamic {
               dynamic result;
               result["package"_key] = static_cast<package_manager&>(self).find_package(
                   p.get_as<std::string>("path"_key, std::string{}));
               return result;
             },
          attr<DisplayName>("find_package"),
          attr<Scriptable>(),
          attr<ScriptArgs>(std::vector<std::string>{"path:str"}),
          attr<Description>("The package holding a file. Params: \"path\". Returns \"package\" (empty: none).")});
  proto->addMethod("scene_packages"_rkey,
      method{[](dynamic& self, const dynamic& p) -> dynamic {
               dynamic result;
               auto list = dynamic_ptr{bdg::bison::key_t{0U}, {}};
               size_t i = 0;
               for (const auto& n : static_cast<package_manager&>(self).scene_packages(
                        p.get_as<std::string>("path"_key, std::string{})))
                 (*list)[bdg::bison::key_t{static_cast<hash_t>(i++)}] = n;
               result["packages"_key] = list;
               return result;
             },
          attr<DisplayName>("scene_packages"),
          attr<Description>("The packages a scene needs (catalog). Params: \"path\". Returns \"packages\".")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Package Manager"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("Per-session package mounting (spec/36)."));
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
