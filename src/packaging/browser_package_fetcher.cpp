// MIT License © 2026 Binary Dice Games
/// @file browser_package_fetcher.cpp
/// @brief package_fetcher on the browser's fetch (-sFETCH), writing into the
///        in-memory file system.
#include "src/packaging/package_fetcher.hpp"

#include <emscripten/fetch.h>
#include <emscripten/threading.h>

#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <system_error>

namespace bdg::genie {

namespace {

struct download_record {
  std::uint64_t received = 0;
  bool done = false;
  std::string error;
};

/// Shared with the callbacks, which may outlive the fetcher.
struct records {
  std::mutex mutex;
  std::map<std::filesystem::path, download_record> by_destination;
};

struct request {
  std::shared_ptr<records> state;
  std::string url;
  std::filesystem::path destination;
};

void finish(emscripten_fetch_t* fetch, std::string error) {
  std::unique_ptr<request> r(static_cast<request*>(fetch->userData));
  {
    std::lock_guard lock(r->state->mutex);
    auto& record = r->state->by_destination[r->destination];
    record.done = true;
    record.error = std::move(error);
  }
  emscripten_fetch_close(fetch);
}

void on_success(emscripten_fetch_t* fetch) {
  const auto* r = static_cast<request*>(fetch->userData);
  std::error_code ec;
  std::filesystem::create_directories(r->destination.parent_path(), ec);
  auto partial = r->destination;
  partial += ".part";
  std::string error;
  {
    std::ofstream out(partial, std::ios::binary | std::ios::trunc);
    out.write(fetch->data, static_cast<std::streamsize>(fetch->numBytes));
    if (!out)
      error = "cannot store the download";
  }
  if (error.empty()) {
    std::filesystem::rename(partial, r->destination, ec);
    if (ec)
      error = "cannot store the download: " + ec.message();
  }
  finish(fetch, std::move(error));
}

void on_error(emscripten_fetch_t* fetch) {
  const auto* r = static_cast<request*>(fetch->userData);
  finish(fetch, r->url + ": HTTP status " + std::to_string(fetch->status));
}

void on_progress(emscripten_fetch_t* fetch) {
  const auto* r = static_cast<request*>(fetch->userData);
  std::lock_guard lock(r->state->mutex);
  r->state->by_destination[r->destination].received = fetch->dataOffset + fetch->numBytes;
}

/// Runs on the main thread: callbacks arrive on the thread that fetches, and
/// only the main thread is sure to return to its event loop.
void send(void* arg) {
  auto* r = static_cast<request*>(arg);
  emscripten_fetch_attr_t attr;
  emscripten_fetch_attr_init(&attr);
  std::strcpy(attr.requestMethod, "GET");
  attr.attributes = EMSCRIPTEN_FETCH_LOAD_TO_MEMORY;
  attr.onsuccess = on_success;
  attr.onerror = on_error;
  attr.onprogress = on_progress;
  attr.userData = r;
  emscripten_fetch(&attr, r->url.c_str());
}

class browser_package_fetcher : public package_fetcher {
 public:
  void start(const std::string& url, const std::filesystem::path& destination) override {
    {
      std::lock_guard lock(state_->mutex);
      auto it = state_->by_destination.find(destination);
      if (it != state_->by_destination.end() && !it->second.done)
        return;
      state_->by_destination[destination] = {};
    }
    auto* r = new request{state_, url, destination}; // freed by finish()
    if (emscripten_is_main_runtime_thread())
      send(r);
    else
      emscripten_async_run_in_main_runtime_thread(EM_FUNC_SIG_VI, send, r);
  }

  package_download status(const std::filesystem::path& destination) const override {
    std::lock_guard lock(state_->mutex);
    auto it = state_->by_destination.find(destination);
    if (it == state_->by_destination.end())
      return {};
    const download_record& record = it->second;
    if (!record.done)
      return {package_download::state::downloading, record.received, {}};
    if (!record.error.empty())
      return {package_download::state::failed, 0, record.error};
    return {};
  }

 private:
  std::shared_ptr<records> state_ = std::make_shared<records>();
};

} // namespace

std::shared_ptr<package_fetcher> make_platform_fetcher() {
  return std::make_shared<browser_package_fetcher>();
}

} // namespace bdg::genie
