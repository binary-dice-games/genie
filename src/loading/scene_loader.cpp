// MIT License © 2026 Binary Dice Games
/// @file scene_loader.cpp
#include "src/loading/scene_loader.hpp"
#include "src/packaging/vfs.hpp"

#include "src/config/config.hpp"
#include "src/loading/asset_dependencies.hpp"
#include "src/logging/genie_log.hpp"
#include "src/server/package_manager.hpp"
#include "src/server/scene_manager.hpp"
#include "src/render/deferred_renderer.hpp"

#include <context/file_service.hpp>
#include <stb_image.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <set>
#include <stdexcept>
#include <thread>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

// Shares of the progress bar.
constexpr float kReadShare = 0.05f;
constexpr float kLoadShare = 0.75f;
constexpr float kFinalizeShare = 0.20f;
/// Share of the bar taken by downloads, for a job that needs any.
constexpr float kDownloadShare = 0.5f;
/// Rows uploaded per step: 256 rows of a 4096 px page are 4 MiB.
constexpr int kBandRows = 256;
constexpr size_t kFinishedKept = 32;
/// Decoded pixels that may wait for upload (spec/66 AST-1). No further item
/// starts above that, so the images being decoded may go over it.
constexpr uint64_t kMaxDecodedBytes = 64u << 20;

struct pixels_deleter {
  void operator()(uint8_t* p) const {
    stbi_image_free(p);
  }
};

/// @brief A decoded image waiting for upload.
struct decoded_image {
  std::string file; ///< The renderer's cache key.
  int width = 0;
  int height = 0;
  int next_row = 0;
  std::unique_ptr<uint8_t, pixels_deleter> rgba;

  uint64_t bytes() const {
    return static_cast<uint64_t>(width) * static_cast<uint64_t>(height) * 4u;
  }
};

/// @brief Cheap to read, and they name further dependencies.
bool is_manifest_class(key_t klass) {
  return klass == "AtlasAsset"_key ||
      klass == "TilesetAsset"_key || klass == "PostEffectAsset"_key ||
      klass == "PrefabAsset"_key || klass == "ShaderAsset"_key;
}

} // namespace

struct scene_loader::job {
  uint32_t id = 0;
  scene_load_request request;
  bool activate = false;
  key_t return_scene{0U}; ///< active when the loading screen took over

  // Render thread only: packages the scene still waits for.
  std::vector<std::string> downloads;
  uint64_t download_total = 0;
  uint64_t download_received = 0;
  float download_share = 0.0f;

  std::thread thread;
  std::atomic<scene_load_state> state{scene_load_state::queued};
  std::atomic<bool> cancel{false};
  std::atomic<bool> thread_done{true};
  std::atomic<size_t> items_done{0};
  std::atomic<size_t> items_total{0};
  std::atomic<uint64_t> bytes_done{0};
  std::atomic<uint64_t> bytes_total{0};

  // Written by the worker; read by others only once thread_done is set.
  scene_ptr loaded;
  std::string error;
  std::deque<decoded_image> images; ///< waiting for upload, oldest first
  uint64_t queued_bytes = 0;        ///< of `images`
  std::condition_variable room;     ///< an upload made room, or a load ended
  std::vector<std::string> failed_assets;
  std::mutex results_mutex; ///< images / queued_bytes / failed_assets
  std::atomic<uint64_t> upload_total{0}; ///< rows decoded

  // Render thread only.
  uint64_t upload_done = 0;
  float progress = 0.0f;
  float sent_progress = -1.0f;

  void join() {
    if (thread.joinable())
      thread.join();
  }
};

namespace {

/// @brief The worker's half of a job. Holds no reference to the loader (the
///        self-join hazard in spec/03_assets/DESIGN.md).
void run_job(
    scene_loader::job& j,
    const std::shared_ptr<asset_manager>& assets,
    const std::filesystem::path& resource_dir,
    unsigned workers) {
  try {
    std::vector<asset_dependency> extra;
    if (j.request.produce)
      j.loaded = j.request.produce(extra);
    else
      j.loaded = scene::load(j.request.path, resource_dir);
    if (j.cancel.load())
      return;
    j.state.store(scene_load_state::discovering);

    struct item {
      asset_dependency dep;
      std::string file;
      uint64_t bytes = 0;
    };
    std::vector<item> items;
    std::set<std::pair<uint32_t, std::string>> seen;
    std::vector<asset_dependency> pending;
    if (j.loaded)
      pending = collect_scene_dependencies(*j.loaded);
    pending.insert(pending.end(), extra.begin(), extra.end());
    for (const std::string& path : j.request.preload)
      pending.push_back({asset_class_for_path(path), path});

    auto fail = [&](const std::string& path) {
      std::lock_guard lock(j.results_mutex);
      j.failed_assets.push_back(path);
    };
    auto load_asset = [&](const asset_dependency& dep) -> asset_ptr {
      try {
        asset_ptr a = assets->load_sync(dep.path, dep.klass);
        auto lk = a->read_lock();
        if (a->get_as<key_t>("state"_key, key_t{0U}) == "loaded"_key)
          return a;
      } catch (const std::exception&) {
      }
      fail(dep.path);
      return nullptr;
    };

    // Manifests are read here, one by one, until nothing new is named; what
    // they lead to (images, sounds, ...) is then loaded in parallel.
    for (size_t i = 0; i < pending.size(); ++i) {
      if (j.cancel.load())
        return;
      const asset_dependency dep = pending[i];
      if (!seen.emplace(static_cast<uint32_t>(dep.klass.id), dep.path).second)
        continue;
      if (dep.klass.id != 0U && is_manifest_class(dep.klass)) {
        if (asset_ptr a = load_asset(dep))
          collect_asset_dependencies(*a, dep.path, pending);
        continue;
      }
      // A texture asset only validates its file; its pixels are an image item.
      if (dep.klass == "TextureAsset"_key)
        pending.push_back({key_t{0U}, dep.path});
      item it;
      it.dep = dep;
      it.file = wish::file_service::resolve_path(
                    dep.path, resource_dir, /*allow_absolute=*/false)
                    .string();
      const auto size = vfs::file_size(it.file);
      it.bytes = size ? std::max<uint64_t>(*size, 1) : 1;
      items.push_back(std::move(it));
    }

    uint64_t total = 0;
    for (const item& it : items)
      total += it.bytes;
    j.items_total.store(items.size());
    j.bytes_total.store(total);
    j.state.store(scene_load_state::loading);

    auto load_item = [&](const item& it) {
      try {
        if (it.dep.klass.id != 0U) {
          load_asset(it.dep);
        } else {
          decoded_image image;
          image.file = it.file;
          int channels = 0;
          if (auto data = vfs::read_all(it.file))
            image.rgba.reset(stbi_load_from_memory(
                reinterpret_cast<const stbi_uc*>(data->data()),
                static_cast<int>(data->size()), &image.width,
                &image.height, &channels, 4));
          if (image.rgba) {
            std::lock_guard lock(j.results_mutex);
            j.queued_bytes += image.bytes();
            j.upload_total += static_cast<uint64_t>(image.height);
            j.images.push_back(std::move(image));
          } else {
            fail(it.dep.path);
          }
        }
      } catch (const std::exception&) {
        fail(it.dep.path);
      }
      j.bytes_done += it.bytes;
      ++j.items_done;
    };
    // Loads run on the asset manager's workers, at most `workers` at a time
    // (spec/66 AST-4). This thread does the waiting, for a free place and for
    // room, so a load never holds up a worker others need.
    unsigned running = 0; // guarded by results_mutex
    for (const item& it : items) {
      {
        std::unique_lock lock(j.results_mutex);
        // Polls `cancel`, which nothing notifies.
        while (!j.cancel.load() &&
            (running >= workers || (it.dep.klass.id == 0U && j.queued_bytes >= kMaxDecodedBytes)))
          j.room.wait_for(lock, std::chrono::milliseconds(20));
        if (j.cancel.load())
          break;
        ++running;
      }
      assets->pool().submit([&, item = &it]() -> load_pool::finisher {
        if (!j.cancel.load())
          load_item(*item);
        // Notified under the lock: after it, this frame may be gone.
        std::lock_guard lock(j.results_mutex);
        --running;
        j.room.notify_all();
        return {};
      });
    }
    {
      std::unique_lock lock(j.results_mutex);
      j.room.wait(lock, [&] { return running == 0; });
    }
    j.state.store(scene_load_state::finalizing);
  } catch (const std::exception& e) {
    j.error = e.what();
    j.state.store(scene_load_state::failed);
  }
}

} // namespace

const char* to_string(scene_load_state state) {
  switch (state) {
    case scene_load_state::queued:
      return "queued";
    case scene_load_state::downloading:
      return "downloading";
    case scene_load_state::reading:
      return "reading";
    case scene_load_state::discovering:
      return "discovering";
    case scene_load_state::loading:
      return "loading";
    case scene_load_state::finalizing:
      return "finalizing";
    case scene_load_state::done:
      return "done";
    case scene_load_state::failed:
      return "failed";
    case scene_load_state::cancelled:
      return "cancelled";
  }
  return "unknown";
}

const channel_set& scene_load_channels() {
  static const channel_set kChannels{
      "scene_load_started"_key,
      "scene_load_progress"_key,
      "scene_load_finished"_key,
      "scene_load_failed"_key,
      "scene_load_cancelled"_key};
  return kChannels;
}

scene_loader_ptr scene_loader::instantiate(
    scene_manager_ptr scenes,
    asset_manager_ptr assets,
    event_manager_ptr events,
    std::filesystem::path resource_dir) {
  return std::make_shared<scene_loader>(
      dynamic::instantiate("genie"_key, "__GenieSceneLoader"_key),
      std::move(scenes),
      std::move(assets),
      std::move(events),
      std::move(resource_dir));
}

scene_loader::scene_loader(
    dynamic&& base,
    scene_manager_ptr scenes,
    asset_manager_ptr assets,
    event_manager_ptr events,
    std::filesystem::path resource_dir)
    : dynamic(std::move(base)),
      scenes_(std::move(scenes)),
      assets_(std::move(assets)),
      events_(std::move(events)),
      resource_dir_(std::move(resource_dir)) {}

scene_loader::~scene_loader() {
  for (auto& j : queue_)
    j->cancel.store(true);
  for (auto& j : queue_)
    j->join();
  for (auto& j : finished_)
    j->join();
}

uint32_t scene_loader::load_async(const scene_load_request& request) {
  if (request.name.empty())
    throw std::runtime_error(
        "genie::scene_loader: load_async() needs a scene name");
  if (request.produce) {
    // A restore job (spec/43_persistence): the caller validated it.
    register_key_name(hash(request.name.c_str()), request.name);
    std::lock_guard lock(mutex_);
    auto j = std::make_shared<job>();
    j->id = next_id_++;
    j->request = request;
    queue_.push_back(j);
    return j->id;
  }
  if (wish::file_service::resolve_path(
          request.path, resource_dir_, /*allow_absolute=*/false)
          .empty())
    throw std::runtime_error(
        "genie::scene_loader: invalid scene path: " + request.path);
  const key_t name{request.name};
  if (!request.loading_scene.empty()) {
    if (request.loading_scene == request.name)
      throw std::runtime_error(
          "genie::scene_loader: a scene cannot be its own loading screen");
    if (!scenes_->find(key_t{request.loading_scene}))
      throw std::runtime_error(
          "genie::scene_loader: loading scene is not loaded: " +
          request.loading_scene);
  }
  const bool over_active = scenes_->active() == name;
  const bool activate =
      request.activate.value_or(over_active || !request.loading_scene.empty());
  if (over_active && !activate && request.loading_scene.empty())
    throw std::runtime_error(
        "genie::scene_loader: loading over the active scene always activates it");
  register_key_name(hash(request.name.c_str()), request.name);

  std::lock_guard lock(mutex_);
  cancel_name(request.name);
  auto j = std::make_shared<job>();
  j->id = next_id_++;
  j->request = request;
  j->activate = activate;
  queue_.push_back(j);
  return j->id;
}

void scene_loader::cancel(uint32_t request) {
  std::lock_guard lock(mutex_);
  for (auto& j : queue_)
    if (j->id == request)
      j->cancel.store(true);
}

void scene_loader::cancel_name(const std::string& name) {
  std::lock_guard lock(mutex_);
  for (auto& j : queue_)
    if (j->request.name == name)
      j->cancel.store(true);
}

void scene_loader::cancel_all() {
  std::lock_guard lock(mutex_);
  for (auto& j : queue_)
    j->cancel.store(true);
}

scene_load_status scene_loader::status(uint32_t request) const {
  std::lock_guard lock(mutex_);
  auto snapshot = [](job& j) {
    scene_load_status out;
    out.state = j.state.load();
    out.progress = j.progress;
    out.name = j.request.name;
    out.path = j.request.path;
    // The worker owns these until its thread is done.
    if (j.thread_done.load()) {
      out.error = j.error;
      out.failed_assets = j.failed_assets;
    }
    return out;
  };
  for (const auto& j : queue_)
    if (j->id == request)
      return snapshot(*j);
  for (const auto& j : finished_)
    if (j->id == request)
      return snapshot(*j);
  throw std::runtime_error("genie::scene_loader: unknown load request");
}

std::optional<float> scene_loader::current_progress() const {
  std::lock_guard lock(mutex_);
  if (queue_.empty())
    return std::nullopt;
  return queue_.front()->progress;
}

void scene_loader::send(const job& j, key_t channel, dynamic_ptr params) {
  if (!events_)
    return;
  (*params)["request"_key] = static_cast<int32_t>(j.id);
  (*params)["name"_key] = j.request.name;
  (*params)["path"_key] = j.request.path;
  events_->send(channel, key_t{j.request.name}, std::move(params));
}

void scene_loader::report_progress(job& j) {
  const scene_load_state state = j.state.load();
  float progress = 0.0f;
  if (state == scene_load_state::discovering) {
    progress = kReadShare;
  } else if (state == scene_load_state::loading) {
    const uint64_t total = j.bytes_total.load();
    progress = kReadShare +
        kLoadShare * (total ? float(j.bytes_done.load()) / float(total) : 1.0f);
  } else if (state == scene_load_state::finalizing) {
    progress = kReadShare + kLoadShare +
        kFinalizeShare *
            (j.upload_total ? float(j.upload_done) / float(j.upload_total)
                            : 0.0f);
  } else if (state == scene_load_state::done) {
    progress = 1.0f;
  }
  if (state == scene_load_state::downloading) {
    progress = j.download_total
        ? kDownloadShare * float(j.download_received) / float(j.download_total)
        : 0.0f;
  } else if (state != scene_load_state::queued) {
    progress = j.download_share + (1.0f - j.download_share) * progress;
  }
  j.progress = std::max(j.progress, std::min(progress, 1.0f));
  if (j.progress == j.sent_progress)
    return;
  j.sent_progress = j.progress;
  dynamic_ptr params{key_t{0U}, {}};
  (*params)["progress"_key] = j.progress;
  (*params)["stage"_key] = std::string{to_string(state)};
  (*params)["items_done"_key] = static_cast<int32_t>(j.items_done.load());
  (*params)["items_total"_key] = static_cast<int32_t>(j.items_total.load());
  send(j, "scene_load_progress"_key, std::move(params));
}

namespace {

/// @brief Package holder of an async load job (spec/36 section 4.2).
std::string job_holder(const scene_loader::job& j) {
  return "job:" + std::to_string(j.id);
}

} // namespace

void scene_loader::start(job& j) {
  send(j, "scene_load_started"_key, dynamic_ptr{key_t{0U}, {}});
  if (!j.request.loading_scene.empty()) {
    const key_t loading{j.request.loading_scene};
    if (scenes_->find(loading)) {
      j.return_scene = scenes_->active();
      scenes_->mark_loading_screen(loading);
      scenes_->set_active(loading);
    }
  }
  // Packages not on disk yet are downloaded first; nothing blocks, pump()
  // polls them (spec/36 section 4.5).
  if (auto pm = scenes_->packages(); pm && !j.request.path.empty()) {
    try {
      for (const std::string& name : pm->scene_packages(j.request.path)) {
        if (pm->download(name).status == package_download::state::ready)
          continue;
        j.downloads.push_back(name);
        j.download_total += pm->catalog()->find_package(name)->size;
      }
    } catch (const std::exception& e) {
      j.error = e.what();
      j.state.store(scene_load_state::failed);
      return; // thread_done stays true: pump() ends the job
    }
  }
  if (!j.downloads.empty()) {
    j.download_share = kDownloadShare;
    j.state.store(scene_load_state::downloading);
    return;
  }
  begin_reading(j);
}

bool scene_loader::poll_downloads(job& j) {
  auto pm = scenes_->packages();
  uint64_t received = 0;
  bool waiting = false;
  for (const std::string& name : j.downloads) {
    const package_download d = pm->download_status(name);
    if (d.status == package_download::state::failed) {
      j.error = d.error;
      j.state.store(scene_load_state::failed);
      return false;
    }
    received += d.received;
    waiting = waiting || d.status != package_download::state::ready;
  }
  j.download_received = received;
  report_progress(j);
  if (!waiting)
    begin_reading(j);
  return true;
}

void scene_loader::begin_reading(job& j) {
  const unsigned hardware = std::thread::hardware_concurrency();
  const int configured = genie::config::get_as<int32_t>("loading.workers", 0);
  const unsigned workers = configured > 0
      ? static_cast<unsigned>(configured)
      : (hardware > 3 ? std::min(hardware - 2, 8u) : 1u);
  j.state.store(scene_load_state::reading);
  // The job holds its scene's packages until it ends (spec/36 section 4.2).
  if (auto pm = scenes_->packages(); pm && !j.request.path.empty()) {
    try {
      pm->acquire_scene(job_holder(j), j.request.path);
    } catch (const std::exception& e) {
      j.error = e.what();
      j.state.store(scene_load_state::failed);
      return; // thread_done stays true: pump() ends the job
    }
  }
  j.thread_done.store(false);
  job* raw = &j; // queue_ / finished_ own it until the thread is joined
  j.thread = std::thread([raw, assets = assets_, dir = resource_dir_, workers] {
    run_job(*raw, assets, dir, workers);
    raw->thread_done.store(true);
  });
}

void scene_loader::finalize(
    job& j,
    deferred_capable_renderer* gpu,
    float budget_ms) {
  const auto start_time = std::chrono::steady_clock::now();
  for (;;) {
    decoded_image* front = nullptr;
    {
      std::lock_guard lock(j.results_mutex);
      // A reference to the front stays valid while workers push behind it.
      if (!j.images.empty())
        front = &j.images.front();
    }
    if (!front)
      return;
    decoded_image& image = *front;
    if (!gpu) {
      image.next_row = image.height;
    } else if (image.next_row == 0 && gpu->has_cached_texture(image.file)) {
      j.upload_done += static_cast<uint64_t>(image.height);
      image.next_row = image.height;
    } else {
      const int rows = std::min(kBandRows, image.height - image.next_row);
      gpu->upload_texture_rows(
          image.file,
          image.width,
          image.height,
          image.rgba.get(),
          image.next_row,
          rows);
      image.next_row += rows;
      j.upload_done += static_cast<uint64_t>(rows);
    }
    if (image.next_row >= image.height) {
      std::lock_guard lock(j.results_mutex);
      j.queued_bytes -= image.bytes();
      j.images.pop_front();
      j.room.notify_all();
    }
    const std::chrono::duration<float, std::milli> spent =
        std::chrono::steady_clock::now() - start_time;
    if (gpu && spent.count() >= budget_ms)
      break;
  }
}

void scene_loader::complete(job& j) {
  const key_t name{j.request.name};
  // The scene being left: what ran before the loading screen, if one did.
  key_t previous =
      j.request.loading_scene.empty() ? scenes_->active() : j.return_scene;
  if (previous == name || !scenes_->find(previous))
    previous = key_t{0U};
  try {
    const std::string holder = scenes_->packages() ? job_holder(j) : std::string{};
    if (j.request.commit) {
      j.request.commit(std::move(j.loaded), holder);
    } else {
      scenes_->publish_loaded(name, std::move(j.loaded), holder);
      if (j.activate)
        scenes_->set_active(name);
    }
    j.loaded = nullptr;
  } catch (const std::exception& e) {
    // A switch guard refused it (a network session's non-host peer).
    j.loaded = nullptr;
    j.error = e.what();
    end_unsuccessfully(j, scene_load_state::failed);
    return;
  }
  j.state.store(scene_load_state::done);
  report_progress(j);

  dynamic_ptr params{key_t{0U}, {}};
  dynamic_ptr failed{key_t{0U}, {}};
  for (size_t i = 0; i < j.failed_assets.size(); ++i)
    failed[i] = j.failed_assets[i];
  (*params)["failed_assets"_key] = failed;
  (*params)["previous"_key] = previous.id
      ? lookup_registered_key_name(previous.id).value_or(std::string{})
      : std::string{};
  send(j, "scene_load_finished"_key, std::move(params));
}

void scene_loader::end_unsuccessfully(job& j, scene_load_state state) {
  // Only this job's references: loaded scenes keep their packages.
  if (auto pm = scenes_->packages())
    pm->release(job_holder(j));
  // Give the screen back to what was running before the loading screen.
  if (j.return_scene.id != 0U && scenes_->find(j.return_scene))
    scenes_->set_active(j.return_scene);
  dynamic_ptr params{key_t{0U}, {}};
  if (state == scene_load_state::failed) {
    (*params)["error"_key] = j.error;
    log_error(
        kLogScene, "async load of " + j.request.path + " failed: " + j.error);
    send(j, "scene_load_failed"_key, std::move(params));
  } else {
    // The worker may still be running; it only writes state, never reads it.
    send(j, "scene_load_cancelled"_key, std::move(params));
  }
  j.state.store(state);
}

bool scene_loader::pump(deferred_capable_renderer* gpu, float budget_ms) {
  bool busy = false;
  {
    std::lock_guard lock(mutex_);
    // Cancelled jobs end at once; their threads are joined once they stop.
    for (auto it = queue_.begin(); it != queue_.end();) {
      auto j = *it;
      if (!j->cancel.load()) {
        ++it;
        continue;
      }
      end_unsuccessfully(*j, scene_load_state::cancelled);
      it = queue_.erase(it);
      finished_.push_back(std::move(j));
    }
    if (!queue_.empty()) {
      auto j = queue_.front();
      if (j->state.load() == scene_load_state::queued) {
        start(*j);
      } else if (j->state.load() == scene_load_state::downloading) {
        if (!poll_downloads(*j)) {
          end_unsuccessfully(*j, scene_load_state::failed);
          queue_.pop_front();
          finished_.push_back(std::move(j));
        }
      } else {
        const bool worker_done = j->thread_done.load();
        report_progress(*j);
        bool over = false;
        if (worker_done) {
          j->join();
          if (j->state.load() == scene_load_state::failed) {
            end_unsuccessfully(*j, scene_load_state::failed);
            over = true;
          } else {
            finalize(*j, gpu, budget_ms);
            report_progress(*j);
            if (j->images.empty()) {
              complete(*j);
              over = true;
            }
          }
        }
        if (!worker_done) {
          // Upload while the workers decode, so they are not held back.
          finalize(*j, gpu, budget_ms);
        }
        if (over) {
          j->images.clear();
          queue_.pop_front();
          finished_.push_back(std::move(j));
        }
      }
    }
    // Release what stopped cancelled jobs held, and forget the oldest.
    for (auto& j : finished_) {
      if (j->thread_done.load()) {
        j->join();
        j->images.clear();
        j->loaded = nullptr;
      }
    }
    while (finished_.size() > kFinishedKept &&
           finished_.front()->thread_done.load())
      finished_.erase(finished_.begin());
    busy = !queue_.empty();
  }
  // Handlers run without the loader's lock, so they may call back into it.
  if (events_)
    events_->dispatch(scene_load_channels());
  return busy;
}

void register_scene_loader() {
  auto proto = dynamic_ptr{"__GenieSceneLoader"_rkey, {}};
  proto->addMethod(
      "load_async"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            scene_load_request request;
            request.path = p.get_as<std::string>("path"_key, std::string{});
            request.name = p.get_as<std::string>("name"_key, std::string{});
            request.loading_scene =
                p.get_as<std::string>("loading_scene"_key, std::string{});
            if (const auto* f = p.findField<bool>("activate"_key))
              request.activate = *f;
            if (const auto* list = p.findField<dynamic_ptr>("preload"_key);
                list && *list)
              (*list)->forEach([&](key_t, const field& f) {
                if (f.is<std::string>())
                  request.preload.push_back(f.as<std::string>());
              });
            dynamic result;
            result["request"_key] = static_cast<int32_t>(
                static_cast<scene_loader&>(self).load_async(request));
            return result;
          },
          attr<DisplayName>("load_async"),
          attr<Description>(
              "Load a scene in the background. Params: \"path\", \"name\" (strings), optional "
              "\"loading_scene\" (string), \"activate\" (bool), \"preload\" (array of paths). "
              "Returns \"request\" (int).")});
  proto->addMethod(
      "cancel"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<scene_loader&>(self).cancel(
                static_cast<uint32_t>(p.get_as<int32_t>("request"_key, 0)));
            return dynamic{};
          },
          attr<DisplayName>("cancel"),
          attr<Description>("Cancel a load. Params: \"request\" (int).")});
  proto->addMethod(
      "status"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            const auto s = static_cast<scene_loader&>(self).status(
                static_cast<uint32_t>(p.get_as<int32_t>("request"_key, 0)));
            dynamic result;
            result["state"_key] = std::string{to_string(s.state)};
            result["progress"_key] = s.progress;
            result["name"_key] = s.name;
            result["path"_key] = s.path;
            result["error"_key] = s.error;
            return result;
          },
          attr<DisplayName>("status"),
          attr<Description>(
              "Poll a load. Params: \"request\" (int). Returns \"state\", \"progress\", "
              "\"name\", \"path\", \"error\".")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Scene Loader"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Per-session asynchronous scene loading."));
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
