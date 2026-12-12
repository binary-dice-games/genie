// MIT License © 2026 Binary Dice Games
/// @file package_fetcher.cpp
#include "src/packaging/package_fetcher.hpp"

#include "src/packaging/package_archive.hpp"

#include <mutex>
#include <system_error>

namespace bdg::genie {

namespace {

struct instance_slot {
  std::mutex mutex;
  std::shared_ptr<package_fetcher> fetcher;
  bool made = false;
};

instance_slot& slot() {
  static instance_slot s;
  return s;
}

} // namespace

const char* to_string(package_download::state state) {
  switch (state) {
    case package_download::state::idle:
      return "idle";
    case package_download::state::downloading:
      return "downloading";
    case package_download::state::ready:
      return "ready";
    case package_download::state::failed:
      return "failed";
  }
  return "unknown";
}

std::shared_ptr<package_fetcher> package_fetcher::instance() {
  auto& s = slot();
  std::lock_guard lock(s.mutex);
  if (!s.made) {
    s.fetcher = make_platform_fetcher();
    s.made = true;
  }
  return s.fetcher;
}

void package_fetcher::set_instance(std::shared_ptr<package_fetcher> fetcher) {
  std::shared_ptr<package_fetcher> old; // destroyed outside the lock
  auto& s = slot();
  std::lock_guard lock(s.mutex);
  old = std::move(s.fetcher);
  s.fetcher = std::move(fetcher);
  s.made = true;
}

#if !defined(GENIE_HAS_CURL) && !defined(__EMSCRIPTEN__)
std::shared_ptr<package_fetcher> make_platform_fetcher() {
  return nullptr;
}
#endif

std::string package_url(const std::string& base_url, const catalog_package& entry) {
  std::string url = base_url;
  if (!url.empty() && url.back() != '/')
    url += '/';
  return url + entry.file + "?build=" + entry.build_id;
}

bool package_present(const std::filesystem::path& file, const catalog_package& entry) {
  std::error_code ec;
  const auto size = std::filesystem::file_size(file, ec);
  if (ec || size != entry.size)
    return false;
  const auto archive = package_archive::open_file(file, nullptr);
  return archive && archive->build_id() == entry.build_id;
}

package_download package_download_state(
    const std::filesystem::path& packages_dir, const std::string& base_url, const catalog_package& entry) {
  using state = package_download::state;
  const auto file = packages_dir / entry.file;
  if (package_present(file, entry))
    return {state::ready, entry.size, {}};
  const auto fetcher = package_fetcher::instance();
  if (base_url.empty() || !fetcher)
    return {state::failed, 0, "package \"" + entry.name + "\": missing file " + file.generic_string()};
  package_download out = fetcher->status(file);
  std::error_code ec;
  // Finished, but not the file the catalog lists.
  if (out.status == state::idle && std::filesystem::exists(file, ec)) {
    // It may have finished since the check above.
    if (package_present(file, entry))
      return {state::ready, entry.size, {}};
    return {state::failed, 0, "package \"" + entry.name + "\": the file does not match the catalog (rebuild)"};
  }
  if (out.status == state::failed)
    out.error = "package \"" + entry.name + "\": " + out.error;
  return out;
}

package_download start_package_download(
    const std::filesystem::path& packages_dir, const std::string& base_url, const catalog_package& entry) {
  const auto file = packages_dir / entry.file;
  const auto fetcher = package_fetcher::instance();
  if (!package_present(file, entry) && !base_url.empty() && fetcher)
    fetcher->start(package_url(base_url, entry), file);
  return package_download_state(packages_dir, base_url, entry);
}

} // namespace bdg::genie
