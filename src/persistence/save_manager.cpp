// MIT License © 2026 Binary Dice Games
/// @file save_manager.cpp
/// @brief Saving and loading game progress (spec/43_persistence).
#include "src/persistence/save_manager.hpp"

#include "src/config/config.hpp"
#include "src/loading/asset_dependencies.hpp"
#include "src/logging/genie_log.hpp"
#include "src/persistence/save_directory.hpp"
#include "src/persistence/save_file.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/prefab_codec.hpp"
#include "src/scene/ref_param.hpp"
#include "src/server/package_manager.hpp"

#include "src/rmi/shared/ids.hpp"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <set>
#include <stdexcept>
#include <unordered_set>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

constexpr size_t kFinishedKept = 32;
constexpr const char* kStashLayer = "__stash";
constexpr const char* kGlobalsLayer = "globals";

std::uint64_t max_file_bytes() {
  const int32_t mb =
      genie::config::get_as<int32_t>("persistence.max_file_mb", 64);
  return static_cast<std::uint64_t>(std::max(mb, 1)) * 1024u * 1024u;
}

std::string utc_now() {
  const std::time_t now =
      std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
  std::tm tm{};
#if defined(_WIN32)
  gmtime_s(&tm, &now);
#else
  gmtime_r(&now, &tm);
#endif
  char buf[32];
  std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm);
  return buf;
}

std::string readable(key_t k) {
  if (k.id == 0U)
    return {};
  return lookup_registered_key_name(k.id).value_or(std::to_string(k.id));
}

/// @brief Every object id in @p root's subtree, @p root first.
void collect_ids(object& root, std::vector<std::uint32_t>& out) {
  out.push_back(root.id().id);
  if (auto* children = root.findField<dynamic_ptr>("children"_key);
      children && *children)
    (*children)->forEach([&](key_t, const field& f) {
      if (f.is<dynamic_ptr>())
        if (auto* c = dynamic_cast<object*>(f.as<dynamic_ptr>().get()))
          collect_ids(*c, out);
    });
}

void collect_scene_ids(scene& sc, std::vector<std::uint32_t>& out) {
  sc.for_each_layer_ordered([&](key_t, layer& l) {
    l.for_each_descendant([&](object& o) { out.push_back(o.id().id); });
  });
}

/// @brief Key of the entry holding @p target in @p owner's collection field.
std::optional<key_t>
entry_key_of(dynamic& owner, key_t field_name, const dynamic* target) {
  auto* coll = owner.findField<dynamic_ptr>(field_name);
  if (!coll || !*coll)
    return std::nullopt;
  std::optional<key_t> found;
  (*coll)->forEach([&](key_t k, const field& f) {
    if (f.is<dynamic_ptr>() && f.as<dynamic_ptr>().get() == target)
      found = k;
  });
  return found;
}

/// @brief The layer registered under @p key in @p sc, or null.
layer* find_layer(scene& sc, key_t key) {
  auto* layers = sc.findField<dynamic_ptr>("layers"_key);
  if (!layers || !*layers)
    return nullptr;
  const field* f = (*layers)->findField(key);
  if (!f || !f->is<dynamic_ptr>())
    return nullptr;
  return dynamic_cast<layer*>(f->as<dynamic_ptr>().get());
}

std::optional<key_t> layer_key_of(scene& sc, const layer* l) {
  return entry_key_of(sc, "layers"_key, l);
}

/// @brief Remove @p obj from its parent or layer (as genie.scene.destroy).
void detach(object& obj) {
  auto ud = std::dynamic_pointer_cast<object_parent>(obj.getUserdata());
  layer* lyr = ud ? ud->owning_layer : nullptr;
  if (lyr != nullptr)
    lyr->remove_subtree(obj);
  if (ud && ud->parent != nullptr) {
    if (auto k = entry_key_of(*ud->parent, "children"_key, &obj))
      remove_collection_entry(*ud->parent, "children"_key, *k);
  } else if (lyr != nullptr) {
    if (auto k = entry_key_of(*lyr, "objects"_key, &obj))
      remove_collection_entry(*lyr, "objects"_key, *k);
  }
}

/// @brief Move @p source's layers into @p target, keeping the instance.
void replace_scene_content(scene& target, scene& source) {
  auto* layers = source.findField<dynamic_ptr>("layers"_key);
  target["layers"_key] =
      (layers && *layers) ? *layers : dynamic_ptr{key_t{0U}, {}};
  source["layers"_key] = dynamic_ptr{key_t{0U}, {}};
  target.refresh_layers_order();
  target.for_each_layer_ordered([](key_t key, layer& l) {
    l.link_objects();
    auto name = l.get_as<std::string>("name"_key, std::string{});
    if (!name.empty())
      register_key_name(key.id, name);
  });
  target.reindex_objects();
}

scene_ptr empty_global_scene() {
  auto sc = dynamic::instantiate<scene>("genie"_key, "Scene"_key);
  auto globals = dynamic::create_instance("genie"_key, "Layer"_key);
  register_key_name(hash(kGlobalsLayer), kGlobalsLayer);
  sc->add_layer(key_t{hash(kGlobalsLayer)}, globals);
  return sc;
}

dynamic_ptr new_instance(const char* klass) {
  dynamic_ptr d = dynamic::create_instance("genie"_key, key_t{hash(klass)});
  return d ? d : dynamic_ptr{key_t{hash(klass)}, {}};
}

/// @brief Entries of a SaveGame, in order.
std::vector<dynamic_ptr> entries_of(const dynamic& body) {
  std::vector<dynamic_ptr> out;
  const auto* list = body.findField<dynamic_ptr>("entries"_key);
  if (!list || !*list)
    return out;
  for (size_t i = 0;; ++i) {
    const field* f = (*list)->findField(key_t{static_cast<hash_t>(i)});
    if (!f || !f->is<dynamic_ptr>() || !f->as<dynamic_ptr>())
      break;
    out.push_back(f->as<dynamic_ptr>());
  }
  return out;
}

void set_entries(dynamic& body, const std::vector<dynamic_ptr>& entries) {
  dynamic_ptr list{key_t{0U}, {}};
  for (size_t i = 0; i < entries.size(); ++i)
    list[i] = entries[i];
  body["entries"_key] = list;
}

} // namespace

// ── I/O worker
// ────────────────────────────────────────────────────────────────

/// @brief One thread running file tasks in order. Tasks hold no reference to
///        the manager (the self-join hazard in spec/03_assets).
struct save_manager::io_worker {
  std::mutex mutex;
  std::condition_variable cv;
  std::deque<std::function<void()>> tasks;
  bool stop = false;
  bool running = false; ///< a task is executing
  std::thread thread;

  io_worker() {
    thread = std::thread([this] {
      for (;;) {
        std::function<void()> task;
        {
          std::unique_lock lock(mutex);
          cv.wait(lock, [this] { return stop || !tasks.empty(); });
          if (tasks.empty())
            return; // stop, and everything queued is done
          task = std::move(tasks.front());
          tasks.pop_front();
          running = true;
        }
        task();
        {
          std::lock_guard lock(mutex);
          running = false;
        }
        cv.notify_all();
      }
    });
  }

  ~io_worker() {
    {
      std::lock_guard lock(mutex);
      stop = true;
    }
    cv.notify_all();
    if (thread.joinable())
      thread.join();
  }

  void post(std::function<void()> task) {
    {
      std::lock_guard lock(mutex);
      tasks.push_back(std::move(task));
    }
    cv.notify_all();
  }

  /// Block until every queued task has run.
  void flush() {
    std::unique_lock lock(mutex);
    cv.wait(lock, [this] { return tasks.empty() && !running; });
  }
};

/// @brief Result of an I/O task, written by the worker before `done`.
struct io_result {
  std::atomic<bool> done{false};
  std::string error;
  std::uint64_t bytes = 0;
  dynamic_ptr info{nullptr};
  dynamic_ptr body{nullptr};
};

enum class request_kind { save, load, stash, unstash, reset };

struct save_manager::request {
  uint32_t id = 0;
  request_kind kind = request_kind::save;
  std::string slot; ///< slot, or stash key
  save_request save;
  load_request load;
  std::vector<std::uint32_t> stash_objects;

  std::atomic<save_state> state{save_state::queued};
  std::atomic<bool> cancel{false};
  std::shared_ptr<io_result> io;
  float capture_ms = 0.0f;

  // Restores (render thread only).
  dynamic_ptr info{nullptr};
  dynamic_ptr body{nullptr};
  uint32_t loader_request = 0;
  bool loader_started = false;
  float progress = 0.0f;
  float sent_progress = -1.0f;
  std::string error;
  std::vector<std::string> failed_assets;
  std::string target_scene; ///< scene name the restore lands in (unstash)
};

// ── construction
// ──────────────────────────────────────────────────────────────

const char* to_string(save_state state) {
  switch (state) {
    case save_state::queued:
      return "queued";
    case save_state::capturing:
      return "capturing";
    case save_state::writing:
      return "writing";
    case save_state::reading:
      return "reading";
    case save_state::loading:
      return "loading";
    case save_state::committing:
      return "committing";
    case save_state::done:
      return "done";
    case save_state::failed:
      return "failed";
    case save_state::cancelled:
      return "cancelled";
  }
  return "unknown";
}

const channel_set& save_channels() {
  static const channel_set kChannels{
      "game_save_finished"_key,
      "game_save_failed"_key,
      "game_load_progress"_key,
      "game_load_finished"_key,
      "game_load_failed"_key,
      "game_load_cancelled"_key};
  return kChannels;
}

std::filesystem::path default_save_directory(
    const std::filesystem::path& fallback) {
  const auto configured =
      genie::config::get_as<std::string>("persistence.dir", std::string{});
  return configured.empty() ? fallback : std::filesystem::path{configured};
}

save_manager_ptr save_manager::instantiate(
    scene_manager_ptr scenes,
    scene_loader_ptr loader,
    event_manager_ptr events,
    std::filesystem::path resource_dir) {
  auto self = std::make_shared<save_manager>(
      dynamic::instantiate("genie"_key, "__GenieSaveManager"_key),
      std::move(scenes),
      std::move(loader),
      std::move(events),
      std::move(resource_dir));
  self->self_ = self;
  return self;
}

save_manager::save_manager(
    dynamic&& base,
    scene_manager_ptr scenes,
    scene_loader_ptr loader,
    event_manager_ptr events,
    std::filesystem::path resource_dir)
    : dynamic(std::move(base)),
      scenes_(std::move(scenes)),
      loader_(std::move(loader)),
      events_(std::move(events)),
      resource_dir_(std::move(resource_dir)),
      dir_(default_save_directory(resource_dir_ / "genie" / "saves")),
      io_(std::make_unique<io_worker>()) {}

save_manager::~save_manager() {
  cancel_all();
  io_.reset(); // finishes queued writes, then joins
}

void save_manager::set_directory(std::filesystem::path dir) {
  std::lock_guard lock(mutex_);
  dir_ = std::move(dir);
}

void save_manager::set_ignore_root(std::filesystem::path project_root) {
  std::lock_guard lock(mutex_);
  ignore_root_ = std::move(project_root);
}

void save_manager::flush_writes() {
  io_->flush();
}

int save_manager::clear_all() {
  const std::filesystem::path dir = directory();
  std::error_code ec;
  int removed = 0;
  for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
    const auto& path = entry.path();
    const std::string name = path.filename().string();
    const bool slot =
        path.extension() == ".save" && valid_slot_name(path.stem().string());
    const bool side = name.size() > 9 &&
        (name.ends_with(".save.bak") || name.ends_with(".save.tmp"));
    if (!slot && !side)
      continue;
    std::error_code rm;
    if (std::filesystem::remove(path, rm) && slot)
      ++removed;
  }
  sync_save_storage();
  return removed;
}

std::filesystem::path save_manager::directory() const {
  std::lock_guard lock(mutex_);
  return dir_;
}

void save_manager::set_global_seed(std::string path) {
  std::lock_guard lock(mutex_);
  global_seed_ = std::move(path);
}

void save_manager::set_hooks(save_hooks hooks) {
  std::lock_guard lock(mutex_);
  hooks_ = std::move(hooks);
}

void save_manager::add_participant(
    key_t name,
    std::weak_ptr<save_participant> participant) {
  std::lock_guard lock(mutex_);
  for (auto& [n, p] : participants_) {
    if (n == name) {
      p = std::move(participant);
      return;
    }
  }
  participants_.emplace_back(name, std::move(participant));
}

double save_manager::play_time() const {
  std::lock_guard lock(mutex_);
  return play_time_.load();
}

void save_manager::add_play_time(double seconds) {
  std::lock_guard lock(mutex_);
  play_time_.store(play_time_.load() + seconds);
}

// ── requests
// ──────────────────────────────────────────────────────────────────

void save_manager::require_host() const {
  std::function<bool()> may_save;
  {
    std::lock_guard lock(mutex_);
    may_save = hooks_.may_save;
  }
  if (may_save && !may_save())
    throw std::runtime_error(
        "genie::save_manager: only the host saves and loads in a network session");
}

uint32_t save_manager::save(const save_request& sr) {
  require_host();
  if (!valid_slot_name(sr.slot))
    throw std::runtime_error(
        "genie::save_manager: invalid save slot name '" + sr.slot + "'");
  if (sr.objects.empty() && !sr.scene && !sr.globals)
    throw std::runtime_error("genie::save_manager: nothing to save");
  if (!sr.objects.empty() || sr.scene) {
    scene_ptr active = scenes_->active_scene();
    if (!active)
      throw std::runtime_error(
          "genie::save_manager: there is no active scene to save from");
    if (sr.scene && !sr.objects.empty())
      throw std::runtime_error(
          "genie::save_manager: objects are already inside the saved scene");
    std::unordered_set<std::uint32_t> roots(
        sr.objects.begin(), sr.objects.end());
    for (std::uint32_t id : sr.objects) {
      object* obj = active->find_object(key_t{static_cast<hash_t>(id)});
      if (!obj)
        throw std::runtime_error(
            "genie::save_manager: object " + std::to_string(id) +
            " is not in the active scene");
      for (auto ud =
               std::dynamic_pointer_cast<object_parent>(obj->getUserdata());
           ud && ud->parent;
           ud = std::dynamic_pointer_cast<object_parent>(
               ud->parent->getUserdata())) {
        if (roots.count(ud->parent->id().id))
          throw std::runtime_error(
              "genie::save_manager: object " + std::to_string(id) +
              " is inside another saved object");
      }
    }
  }
  std::lock_guard lock(mutex_);
  // A newer save of the same slot supersedes one not captured yet.
  for (auto& q : queue_)
    if (q->kind == request_kind::save && q->slot == sr.slot &&
        q->state.load() == save_state::queued)
      q->cancel.store(true);
  auto r = std::make_shared<request>();
  r->id = next_id_++;
  r->kind = request_kind::save;
  r->slot = sr.slot;
  r->save = sr;
  queue_.push_back(r);
  return r->id;
}

uint32_t save_manager::load(const load_request& lr) {
  require_host();
  if (!valid_slot_name(lr.slot))
    throw std::runtime_error(
        "genie::save_manager: invalid save slot name '" + lr.slot + "'");
  if (!lr.loading_scene.empty() && !scenes_->find(key_t{lr.loading_scene}))
    throw std::runtime_error(
        "genie::save_manager: loading scene is not loaded: " +
        lr.loading_scene);
  std::vector<uint32_t> loader_jobs;
  uint32_t id = 0;
  {
    std::lock_guard lock(mutex_);
    auto r = std::make_shared<request>();
    r->id = id = next_id_++;
    r->kind = request_kind::load;
    r->slot = lr.slot;
    r->load = lr;
    // One load at a time: a new one cancels unfinished ones.
    for (auto& q : queue_)
      if (q->kind == request_kind::load || q->kind == request_kind::unstash)
        q->cancel.store(true);
    for (auto& a : active_)
      if (a->kind == request_kind::load || a->kind == request_kind::unstash) {
        a->cancel.store(true);
        if (a->loader_started)
          loader_jobs.push_back(a->loader_request);
      }
    queue_.push_back(r);
  }
  // Outside the lock: the loader calls back into commit() under its own.
  if (loader_)
    for (uint32_t job : loader_jobs)
      loader_->cancel(job);
  return id;
}

void save_manager::cancel(uint32_t id) {
  std::vector<uint32_t> loader_jobs;
  {
    std::lock_guard lock(mutex_);
    for (auto& q : queue_)
      if (q->id == id)
        q->cancel.store(true);
    for (auto& a : active_) {
      if (a->id != id || a->kind == request_kind::save)
        continue; // a captured save still finishes writing
      a->cancel.store(true);
      if (a->loader_started)
        loader_jobs.push_back(a->loader_request);
    }
  }
  // Outside the lock: the loader calls back into commit() under its own.
  if (loader_)
    for (uint32_t job : loader_jobs)
      loader_->cancel(job);
}

void save_manager::cancel_all() {
  std::lock_guard lock(mutex_);
  std::vector<uint32_t> ids;
  for (auto& q : queue_)
    ids.push_back(q->id);
  for (auto& a : active_)
    ids.push_back(a->id);
  for (uint32_t id : ids)
    cancel(id);
}

save_status save_manager::status(uint32_t id) const {
  std::lock_guard lock(mutex_);
  auto snapshot = [](const request& r) {
    save_status out;
    out.state = r.state.load();
    if (out.state == save_state::queued && r.cancel.load())
      out.state = save_state::cancelled; // dropped at the next pump()
    out.progress = r.state.load() == save_state::done ? 1.0f : r.progress;
    out.slot = r.slot;
    out.error = r.error;
    out.load = r.kind == request_kind::load || r.kind == request_kind::unstash;
    out.failed_assets = r.failed_assets;
    return out;
  };
  for (const auto* list : {&active_, &finished_})
    for (const auto& r : *list)
      if (r->id == id)
        return snapshot(*r);
  for (const auto& r : queue_)
    if (r->id == id)
      return snapshot(*r);
  throw std::runtime_error("genie::save_manager: unknown request");
}

bool save_manager::busy() const {
  std::lock_guard lock(mutex_);
  return !queue_.empty() || !active_.empty() || reset_pending_;
}

// ── slots
// ─────────────────────────────────────────────────────────────────────

std::vector<dynamic_ptr> save_manager::list() const {
  const std::filesystem::path dir = directory();
  std::vector<dynamic_ptr> out;
  std::error_code ec;
  if (!std::filesystem::is_directory(dir, ec))
    return out;
  for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
    if (!entry.is_regular_file() || entry.path().extension() != ".save")
      continue;
    const std::string slot = entry.path().stem().string();
    if (!valid_slot_name(slot))
      continue;
    dynamic_ptr row;
    try {
      auto contents =
          read_save_file(entry.path(), /*info_only=*/true, max_file_bytes());
      row = contents.info;
      (*row)["size"_key] = static_cast<int32_t>(contents.size);
    } catch (const std::exception& e) {
      row = new_instance("SaveInfo");
      (*row)["error"_key] = std::string{e.what()};
    }
    (*row)["slot"_key] = slot;
    out.push_back(row);
  }
  std::sort(
      out.begin(), out.end(), [](const dynamic_ptr& a, const dynamic_ptr& b) {
        const auto ca = a->get_as<std::string>("created"_key, std::string{});
        const auto cb = b->get_as<std::string>("created"_key, std::string{});
        if (ca != cb)
          return ca > cb;
        return a->get_as<std::string>("slot"_key, std::string{}) <
            b->get_as<std::string>("slot"_key, std::string{});
      });
  return out;
}

dynamic_ptr save_manager::info(const std::string& slot) const {
  auto contents = read_save_file(
      slot_file(directory(), slot), /*info_only=*/true, max_file_bytes());
  (*contents.info)["slot"_key] = slot;
  (*contents.info)["size"_key] = static_cast<int32_t>(contents.size);
  return contents.info;
}

bool save_manager::exists(const std::string& slot) const {
  std::error_code ec;
  return std::filesystem::is_regular_file(slot_file(directory(), slot), ec);
}

void save_manager::remove(const std::string& slot) {
  const auto file = slot_file(directory(), slot);
  std::error_code ec;
  std::filesystem::remove(file, ec);
  auto bak = file;
  bak += ".bak";
  std::filesystem::remove(bak, ec);
  sync_save_storage();
}

// ── global tree and stash
// ─────────────────────────────────────────────────────

void save_manager::reset_globals() {
  std::lock_guard lock(mutex_);
  reset_pending_ = true;
}

void save_manager::reset_globals_now() {
  std::lock_guard lock(mutex_);
  reset_pending_ = false;
  reseed();
}

void save_manager::reseed() {
  scene_ptr seeded;
  if (!global_seed_.empty()) {
    try {
      seeded = scene::load(global_seed_, resource_dir_);
    } catch (const std::exception& e) {
      log_error(
          kLogScene,
          "cannot seed the global tree from " + global_seed_ + ": " + e.what());
    }
  }
  if (!seeded)
    seeded = empty_global_scene();
  if (scene_ptr global = scenes_->global_scene()) {
    if (hooks_.globals_replaced)
      hooks_.globals_replaced();
    replace_scene_content(*global, *seeded);
  } else {
    scenes_->set_global_scene(seeded);
  }
  play_time_.store(0.0);
}

namespace {

layer* stash_layer(scene& global, bool create) {
  const key_t key{hash(kStashLayer)};
  if (layer* l = find_layer(global, key))
    return l;
  if (!create)
    return nullptr;
  register_key_name(key.id, kStashLayer);
  auto l = dynamic::create_instance("genie"_key, "Layer"_key);
  (*l)["order"_key] = int32_t{1 << 30}; // after every other global layer
  (*l)["visible"_key] = false;
  global.add_layer(key, l);
  return find_layer(global, key);
}

object* stash_object(scene& global, const std::string& key) {
  layer* l = stash_layer(global, false);
  if (!l)
    return nullptr;
  auto* objs = l->findField<dynamic_ptr>("objects"_key);
  if (!objs || !*objs)
    return nullptr;
  const field* f = (*objs)->findField(key_t{key});
  return f && f->is<dynamic_ptr>()
      ? dynamic_cast<object*>(f->as<dynamic_ptr>().get())
      : nullptr;
}

} // namespace

void save_manager::stash(
    const std::string& key,
    const std::vector<std::uint32_t>& objects) {
  if (!valid_slot_name(key))
    throw std::runtime_error(
        "genie::save_manager: invalid stash key '" + key + "'");
  if (objects.empty())
    throw std::runtime_error("genie::save_manager: stash() needs objects");
  std::lock_guard lock(mutex_);
  auto r = std::make_shared<request>();
  r->id = next_id_++;
  r->kind = request_kind::stash;
  r->slot = key;
  r->stash_objects = objects;
  queue_.push_back(r);
}

uint32_t save_manager::unstash(const std::string& key) {
  if (!has_stash(key))
    throw std::runtime_error(
        "genie::save_manager: no stash named '" + key + "'");
  std::lock_guard lock(mutex_);
  auto r = std::make_shared<request>();
  r->id = next_id_++;
  r->kind = request_kind::unstash;
  r->slot = key;
  queue_.push_back(r);
  return r->id;
}

bool save_manager::has_stash(const std::string& key) const {
  if (!valid_slot_name(key))
    return false;
  std::lock_guard lock(mutex_);
  // A stash queued but not captured yet counts: unstash() runs after it.
  for (const auto& q : queue_)
    if (q->kind == request_kind::stash && q->slot == key && !q->cancel.load())
      return true;
  scene_ptr global = scenes_->global_scene();
  return global && stash_object(*global, key) != nullptr;
}

void save_manager::clear_stash(const std::string& key) {
  std::lock_guard lock(mutex_);
  for (auto& q : queue_)
    if (q->kind == request_kind::stash && (key.empty() || q->slot == key))
      q->cancel.store(true);
  scene_ptr global = scenes_->global_scene();
  if (!global)
    return;
  layer* l = stash_layer(*global, false);
  if (!l)
    return;
  if (key.empty()) {
    (*l)["objects"_key] = dynamic_ptr{key_t{0U}, {}};
    l->link_objects();
  } else if (object* o = stash_object(*global, key)) {
    detach(*o);
  }
  global->reindex_objects();
}

// ── capture
// ───────────────────────────────────────────────────────────────────

namespace {

/// @brief A SaveEntry copying @p obj (in @p sc, registered as @p scene_name).
dynamic_ptr
subtree_entry(scene& sc, const std::string& scene_name, object& obj) {
  auto ud = std::dynamic_pointer_cast<object_parent>(obj.getUserdata());
  layer* lyr = ud ? ud->owning_layer : nullptr;
  if (!lyr)
    throw std::runtime_error(
        "object " + std::to_string(obj.id().id) +
        " is not linked into a layer");
  const auto layer_key = layer_key_of(sc, lyr);
  if (!layer_key)
    throw std::runtime_error(
        "object " + std::to_string(obj.id().id) +
        " is in a layer of another scene");
  std::optional<key_t> slot_key = ud->parent
      ? entry_key_of(*ud->parent, "children"_key, &obj)
      : entry_key_of(*lyr, "objects"_key, &obj);
  if (!slot_key)
    throw std::runtime_error(
        "object " + std::to_string(obj.id().id) +
        " is not in its parent's collection");
  dynamic_ptr e = new_instance("SaveEntry");
  (*e)["kind"_key] = "Subtree"_key;
  (*e)["scene_name"_key] = scene_name;
  (*e)["scene_path"_key] = sc.source_path();
  (*e)["layer"_key] = *layer_key;
  (*e)["parent_id"_key] = ud->parent ? ud->parent->id() : key_t{0U};
  (*e)["slot_key"_key] = *slot_key;
  (*e)["object_id"_key] = obj.id();
  (*e)["payload"_key] = obj.clone_ptr();
  return e;
}

dynamic_ptr
scene_entry(const char* kind, const std::string& scene_name, scene& sc) {
  dynamic_ptr e = new_instance("SaveEntry");
  (*e)["kind"_key] = key_t{hash(kind)};
  (*e)["scene_name"_key] = scene_name;
  (*e)["scene_path"_key] = sc.source_path();
  (*e)["payload"_key] = sc.clone_ptr();
  return e;
}

} // namespace

dynamic_ptr save_manager::make_info(const save_request& sr) const {
  dynamic_ptr info = new_instance("SaveInfo");
  (*info)["format"_key] = static_cast<int32_t>(kSaveFormat);
  (*info)["game_version"_key] = genie::config::get_as<std::string>(
      "persistence.game_version", std::string{});
  (*info)["project"_key] =
      genie::config::get_as<std::string>("persistence.project", std::string{});
  (*info)["created"_key] = utc_now();
  (*info)["play_time"_key] = static_cast<float>(play_time_.load());
  const key_t active = scenes_->active();
  scene_ptr sc = scenes_->active_scene();
  (*info)["active_scene"_key] = readable(active);
  (*info)["active_scene_path"_key] = sc ? sc->source_path() : std::string{};
  (*info)["meta"_key] =
      sr.meta ? sr.meta->clone_ptr() : dynamic_ptr{key_t{0U}, {}};
  return info;
}

void save_manager::capture(request& r) {
  r.state.store(save_state::capturing);
  const auto start = std::chrono::steady_clock::now();
  const save_request& sr = r.save;
  scene_ptr active = scenes_->active_scene();
  const std::string active_name = readable(scenes_->active());
  scene_ptr global = scenes_->global_scene();

  std::vector<std::uint32_t> ids;
  if (sr.globals && global)
    collect_scene_ids(*global, ids);
  if (sr.scene && active)
    collect_scene_ids(*active, ids);
  for (std::uint32_t id : sr.objects)
    if (object* o = active ? active->find_object(key_t{static_cast<hash_t>(id)})
                           : nullptr)
      collect_ids(*o, ids);
  if (hooks_.before_capture)
    hooks_.before_capture(ids);

  std::vector<dynamic_ptr> entries;
  if (sr.globals && global)
    entries.push_back(
        scene_entry("Globals", scene_manager::kGlobalName, *global));
  if (sr.scene) {
    if (!active)
      throw std::runtime_error("there is no active scene");
    entries.push_back(scene_entry("Scene", active_name, *active));
  }
  for (std::uint32_t id : sr.objects) {
    object* o =
        active ? active->find_object(key_t{static_cast<hash_t>(id)}) : nullptr;
    if (!o)
      throw std::runtime_error(
          "object " + std::to_string(id) + " no longer exists");
    entries.push_back(subtree_entry(*active, active_name, *o));
  }
  dynamic_ptr body = new_instance("SaveGame");
  set_entries(*body, entries);
  dynamic_ptr parts{key_t{0U}, {}};
  for (auto& [name, weak] : participants_)
    if (auto p = weak.lock())
      if (dynamic_ptr data = p->capture())
        (*parts)[name] = data;
  (*parts)["__play_time"_key] = static_cast<float>(play_time_.load());
  (*body)["participants"_key] = parts;
  dynamic_ptr info = make_info(sr);

  const std::chrono::duration<float, std::milli> spent =
      std::chrono::steady_clock::now() - start;
  r.capture_ms = spent.count();
  r.state.store(save_state::writing);
  auto result = std::make_shared<io_result>();
  r.io = result;
  const std::filesystem::path file = slot_file(dir_, r.slot);
  const bool keep_backup =
      genie::config::get_as<bool>("persistence.keep_backup", true);
  std::filesystem::path ignore_root = std::exchange(ignore_root_, {});
  io_->post([result, file, info, body, keep_backup, ignore_root] {
    try {
      if (!ignore_root.empty())
        ignore_project_local_dir(ignore_root);
      result->bytes = write_save_file(file, *info, *body, keep_backup);
      sync_save_storage();
    } catch (const std::exception& e) {
      result->error = e.what();
    }
    result->done.store(true);
  });
}

void save_manager::capture_stash(request& r) {
  scene_ptr active = scenes_->active_scene();
  scene_ptr global = scenes_->global_scene();
  if (!active || !global)
    throw std::runtime_error("stash() needs an active scene");
  const std::string active_name = readable(scenes_->active());
  std::vector<std::uint32_t> ids;
  for (std::uint32_t id : r.stash_objects)
    if (object* o = active->find_object(key_t{static_cast<hash_t>(id)}))
      collect_ids(*o, ids);
  if (hooks_.before_capture)
    hooks_.before_capture(ids);
  std::vector<dynamic_ptr> entries;
  for (std::uint32_t id : r.stash_objects) {
    object* o = active->find_object(key_t{static_cast<hash_t>(id)});
    if (!o)
      throw std::runtime_error(
          "object " + std::to_string(id) + " is not in the active scene");
    entries.push_back(subtree_entry(*active, active_name, *o));
  }
  // The stash object holds its entries in a field no scene walker reads, so
  // stashed content is never simulated, drawn or scripted.
  auto holder = object::create(r.slot);
  set_entries(*holder, entries);
  layer* l = stash_layer(*global, true);
  register_key_name(hash(r.slot.c_str()), r.slot);
  if (object* old = stash_object(*global, r.slot))
    detach(*old);
  l->add_object(
      key_t{r.slot}, dynamic_ptr{std::static_pointer_cast<dynamic>(holder)});
  global->reindex_objects();
}

// ── restore
// ───────────────────────────────────────────────────────────────────

void save_manager::start_restore(request& r) {
  dynamic& info = *r.info;
  dynamic& body = *r.body;
  const auto entries = entries_of(body);
  bool has_scene_entry = false;
  for (const auto& e : entries)
    if (e->get_as<key_t>("kind"_key, key_t{0U}) == "Scene"_key)
      has_scene_entry = true;
  const std::string saved_active =
      info.get_as<std::string>("active_scene"_key, std::string{});
  const std::string saved_path =
      info.get_as<std::string>("active_scene_path"_key, std::string{});
  bool needs_scene = false;
  if (!has_scene_entry && !saved_active.empty() && !saved_path.empty()) {
    scene_ptr current = scenes_->find(key_t{saved_active});
    needs_scene =
        r.load.reload_scene || !current || current->source_path() != saved_path;
  }
  scene_load_request lr;
  lr.name = saved_active.empty() ? std::string{"__restore"} : saved_active;
  lr.path = needs_scene ? saved_path : std::string{};
  lr.loading_scene = r.load.loading_scene;
  lr.preload = r.load.preload;
  if (lr.loading_scene == lr.name)
    lr.loading_scene.clear();
  const std::filesystem::path resource_dir = resource_dir_;
  dynamic_ptr body_ptr = r.body;
  lr.produce = [body_ptr, needs_scene, saved_path, resource_dir](
                   std::vector<asset_dependency>& extra) {
    scene_ptr loaded;
    if (needs_scene)
      loaded = scene::load(saved_path, resource_dir);
    for (const auto& e : entries_of(*body_ptr)) {
      const auto* payload = e->findField<dynamic_ptr>("payload"_key);
      if (!payload || !*payload)
        continue;
      if (auto* sc = dynamic_cast<scene*>(payload->get())) {
        if (e->get_as<key_t>("kind"_key, key_t{0U}) == "Scene"_key)
          for (const auto& dep : collect_scene_dependencies(*sc))
            extra.push_back(dep);
      } else if (auto* obj = dynamic_cast<object*>(payload->get())) {
        collect_object_dependencies(*obj, extra);
      }
    }
    return loaded;
  };
  std::weak_ptr<save_manager> weak = self_;
  const uint32_t id = r.id;
  lr.commit = [weak, id](scene_ptr loaded, const std::string& holder) {
    auto self = weak.lock();
    if (!self)
      throw std::runtime_error("the save manager is gone");
    std::lock_guard lock(self->mutex_);
    for (auto& a : self->active_)
      if (a->id == id) {
        self->commit(*a, std::move(loaded), holder);
        return;
      }
    throw std::runtime_error("the load request is gone");
  };
  r.loader_request = loader_->load_async(lr);
  r.loader_started = true;
  r.state.store(save_state::loading);
}

void save_manager::commit(
    request& r,
    scene_ptr loaded,
    const std::string& holder) {
  if (r.cancel.load())
    throw std::runtime_error("cancelled");
  r.state.store(save_state::committing);
  dynamic& info = *r.info;
  dynamic& body = *r.body;
  const std::string saved_active = r.target_scene.empty()
      ? info.get_as<std::string>("active_scene"_key, std::string{})
      : r.target_scene;
  const auto entries = entries_of(body);
  scene_ptr global = scenes_->global_scene();

  // 1. Validate everything before changing anything (DESIGN goal 3).
  struct planned {
    dynamic_ptr entry{nullptr};
    key_t kind;
    scene_ptr target;
    dynamic_ptr payload{nullptr};
  };
  std::vector<planned> plan;
  for (const auto& e : entries) {
    planned p;
    p.entry = e;
    p.kind = e->get_as<key_t>("kind"_key, key_t{0U});
    const auto* payload = e->findField<dynamic_ptr>("payload"_key);
    p.payload = payload ? *payload : dynamic_ptr{nullptr};
    if (!p.payload)
      throw std::runtime_error("a save entry has no content");
    std::string name = e->get_as<std::string>("scene_name"_key, std::string{});
    if (p.kind == "Globals"_key) {
      if (!dynamic_cast<scene*>(p.payload.get()))
        throw std::runtime_error("the global tree entry does not hold a Scene");
      p.target = global;
    } else if (p.kind == "Scene"_key) {
      if (!dynamic_cast<scene*>(p.payload.get()))
        throw std::runtime_error("a scene entry does not hold a Scene");
      if (name.empty() || name == scene_manager::kGlobalName)
        throw std::runtime_error("a scene entry has no usable scene name");
    } else if (p.kind == "Subtree"_key) {
      if (!dynamic_cast<object*>(p.payload.get()))
        throw std::runtime_error("an object entry does not hold an Object");
      if (!r.target_scene.empty())
        name = r.target_scene;
      if (name == scene_manager::kGlobalName)
        p.target = global;
      else if (loaded && name == saved_active)
        p.target = loaded;
      else
        p.target = scenes_->find(key_t{name});
      if (!p.target)
        throw std::runtime_error(
            "scene '" + name + "' of a saved object is not loaded");
      if (!find_layer(*p.target, e->get_as<key_t>("layer"_key, key_t{0U})))
        throw std::runtime_error(
            "a layer of saved object '" +
            p.payload->get_as<std::string>("name"_key) +
            "' is missing from scene '" + name + "'");
    } else {
      throw std::runtime_error("unknown save entry kind");
    }
    plan.push_back(std::move(p));
  }

  // 2. Apply.
  std::vector<std::uint32_t> restored;
  for (auto& p : plan) {
    if (p.kind == "Globals"_key && global) {
      auto& payload = static_cast<scene&>(*p.payload);
      if (hooks_.globals_replaced)
        hooks_.globals_replaced();
      replace_scene_content(*global, payload);
      collect_scene_ids(*global, restored);
    }
  }
  for (auto& p : plan) {
    if (p.kind != "Scene"_key)
      continue;
    auto sc = std::dynamic_pointer_cast<scene>(p.payload);
    sc->for_each_layer_ordered([](key_t key, layer& l) {
      l.link_objects();
      auto n = l.get_as<std::string>("name"_key, std::string{});
      if (!n.empty())
        register_key_name(key.id, n);
    });
    sc->reindex_objects();
    sc->set_source_path(
        p.entry->get_as<std::string>("scene_path"_key, std::string{}));
    const std::string name =
        p.entry->get_as<std::string>("scene_name"_key, std::string{});
    register_key_name(hash(name.c_str()), name);
    scenes_->publish_restored(key_t{name}, sc, holder);
    collect_scene_ids(*sc, restored);
  }
  if (loaded) {
    register_key_name(hash(saved_active.c_str()), saved_active);
    scenes_->publish_loaded(key_t{saved_active}, loaded, holder);
  }
  for (auto& p : plan) {
    if (p.kind != "Subtree"_key)
      continue;
    scene& target = *p.target;
    auto& obj = static_cast<object&>(*p.payload);
    const key_t object_id = p.entry->get_as<key_t>("object_id"_key, obj.id());
    if (object* existing = target.find_object(object_id)) {
      std::vector<std::uint32_t> gone;
      collect_ids(*existing, gone);
      if (hooks_.release_objects)
        hooks_.release_objects(gone);
      detach(*existing);
      target.reindex_objects();
    }
    // Ids stay; one already used elsewhere in the scene gets a fresh id.
    std::vector<object*> payload_objects;
    std::function<void(object&)> walk = [&](object& o) {
      payload_objects.push_back(&o);
      if (auto* children = o.findField<dynamic_ptr>("children"_key);
          children && *children)
        (*children)->forEach([&](key_t, const field& f) {
          if (f.is<dynamic_ptr>())
            if (auto* c = dynamic_cast<object*>(f.as<dynamic_ptr>().get()))
              walk(*c);
        });
    };
    walk(obj);
    for (object* o : payload_objects) {
      if (o->id().id != 0U && target.find_object(o->id())) {
        log_warning(
            kLogScene,
            "restored object '" + o->get_as<std::string>("name"_key) +
                "' got a new id: its id is used by another object");
        (*o)["id"_key] = bison::rmi::shared::generate_id();
      }
    }
    layer* lyr =
        find_layer(target, p.entry->get_as<key_t>("layer"_key, key_t{0U}));
    const key_t parent_id = p.entry->get_as<key_t>("parent_id"_key, key_t{0U});
    const key_t slot_key = p.entry->get_as<key_t>("slot_key"_key, key_t{0U});
    object* parent =
        parent_id.id != 0U ? target.find_object(parent_id) : nullptr;
    if (parent) {
      parent->add_child(slot_key, p.payload);
      auto ud = std::dynamic_pointer_cast<object_parent>(parent->getUserdata());
      if (ud && ud->owning_layer) {
        ud->owning_layer->link_objects();
        ud->owning_layer->mark_dirty(obj);
      }
    } else {
      lyr->add_object(slot_key, p.payload);
      lyr->mark_dirty(obj);
    }
    relink_component_owners(obj);
    target.reindex_objects();
    for (object* o : payload_objects)
      restored.push_back(o->id().id);
  }

  // 3. Participants and the active scene.
  const auto* parts = body.findField<dynamic_ptr>("participants"_key);
  if (r.kind == request_kind::load) {
    for (auto& [name, weak] : participants_) {
      if (auto p = weak.lock()) {
        const field* f =
            (parts && *parts) ? (*parts)->findField(name) : nullptr;
        p->restore(
            f && f->is<dynamic_ptr>() ? f->as<dynamic_ptr>()
                                      : dynamic_ptr{nullptr});
      }
    }
    if (parts && *parts)
      play_time_.store((*parts)->get_as<float>("__play_time"_key, 0.0f));
    if (!saved_active.empty() && saved_active != scene_manager::kGlobalName &&
        scenes_->find(key_t{saved_active}) &&
        scenes_->active() != key_t{saved_active})
      scenes_->set_active(key_t{saved_active});
  }
  if (hooks_.restored_objects)
    hooks_.restored_objects(restored);
}

// ── frame
// ─────────────────────────────────────────────────────────────────────

void save_manager::send(const request& r, key_t channel, dynamic_ptr params) {
  if (!events_)
    return;
  (*params)["request"_key] = static_cast<int32_t>(r.id);
  (*params)["slot"_key] = r.slot;
  register_key_name(hash(r.slot.c_str()), r.slot);
  events_->send(channel, key_t{r.slot}, std::move(params));
}

void save_manager::finish(request& r, save_state state) {
  r.state.store(state);
  const bool is_load =
      r.kind == request_kind::load || r.kind == request_kind::unstash;
  dynamic_ptr params{key_t{0U}, {}};
  if (r.kind == request_kind::save) {
    if (state == save_state::done) {
      (*params)["capture_ms"_key] = r.capture_ms;
      (*params)["bytes"_key] = static_cast<int32_t>(r.io ? r.io->bytes : 0);
      send(r, "game_save_finished"_key, params);
    } else if (state == save_state::failed) {
      log_error(kLogScene, "saving slot '" + r.slot + "' failed: " + r.error);
      (*params)["error"_key] = r.error;
      send(r, "game_save_failed"_key, params);
    }
  } else if (is_load) {
    if (state == save_state::done) {
      dynamic_ptr failed{key_t{0U}, {}};
      for (size_t i = 0; i < r.failed_assets.size(); ++i)
        failed[i] = r.failed_assets[i];
      (*params)["failed_assets"_key] = failed;
      send(r, "game_load_finished"_key, params);
    } else if (state == save_state::failed) {
      log_error(kLogScene, "loading slot '" + r.slot + "' failed: " + r.error);
      (*params)["error"_key] = r.error;
      send(r, "game_load_failed"_key, params);
    } else if (state == save_state::cancelled) {
      send(r, "game_load_cancelled"_key, params);
    }
  }
}

bool save_manager::pump(bool simulating) {
  bool busy_now = false;
  {
    std::lock_guard lock(mutex_);
    const auto now = std::chrono::steady_clock::now();
    if (simulating && has_last_pump_) {
      const std::chrono::duration<double> dt = now - last_pump_;
      play_time_.store(play_time_.load() + std::min(dt.count(), 0.25));
    }
    last_pump_ = now;
    has_last_pump_ = true;
    if (reset_pending_) {
      reset_pending_ = false;
      reseed();
    }
    // The queue, in request order. A load holds it until it is committed.
    while (!queue_.empty()) {
      auto r = queue_.front();
      if (r->cancel.load()) {
        queue_.pop_front();
        finish(*r, save_state::cancelled);
        finished_.push_back(r);
        continue;
      }
      if (r->kind == request_kind::save) {
        queue_.pop_front();
        try {
          capture(*r);
          active_.push_back(r);
        } catch (const std::exception& e) {
          r->error = e.what();
          finish(*r, save_state::failed);
          finished_.push_back(r);
        }
        continue;
      }
      if (r->kind == request_kind::stash) {
        queue_.pop_front();
        try {
          capture_stash(*r);
          r->state.store(save_state::done);
        } catch (const std::exception& e) {
          r->error = e.what();
          r->state.store(save_state::failed);
          log_error(kLogScene, "stash '" + r->slot + "' failed: " + r->error);
        }
        finished_.push_back(r);
        continue;
      }
      // load / unstash
      if (r->state.load() == save_state::queued) {
        if (r->kind == request_kind::load) {
          r->state.store(save_state::reading);
          auto result = std::make_shared<io_result>();
          r->io = result;
          const auto file = slot_file(dir_, r->slot);
          const std::uint64_t max_bytes = max_file_bytes();
          io_->post([result, file, max_bytes] {
            try {
              auto contents =
                  read_save_file(file, /*info_only=*/false, max_bytes);
              result->info = contents.info;
              result->body = contents.body;
              result->bytes = contents.size;
            } catch (const std::exception& e) {
              result->error = e.what();
            }
            result->done.store(true);
          });
        } else {
          // Unstash: the entries are copied now, applied like a load.
          scene_ptr global = scenes_->global_scene();
          object* holder = global ? stash_object(*global, r->slot) : nullptr;
          if (!holder) {
            queue_.pop_front();
            r->error = "no stash named '" + r->slot + "'";
            finish(*r, save_state::failed);
            finished_.push_back(r);
            continue;
          }
          std::vector<dynamic_ptr> copies;
          for (const auto& e : entries_of(*holder))
            copies.push_back(e->clone_ptr());
          r->body = new_instance("SaveGame");
          set_entries(*r->body, copies);
          r->info = new_instance("SaveInfo");
          r->target_scene = readable(scenes_->active());
          (*r->info)["active_scene"_key] = r->target_scene;
          try {
            if (r->target_scene.empty())
              throw std::runtime_error("unstash() needs an active scene");
            start_restore(*r);
          } catch (const std::exception& e) {
            queue_.pop_front();
            r->error = e.what();
            finish(*r, save_state::failed);
            finished_.push_back(r);
            continue;
          }
          queue_.pop_front();
          active_.push_back(r);
        }
        break;
      }
      if (r->state.load() == save_state::reading && r->io &&
          r->io->done.load()) {
        queue_.pop_front();
        if (!r->io->error.empty()) {
          r->error = r->io->error;
          finish(*r, save_state::failed);
          finished_.push_back(r);
          continue;
        }
        r->info = r->io->info;
        r->body = r->io->body;
        try {
          start_restore(*r);
          active_.push_back(r);
        } catch (const std::exception& e) {
          r->error = e.what();
          finish(*r, save_state::failed);
          finished_.push_back(r);
          continue;
        }
      }
      break;
    }

    // Writes and restores in flight.
    for (auto it = active_.begin(); it != active_.end();) {
      auto r = *it;
      bool over = false;
      if (r->kind == request_kind::save) {
        if (r->io && r->io->done.load()) {
          r->error = r->io->error;
          finish(*r, r->error.empty() ? save_state::done : save_state::failed);
          over = true;
        }
      } else if (r->loader_started) {
        scene_load_status st;
        try {
          st = loader_->status(r->loader_request);
        } catch (const std::exception&) {
          st.state = scene_load_state::failed;
          st.error = "the restore job was lost";
        }
        r->progress = std::max(r->progress, st.progress);
        if (st.state == scene_load_state::done) {
          r->failed_assets = st.failed_assets;
          finish(*r, save_state::done);
          over = true;
        } else if (st.state == scene_load_state::failed) {
          r->error = st.error;
          finish(*r, save_state::failed);
          over = true;
        } else if (st.state == scene_load_state::cancelled) {
          finish(*r, save_state::cancelled);
          over = true;
        } else if (r->progress != r->sent_progress && !r->cancel.load()) {
          r->sent_progress = r->progress;
          dynamic_ptr params{key_t{0U}, {}};
          (*params)["progress"_key] = r->progress;
          (*params)["stage"_key] = std::string{to_string(st.state)};
          send(*r, "game_load_progress"_key, params);
        }
      }
      if (over) {
        it = active_.erase(it);
        finished_.push_back(r);
      } else {
        ++it;
      }
    }
    while (finished_.size() > kFinishedKept)
      finished_.erase(finished_.begin());
    busy_now = !queue_.empty() || !active_.empty();
  }
  if (events_)
    events_->dispatch(save_channels());
  return busy_now;
}

void save_manager::save_now(const save_request& sr) {
  const uint32_t id = save(sr);
  std::shared_ptr<request> r;
  {
    std::lock_guard lock(mutex_);
    for (auto it = queue_.begin(); it != queue_.end(); ++it)
      if ((*it)->id == id) {
        r = *it;
        queue_.erase(it);
        break;
      }
  }
  if (!r)
    throw std::runtime_error("genie::save_manager: save request vanished");
  std::lock_guard lock(mutex_);
  r->state.store(save_state::capturing);
  // capture() posts the write; wait for it here.
  capture(*r);
  while (!r->io->done.load())
    std::this_thread::yield();
  r->error = r->io->error;
  finish(*r, r->error.empty() ? save_state::done : save_state::failed);
  finished_.push_back(r);
  if (!r->error.empty())
    throw std::runtime_error("genie::save_manager: " + r->error);
}

void save_manager::load_now(const load_request& lr) {
  require_host();
  if (!valid_slot_name(lr.slot))
    throw std::runtime_error(
        "genie::save_manager: invalid save slot name '" + lr.slot + "'");
  std::lock_guard lock(mutex_);
  auto r = std::make_shared<request>();
  r->id = next_id_++;
  r->kind = request_kind::load;
  r->slot = lr.slot;
  r->load = lr;
  try {
    auto contents =
        read_save_file(slot_file(dir_, lr.slot), false, max_file_bytes());
    r->info = contents.info;
    r->body = contents.body;
    const auto entries = entries_of(*r->body);
    bool has_scene_entry = false;
    for (const auto& e : entries)
      if (e->get_as<key_t>("kind"_key, key_t{0U}) == "Scene"_key)
        has_scene_entry = true;
    const std::string saved_active =
        r->info->get_as<std::string>("active_scene"_key, std::string{});
    const std::string saved_path =
        r->info->get_as<std::string>("active_scene_path"_key, std::string{});
    scene_ptr loaded;
    if (!has_scene_entry && !saved_active.empty() && !saved_path.empty()) {
      scene_ptr current = scenes_->find(key_t{saved_active});
      if (lr.reload_scene || !current || current->source_path() != saved_path)
        loaded = scene::load(saved_path, resource_dir_);
    }
    commit(*r, std::move(loaded), std::string{});
  } catch (const std::exception& e) {
    r->error = e.what();
  }
  finish(*r, r->error.empty() ? save_state::done : save_state::failed);
  finished_.push_back(r);
  if (!r->error.empty())
    throw std::runtime_error("genie::save_manager: " + r->error);
}

// ── registration
// ──────────────────────────────────────────────────────────────

namespace {

std::vector<std::uint32_t> object_ids_param(const dynamic& p, key_t name) {
  std::vector<std::uint32_t> out;
  const auto* list = p.findField<dynamic_ptr>(name);
  if (!list || !*list)
    return out;
  (*list)->forEach([&](key_t, const field& f) {
    if (f.is<key_t>())
      out.push_back(f.as<key_t>().id);
    else if (f.is<hash_t>())
      out.push_back(f.as<hash_t>());
    else if (f.is<int32_t>())
      out.push_back(static_cast<std::uint32_t>(f.as<int32_t>()));
    else if (f.is<dynamic_ptr>() && f.as<dynamic_ptr>())
      out.push_back(f.as<dynamic_ptr>()->get_as<key_t>("id"_key, key_t{0U}).id);
  });
  // forEach visits fields in key order; keep request order by index keys.
  return out;
}

std::string text(const dynamic& p, key_t name) {
  return p.get_as<std::string>(name, std::string{});
}

dynamic status_result(const save_status& s) {
  dynamic result;
  result["state"_key] = std::string{to_string(s.state)};
  result["progress"_key] = s.progress;
  result["slot"_key] = s.slot;
  result["error"_key] = s.error;
  return result;
}

void add_info_class(
    const char* klass,
    std::initializer_list<std::pair<const char*, field>> fields) {
  auto proto = dynamic_ptr{key_t{hash(klass)}, {}};
  register_key_name(hash(klass), klass);
  for (const auto& [name, value] : fields) {
    register_key_name(hash(name), name);
    proto->addField(key_t{hash(name)}, value);
  }
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace

void register_save_manager() {
  add_info_class(
      "SaveInfo",
      {{"format", field{int32_t{0}}},
       {"game_version", field{std::string{}}},
       {"project", field{std::string{}}},
       {"created", field{std::string{}}},
       {"play_time", field{0.0f}},
       {"active_scene", field{std::string{}}},
       {"active_scene_path", field{std::string{}}},
       {"meta", field{dynamic_ptr{key_t{0U}, {}}}}});
  add_info_class(
      "SaveGame",
      {{"entries", field{dynamic_ptr{key_t{0U}, {}}}},
       {"participants", field{dynamic_ptr{key_t{0U}, {}}}}});
  add_info_class(
      "SaveEntry",
      {{"kind", field{key_t{0U}}},
       {"scene_name", field{std::string{}}},
       {"scene_path", field{std::string{}}},
       {"layer", field{key_t{0U}}},
       {"parent_id", field{key_t{0U}}},
       {"slot_key", field{key_t{0U}}},
       {"object_id", field{key_t{0U}}},
       {"payload", field{dynamic_ptr{nullptr}}}});
  register_key_name(hash("Globals"), "Globals");
  register_key_name(hash("Scene"), "Scene");
  register_key_name(hash("Subtree"), "Subtree");

  auto proto = dynamic_ptr{"__GenieSaveManager"_rkey, {}};
  proto->addMethod(
      "save"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            save_request r;
            r.slot = text(p, "slot"_key);
            r.objects = object_ids_param(p, "objects"_key);
            r.scene = p.get_as<bool>("scene"_key, false);
            r.globals = p.get_as<bool>("globals"_key, true);
            if (const auto* meta = p.findField<dynamic_ptr>("meta"_key);
                meta && *meta)
              r.meta = *meta;
            dynamic result;
            result["request"_key] =
                static_cast<int32_t>(static_cast<save_manager&>(self).save(r));
            return result;
          },
          attr<DisplayName>("save"),
          attr<Description>(
              "Save game progress in the background. Params: \"slot\" (string), optional \"objects\" "
              "(array of object ids of subtree roots in the active scene), \"scene\" (bool, the whole "
              "active scene), \"globals\" (bool, default true), \"meta\" (object). Returns \"request\".")});
  proto->addMethod(
      "load"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            load_request r;
            r.slot = text(p, "slot"_key);
            r.loading_scene = text(p, "loading_scene"_key);
            r.reload_scene = p.get_as<bool>("reload_scene"_key, false);
            if (const auto* list = p.findField<dynamic_ptr>("preload"_key);
                list && *list)
              (*list)->forEach([&](key_t, const field& f) {
                if (f.is<std::string>())
                  r.preload.push_back(f.as<std::string>());
              });
            dynamic result;
            result["request"_key] =
                static_cast<int32_t>(static_cast<save_manager&>(self).load(r));
            return result;
          },
          attr<DisplayName>("load"),
          attr<Description>(
              "Load game progress in the background. Params: \"slot\" (string), optional "
              "\"loading_scene\" (string), \"reload_scene\" (bool), \"preload\" (array of paths). "
              "Returns \"request\".")});
  proto->addMethod(
      "cancel"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<save_manager&>(self).cancel(
                static_cast<uint32_t>(p.get_as<int32_t>("request"_key, 0)));
            return dynamic{};
          },
          attr<DisplayName>("cancel"),
          attr<Description>(
              "Cancel a save or load. Params: \"request\" (int).")});
  proto->addMethod(
      "status"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            return status_result(static_cast<save_manager&>(self).status(
                static_cast<uint32_t>(p.get_as<int32_t>("request"_key, 0))));
          },
          attr<DisplayName>("status"),
          attr<Description>(
              "Poll a request. Params: \"request\" (int). Returns \"state\", \"progress\", \"slot\", "
              "\"error\".")});
  proto->addMethod(
      "list"_rkey,
      method{
          [](dynamic& self, const dynamic&) -> dynamic {
            dynamic result;
            dynamic_ptr rows{key_t{0U}, {}};
            const auto all = static_cast<save_manager&>(self).list();
            for (size_t i = 0; i < all.size(); ++i)
              rows[i] = all[i];
            result["saves"_key] = rows;
            return result;
          },
          attr<DisplayName>("list"),
          attr<Description>(
              "Every save slot, newest first. Returns \"saves\" (array of SaveInfo with "
              "\"slot\" and \"size\", or \"error\").")});
  proto->addMethod(
      "info"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            result["info"_key] =
                static_cast<save_manager&>(self).info(text(p, "slot"_key));
            return result;
          },
          attr<DisplayName>("info"),
          attr<Description>(
              "Metadata of one slot. Params: \"slot\". Returns \"info\" (SaveInfo).")});
  proto->addMethod(
      "exists"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            result["exists"_key] =
                static_cast<save_manager&>(self).exists(text(p, "slot"_key));
            return result;
          },
          attr<DisplayName>("exists"),
          attr<Description>(
              "Whether a slot exists. Params: \"slot\". Returns \"exists\" (bool).")});
  proto->addMethod(
      "delete"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<save_manager&>(self).remove(text(p, "slot"_key));
            return dynamic{};
          },
          attr<DisplayName>("delete"),
          attr<Description>(
              "Delete a slot and its backup. Params: \"slot\".")});
  proto->addMethod(
      "clear_all"_rkey,
      method{
          [](dynamic& self, const dynamic&) -> dynamic {
            dynamic result;
            result["removed"_key] = static_cast<int32_t>(
                static_cast<save_manager&>(self).clear_all());
            return result;
          },
          attr<DisplayName>("clear_all"),
          attr<Description>(
              "Delete every slot in the save directory (the editor's Clear Save Data). Returns \"removed\".")});
  proto->addMethod(
      "reset_globals"_rkey,
      method{
          [](dynamic& self, const dynamic&) -> dynamic {
            static_cast<save_manager&>(self).reset_globals();
            return dynamic{};
          },
          attr<DisplayName>("reset_globals"),
          attr<Description>(
              "Re-seed the global tree at the next frame (new game).")});
  proto->addMethod(
      "stash"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<save_manager&>(self).stash(
                text(p, "key"_key), object_ids_param(p, "objects"_key));
            return dynamic{};
          },
          attr<DisplayName>("stash"),
          attr<Description>(
              "Keep copies of objects of the active scene in the global tree. Params: \"key\" "
              "(string), \"objects\" (array of object ids).")});
  proto->addMethod(
      "unstash"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            result["request"_key] = static_cast<int32_t>(
                static_cast<save_manager&>(self).unstash(text(p, "key"_key)));
            return result;
          },
          attr<DisplayName>("unstash"),
          attr<Description>(
              "Restore a stash into the active scene. Params: \"key\". Returns \"request\".")});
  proto->addMethod(
      "has_stash"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            result["exists"_key] =
                static_cast<save_manager&>(self).has_stash(text(p, "key"_key));
            return result;
          },
          attr<DisplayName>("has_stash"),
          attr<Description>(
              "Whether a stash exists. Params: \"key\". Returns \"exists\" (bool).")});
  proto->addMethod(
      "clear_stash"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<save_manager&>(self).clear_stash(text(p, "key"_key));
            return dynamic{};
          },
          attr<DisplayName>("clear_stash"),
          attr<Description>(
              "Drop a stash, or every stash when \"key\" is empty or absent.")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Save Manager"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
      "Per-session saving and loading of game progress and the global tree."));
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
