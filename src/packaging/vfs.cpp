// MIT License © 2026 Binary Dice Games
/**
 * @file vfs.cpp
 * @brief genie's virtual file system (spec/36_asset_packages section 3.5).
 */
#include "vfs.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>

namespace bdg::genie {

// ── Disk reader ──────────────────────────────────────────────────────────────

namespace {

class disk_reader : public file_reader {
 public:
  disk_reader(std::ifstream&& in, std::uint64_t size) : in_(std::move(in)), size_(size) {}

  std::size_t read(void* out, std::size_t n) override {
    if (n == 0 || pos_ >= size_)
      return 0;
    in_.read(static_cast<char*>(out), static_cast<std::streamsize>(n));
    const auto got = static_cast<std::size_t>(in_.gcount());
    in_.clear();
    pos_ += got;
    return got;
  }

  bool seek(std::uint64_t offset) override {
    if (offset > size_)
      return false;
    in_.clear();
    in_.seekg(static_cast<std::streamoff>(offset));
    if (!in_)
      return false;
    pos_ = offset;
    return true;
  }

  std::uint64_t tell() const override { return pos_; }
  std::uint64_t size() const override { return size_; }

 private:
  std::ifstream in_;
  std::uint64_t size_ = 0;
  std::uint64_t pos_ = 0;
};

std::filesystem::path normal_abs(const std::filesystem::path& p) {
  std::error_code ec;
  auto abs = p.is_absolute() ? p : std::filesystem::absolute(p, ec);
  return abs.lexically_normal();
}

} // namespace

file_reader_ptr open_disk_file(const std::filesystem::path& path) {
  std::error_code ec;
  if (!std::filesystem::is_regular_file(path, ec))
    return nullptr;
  const auto size = std::filesystem::file_size(path, ec);
  if (ec)
    return nullptr;
  std::ifstream in(path, std::ios::binary);
  if (!in)
    return nullptr;
  return std::make_unique<disk_reader>(std::move(in), static_cast<std::uint64_t>(size));
}

// ── Registry ─────────────────────────────────────────────────────────────────

namespace {

struct registry_entry {
  std::filesystem::path root;
  std::weak_ptr<file_system> fs;
  const file_system* raw = nullptr;
};

bison::synchronized<std::vector<registry_entry>>& registry() {
  static bison::synchronized<std::vector<registry_entry>> instance;
  return instance;
}

/// @brief Root-relative remainder of @p abs under @p root, or nullopt.
std::optional<std::string> relative_under(const std::filesystem::path& abs, const std::filesystem::path& root) {
  auto a = abs.begin();
  for (auto r = root.begin(); r != root.end(); ++r) {
    if (r->empty())
      continue; // trailing separator
    if (a == abs.end() || *a != *r)
      return std::nullopt;
    ++a;
  }
  std::string rel;
  for (; a != abs.end(); ++a) {
    if (a->empty())
      continue;
    if (!rel.empty())
      rel += '/';
    rel += a->generic_string();
  }
  return rel;
}

} // namespace

// ── file_system ──────────────────────────────────────────────────────────────

struct file_system::state {
  std::vector<mount_source_ptr> mounts; // newest first
  filter_fn filter;
  hint_fn hint;
};

file_system::file_system(std::filesystem::path root)
    : root_(normal_abs(root)), state_(std::make_shared<const state>()) {}

file_system::~file_system() {
  unregister_root();
}

void file_system::register_root() {
  auto reg = registry().wlock();
  reg->push_back({root_, weak_from_this(), this});
  registered_ = true;
}

void file_system::unregister_root() {
  if (!registered_)
    return;
  auto reg = registry().wlock();
  reg->erase(
      std::remove_if(reg->begin(), reg->end(), [this](const registry_entry& e) { return e.raw == this; }),
      reg->end());
  registered_ = false;
}

std::shared_ptr<const file_system::state> file_system::snapshot() const {
  return *state_.rlock();
}

void file_system::mount(mount_source_ptr src) {
  if (!src)
    return;
  auto lk = state_.wlock();
  auto next = std::make_shared<state>(**lk);
  next->mounts.erase(
      std::remove_if(
          next->mounts.begin(), next->mounts.end(), [&](const mount_source_ptr& m) { return m->name() == src->name(); }),
      next->mounts.end());
  next->mounts.insert(next->mounts.begin(), std::move(src));
  *lk = std::move(next);
}

bool file_system::unmount(const std::string& name) {
  auto lk = state_.wlock();
  auto next = std::make_shared<state>(**lk);
  const auto before = next->mounts.size();
  next->mounts.erase(
      std::remove_if(
          next->mounts.begin(), next->mounts.end(), [&](const mount_source_ptr& m) { return m->name() == name; }),
      next->mounts.end());
  if (next->mounts.size() == before)
    return false;
  *lk = std::move(next);
  return true;
}

std::vector<std::string> file_system::mounted() const {
  std::vector<std::string> out;
  for (const auto& m : snapshot()->mounts)
    out.push_back(m->name());
  return out;
}

mount_source_ptr file_system::find_mount(const std::string& name) const {
  for (const auto& m : snapshot()->mounts)
    if (m->name() == name)
      return m;
  return nullptr;
}

void file_system::set_filter(filter_fn filter) {
  auto lk = state_.wlock();
  auto next = std::make_shared<state>(**lk);
  next->filter = std::move(filter);
  *lk = std::move(next);
}

void file_system::set_missing_hint(hint_fn hint) {
  auto lk = state_.wlock();
  auto next = std::make_shared<state>(**lk);
  next->hint = std::move(hint);
  *lk = std::move(next);
}

std::string file_system::describe_missing(const std::string& rel_in) const {
  const std::string rel = vfs::normalize(rel_in);
  auto snap = snapshot();
  if (snap->filter)
    if (auto refused = snap->filter(rel))
      return *refused;
  return snap->hint && !rel.empty() ? snap->hint(rel) : std::string{};
}

file_reader_ptr file_system::open(const std::string& rel_in) const {
  const std::string rel = vfs::normalize(rel_in);
  if (rel.empty())
    return nullptr;
  auto snap = snapshot();
  if (snap->filter) {
    if (auto refused = snap->filter(rel)) {
      *last_filter_error_.wlock() = *refused;
      return nullptr;
    }
  }
  for (const auto& m : snap->mounts)
    if (m->contains(rel))
      return m->open(rel);
  return open_disk_file(root_ / std::filesystem::path(rel));
}

std::optional<std::string> file_system::read_all(const std::string& rel) const {
  auto r = open(rel);
  if (!r)
    return std::nullopt;
  std::string out;
  out.resize(static_cast<std::size_t>(r->size()));
  std::size_t got = 0;
  while (got < out.size()) {
    const auto n = r->read(out.data() + got, out.size() - got);
    if (n == 0)
      break;
    got += n;
  }
  if (got != out.size())
    return std::nullopt;
  return out;
}

bool file_system::exists(const std::string& rel_in) const {
  const std::string rel = vfs::normalize(rel_in);
  if (rel.empty())
    return false;
  for (const auto& m : snapshot()->mounts)
    if (m->contains(rel))
      return true;
  std::error_code ec;
  return std::filesystem::exists(root_ / std::filesystem::path(rel), ec);
}

bool file_system::is_directory(const std::string& rel_in) const {
  const std::string rel = vfs::normalize(rel_in);
  if (rel.empty())
    return false;
  const std::string prefix = rel + "/";
  for (const auto& m : snapshot()->mounts)
    for (const auto& e : m->entries())
      if (e.compare(0, prefix.size(), prefix) == 0)
        return true;
  std::error_code ec;
  return std::filesystem::is_directory(root_ / std::filesystem::path(rel), ec);
}

std::string file_system::source_of(const std::string& rel_in) const {
  const std::string rel = vfs::normalize(rel_in);
  for (const auto& m : snapshot()->mounts)
    if (m->contains(rel))
      return m->name();
  return {};
}

std::vector<std::string> file_system::list(const std::string& dir_in) const {
  std::string dir = dir_in.empty() ? std::string{} : vfs::normalize(dir_in);
  if (!dir_in.empty() && dir.empty())
    return {};
  const std::string prefix = dir.empty() ? std::string{} : dir + "/";
  std::set<std::string> names;
  for (const auto& m : snapshot()->mounts) {
    for (const auto& e : m->entries()) {
      if (e.compare(0, prefix.size(), prefix) != 0)
        continue;
      const auto rest = e.substr(prefix.size());
      const auto slash = rest.find('/');
      names.insert(slash == std::string::npos ? rest : rest.substr(0, slash + 1));
    }
  }
  std::error_code ec;
  const auto disk_dir = root_ / std::filesystem::path(dir);
  for (std::filesystem::directory_iterator it(disk_dir, ec), end; !ec && it != end; it.increment(ec)) {
    auto name = it->path().filename().generic_string();
    if (it->is_directory(ec))
      name += '/';
    names.insert(name);
  }
  return {names.begin(), names.end()};
}

std::string file_system::last_filter_error() const {
  return *last_filter_error_.rlock();
}

// ── vfs:: free functions ─────────────────────────────────────────────────────

namespace vfs {

std::string normalize(const std::string& rel) {
  if (rel.empty())
    return {};
  std::string s = rel;
  std::replace(s.begin(), s.end(), '\\', '/');
  if (s.front() == '/' || (s.size() > 1 && s[1] == ':'))
    return {};
  std::vector<std::string> parts;
  std::size_t start = 0;
  while (start <= s.size()) {
    const auto slash = s.find('/', start);
    const auto part = s.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
    if (part == "..")
      return {};
    if (!part.empty() && part != ".")
      parts.push_back(part);
    if (slash == std::string::npos)
      break;
    start = slash + 1;
  }
  std::string out;
  for (const auto& p : parts) {
    if (!out.empty())
      out += '/';
    out += p;
  }
  return out;
}

std::pair<file_system_ptr, std::string> route(const std::filesystem::path& path) {
  const auto abs = normal_abs(path);
  // Declared before the lock: if `best` held the last reference, its
  // destructor (which takes the registry's write lock) must run after the
  // read lock is released.
  file_system_ptr best;
  std::string best_rel;
  std::size_t best_len = 0;
  auto reg = registry().rlock();
  // Newest registration wins; the longest matching root wins over a shorter one.
  for (auto it = reg->rbegin(); it != reg->rend(); ++it) {
    auto rel = relative_under(abs, it->root);
    if (!rel || rel->empty())
      continue;
    const auto len = it->root.native().size();
    if (best && len <= best_len)
      continue;
    if (auto fs = it->fs.lock()) {
      best = std::move(fs);
      best_rel = *rel;
      best_len = len;
    }
  }
  reg.unlock();
  return {best, best_rel};
}

file_reader_ptr open(const std::filesystem::path& path) {
  auto [fs, rel] = route(path);
  if (fs)
    return fs->open(rel);
  return open_disk_file(path);
}

std::optional<std::string> read_all(const std::filesystem::path& path) {
  auto [fs, rel] = route(path);
  if (fs)
    return fs->read_all(rel);
  auto r = open_disk_file(path);
  if (!r)
    return std::nullopt;
  std::string out(static_cast<std::size_t>(r->size()), '\0');
  std::size_t got = 0;
  while (got < out.size()) {
    const auto n = r->read(out.data() + got, out.size() - got);
    if (n == 0)
      break;
    got += n;
  }
  if (got != out.size())
    return std::nullopt;
  return out;
}

std::size_t read_prefix(const std::filesystem::path& path, void* out, std::size_t n) {
  auto r = open(path);
  if (!r)
    return 0;
  std::size_t got = 0;
  while (got < n) {
    const auto k = r->read(static_cast<char*>(out) + got, n - got);
    if (k == 0)
      break;
    got += k;
  }
  return got;
}

bool exists(const std::filesystem::path& path) {
  auto [fs, rel] = route(path);
  if (fs)
    return fs->exists(rel);
  std::error_code ec;
  return std::filesystem::exists(path, ec);
}

bool is_directory(const std::filesystem::path& path) {
  auto [fs, rel] = route(path);
  if (fs)
    return fs->is_directory(rel);
  std::error_code ec;
  return std::filesystem::is_directory(path, ec);
}

std::optional<std::uint64_t> file_size(const std::filesystem::path& path) {
  auto r = open(path);
  if (!r)
    return std::nullopt;
  return r->size();
}

std::string describe_missing(const std::filesystem::path& path) {
  auto [fs, rel] = route(path);
  if (!fs)
    return {};
  const std::string why = fs->describe_missing(rel);
  return why.empty() ? why : " (" + why + ")";
}

} // namespace vfs

} // namespace bdg::genie
