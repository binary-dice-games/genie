// MIT License © 2026 Binary Dice Games
/// @file curl_package_fetcher.cpp
/// @brief package_fetcher on libcurl: one thread per download, streamed to a
///        temporary file and renamed. Uses the libcurl wish already builds.
#include "src/packaging/package_fetcher.hpp"

#include <curl/curl.h>

#include <atomic>
#include <fstream>
#include <map>
#include <mutex>
#include <system_error>
#include <thread>

namespace bdg::genie {

namespace {

struct transfer {
  std::atomic<std::uint64_t> received{0};
  std::atomic<bool> cancel{false};
  std::atomic<bool> done{false};
  std::string error; ///< set before done
  std::thread thread;
};

struct sink {
  std::ofstream out;
  transfer* job = nullptr;
};

size_t write_chunk(char* data, size_t size, size_t count, void* user) {
  auto* s = static_cast<sink*>(user);
  const size_t bytes = size * count;
  s->out.write(data, static_cast<std::streamsize>(bytes));
  if (!s->out)
    return 0; // disk full or unwritable: curl reports a write error
  s->job->received += bytes;
  return bytes;
}

int check_cancel(void* user, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
  return static_cast<transfer*>(user)->cancel.load() ? 1 : 0;
}

/// @brief Download @p url into @p destination. @return an error, or empty.
std::string download(const std::string& url, const std::filesystem::path& destination, transfer& job) {
  std::error_code ec;
  std::filesystem::create_directories(destination.parent_path(), ec);
  auto partial = destination;
  partial += ".part";
  sink s;
  s.job = &job;
  s.out.open(partial, std::ios::binary | std::ios::trunc);
  if (!s.out)
    return "cannot write " + partial.generic_string();

  CURL* curl = curl_easy_init();
  if (!curl)
    return "curl_easy_init failed";
  char details[CURL_ERROR_SIZE] = {};
  curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
  curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
  curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
  // No total timeout (packages are large): give up on a stalled transfer.
  curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
  curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 30L);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_chunk);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &s);
  curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
  curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, check_cancel);
  curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &job);
  curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, details);
  const CURLcode code = curl_easy_perform(curl);
  curl_easy_cleanup(curl);
  s.out.close();

  std::string error;
  if (code != CURLE_OK)
    error = url + ": " + (details[0] ? details : curl_easy_strerror(code));
  else if (s.out.fail())
    error = "cannot write " + partial.generic_string();
  if (error.empty()) {
    std::filesystem::rename(partial, destination, ec);
    if (ec)
      error = "cannot write " + destination.generic_string() + ": " + ec.message();
  }
  if (!error.empty())
    std::filesystem::remove(partial, ec);
  return error;
}

class curl_package_fetcher : public package_fetcher {
 public:
  curl_package_fetcher() {
    static std::once_flag once;
    std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
  }

  ~curl_package_fetcher() override {
    std::lock_guard lock(mutex_);
    for (auto& [path, job] : jobs_)
      job->cancel = true;
    for (auto& [path, job] : jobs_)
      if (job->thread.joinable())
        job->thread.join();
  }

  void start(const std::string& url, const std::filesystem::path& destination) override {
    std::lock_guard lock(mutex_);
    auto& job = jobs_[destination];
    if (job && !job->done)
      return;
    if (job && job->thread.joinable())
      job->thread.join();
    job = std::make_unique<transfer>();
    transfer* raw = job.get(); // jobs_ owns it until the thread is joined
    raw->thread = std::thread([url, destination, raw] {
      raw->error = download(url, destination, *raw);
      raw->done = true;
    });
  }

  package_download status(const std::filesystem::path& destination) const override {
    std::lock_guard lock(mutex_);
    auto it = jobs_.find(destination);
    if (it == jobs_.end())
      return {};
    const transfer& job = *it->second;
    if (!job.done)
      return {package_download::state::downloading, job.received, {}};
    if (!job.error.empty())
      return {package_download::state::failed, 0, job.error};
    return {};
  }

 private:
  mutable std::mutex mutex_;
  std::map<std::filesystem::path, std::unique_ptr<transfer>> jobs_;
};

} // namespace

std::shared_ptr<package_fetcher> make_platform_fetcher() {
  return std::make_shared<curl_package_fetcher>();
}

} // namespace bdg::genie
