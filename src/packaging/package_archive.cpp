// MIT License © 2026 Binary Dice Games
/**
 * @file package_archive.cpp
 * @brief `.package` reading (immutable index, per-reader handles, streaming
 *        inflate) and writing (temp file + rename, raw entry copy).
 */
#include "src/packaging/package_archive.hpp"

#include "src/bison/bison_sync.hpp"

#include <miniz.h>
#include <miniz_tinfl.h>
#include <miniz_zip.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>
#include <tuple>

namespace bdg::genie {

namespace {

// ── Helpers ──────────────────────────────────────────────────────────────────

std::string lower_ext(const std::string& path) {
  const auto dot = path.find_last_of('.');
  const auto slash = path.find_last_of('/');
  if (dot == std::string::npos || (slash != std::string::npos && dot < slash))
    return {};
  std::string ext = path.substr(dot + 1);
  std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
  return ext;
}

std::uint16_t le16(const unsigned char* p) {
  return static_cast<std::uint16_t>(p[0] | (p[1] << 8));
}

// ── Readers ──────────────────────────────────────────────────────────────────

/// @brief Base reader over one entry: tracks the CRC of a sequential read.
class entry_reader : public file_reader {
 public:
  entry_reader(std::ifstream&& in, const package_entry& e) : in_(std::move(in)), entry_(e) {}

  std::uint64_t tell() const override { return pos_; }
  std::uint64_t size() const override { return entry_.uncomp_size; }

  std::size_t read(void* out, std::size_t n) override {
    if (failed_ || n == 0 || pos_ >= entry_.uncomp_size)
      return 0;
    n = static_cast<std::size_t>(std::min<std::uint64_t>(n, entry_.uncomp_size - pos_));
    const std::size_t got = produce(static_cast<unsigned char*>(out), n);
    if (got == 0) {
      failed_ = true;
      return 0;
    }
    if (crc_tracking_)
      crc_ = static_cast<std::uint32_t>(mz_crc32(crc_, static_cast<const unsigned char*>(out), got));
    pos_ += got;
    if (pos_ == entry_.uncomp_size && crc_tracking_ && crc_ != entry_.crc32) {
      failed_ = true; // corrupt: fail the read that would complete the entry
      return 0;
    }
    return got;
  }

 protected:
  /// @brief Produce exactly @p n bytes at the current position (0 on error).
  virtual std::size_t produce(unsigned char* out, std::size_t n) = 0;

  std::ifstream in_;
  package_entry entry_;
  std::uint64_t pos_ = 0;
  bool crc_tracking_ = true;
  std::uint32_t crc_ = MZ_CRC32_INIT;
  bool failed_ = false;
};

class stored_reader : public entry_reader {
 public:
  using entry_reader::entry_reader;

  bool seek(std::uint64_t offset) override {
    if (offset > entry_.uncomp_size)
      return false;
    if (offset != pos_)
      crc_tracking_ = false;
    pos_ = offset;
    return true;
  }

 protected:
  std::size_t produce(unsigned char* out, std::size_t n) override {
    in_.clear();
    in_.seekg(static_cast<std::streamoff>(entry_.data_offset + pos_));
    in_.read(reinterpret_cast<char*>(out), static_cast<std::streamsize>(n));
    return static_cast<std::size_t>(in_.gcount()) == n ? n : 0;
  }
};

class deflate_reader : public entry_reader {
 public:
  deflate_reader(std::ifstream&& in, const package_entry& e) : entry_reader(std::move(in), e) { restart(); }

  bool seek(std::uint64_t offset) override {
    if (offset > entry_.uncomp_size)
      return false;
    if (offset == pos_)
      return true;
    crc_tracking_ = false;
    if (offset < pos_)
      restart();
    std::array<unsigned char, 16 * 1024> skip{};
    while (pos_ < offset) {
      const auto k = static_cast<std::size_t>(std::min<std::uint64_t>(skip.size(), offset - pos_));
      if (produce(skip.data(), k) != k)
        return false;
      pos_ += k;
    }
    return true;
  }

 protected:
  std::size_t produce(unsigned char* out, std::size_t n) override {
    std::size_t done = 0;
    while (done < n) {
      if (avail_ > 0) {
        const std::size_t k = std::min({avail_, n - done, std::size_t(TINFL_LZ_DICT_SIZE) - dict_read_});
        std::memcpy(out + done, dict_.data() + dict_read_, k);
        dict_read_ = (dict_read_ + k) & (TINFL_LZ_DICT_SIZE - 1);
        avail_ -= k;
        done += k;
        continue;
      }
      if (status_ == TINFL_STATUS_DONE)
        return 0; // ran out of data before the declared size
      if (!inflate_more())
        return 0;
    }
    return done;
  }

 private:
  void restart() {
    tinfl_init(&inflator_);
    in_.clear();
    in_.seekg(static_cast<std::streamoff>(entry_.data_offset));
    comp_left_ = entry_.comp_size;
    in_pos_ = in_len_ = 0;
    dict_write_ = dict_read_ = avail_ = 0;
    status_ = TINFL_STATUS_NEEDS_MORE_INPUT;
    pos_ = 0;
  }

  bool inflate_more() {
    if (in_pos_ == in_len_ && comp_left_ > 0) {
      const auto k = static_cast<std::size_t>(std::min<std::uint64_t>(in_buf_.size(), comp_left_));
      in_.read(reinterpret_cast<char*>(in_buf_.data()), static_cast<std::streamsize>(k));
      if (static_cast<std::size_t>(in_.gcount()) != k)
        return false;
      in_pos_ = 0;
      in_len_ = k;
      comp_left_ -= k;
    }
    size_t in_bytes = in_len_ - in_pos_;
    size_t out_bytes = TINFL_LZ_DICT_SIZE - dict_write_;
    const mz_uint32 flags = comp_left_ > 0 ? TINFL_FLAG_HAS_MORE_INPUT : 0;
    status_ = tinfl_decompress(&inflator_, in_buf_.data() + in_pos_, &in_bytes, dict_.data(), dict_.data() + dict_write_,
        &out_bytes, flags);
    in_pos_ += in_bytes;
    dict_write_ = (dict_write_ + out_bytes) & (TINFL_LZ_DICT_SIZE - 1);
    avail_ += out_bytes;
    if (status_ < TINFL_STATUS_DONE)
      return false;
    if (status_ == TINFL_STATUS_DONE)
      return out_bytes > 0 || avail_ > 0;
    return out_bytes > 0 || in_bytes > 0;
  }

  tinfl_decompressor inflator_{};
  std::array<unsigned char, TINFL_LZ_DICT_SIZE> dict_{};
  std::array<unsigned char, 16 * 1024> in_buf_{};
  std::size_t in_pos_ = 0;
  std::size_t in_len_ = 0;
  std::uint64_t comp_left_ = 0;
  std::size_t dict_write_ = 0;
  std::size_t dict_read_ = 0;
  std::size_t avail_ = 0;
  tinfl_status status_ = TINFL_STATUS_NEEDS_MORE_INPUT;
};

// ── Process-wide archive cache ───────────────────────────────────────────────

using cache_key = std::tuple<std::string, std::uint64_t, std::int64_t>;

bison::synchronized<std::map<cache_key, std::weak_ptr<const package_archive>>>& archive_cache() {
  static bison::synchronized<std::map<cache_key, std::weak_ptr<const package_archive>>> instance;
  return instance;
}

void set_error(std::string* error, const std::string& message) {
  if (error)
    *error = message;
}

} // namespace

// ── package_archive ──────────────────────────────────────────────────────────

std::shared_ptr<const package_archive> package_archive::open_file(const std::filesystem::path& file, std::string* error) {
  std::error_code ec;
  auto canonical = std::filesystem::weakly_canonical(file, ec);
  if (ec)
    canonical = file;
  const auto size = std::filesystem::file_size(canonical, ec);
  if (ec) {
    set_error(error, "package not found: " + file.string());
    return nullptr;
  }
  const auto mtime = std::filesystem::last_write_time(canonical, ec).time_since_epoch().count();
  const cache_key key{canonical.string(), static_cast<std::uint64_t>(size), static_cast<std::int64_t>(mtime)};
  {
    auto cache = archive_cache().rlock();
    auto it = cache->find(key);
    if (it != cache->end())
      if (auto live = it->second.lock())
        return live;
  }
  auto archive = std::make_shared<package_archive>();
  if (!archive->load(canonical, error))
    return nullptr;
  auto cache = archive_cache().wlock();
  for (auto it = cache->begin(); it != cache->end();)
    it = it->second.expired() ? cache->erase(it) : std::next(it);
  (*cache)[key] = archive;
  return archive;
}

bool package_archive::load(const std::filesystem::path& file, std::string* error) {
  file_ = file;
  mz_zip_archive zip{};
  if (!mz_zip_reader_init_file(&zip, file.string().c_str(), 0)) {
    set_error(error, "not a valid package (zip): " + file.string());
    return false;
  }
  std::ifstream in(file, std::ios::binary);
  bool ok = static_cast<bool>(in);
  const mz_uint count = mz_zip_reader_get_num_files(&zip);
  for (mz_uint i = 0; ok && i < count; ++i) {
    mz_zip_archive_file_stat st{};
    if (!mz_zip_reader_file_stat(&zip, i, &st)) {
      set_error(error, "corrupt package directory: " + file.string());
      ok = false;
      break;
    }
    if (st.m_is_directory)
      continue;
    const std::string name = st.m_filename;
    if (vfs::normalize(name) != name || name.find('\\') != std::string::npos) {
      set_error(error, "unsafe entry name '" + name + "' in package: " + file.string());
      ok = false;
      break;
    }
    if (st.m_is_encrypted || !st.m_is_supported || (st.m_method != 0 && st.m_method != MZ_DEFLATED)) {
      set_error(error, "unsupported entry '" + name + "' in package: " + file.string());
      ok = false;
      break;
    }
    std::array<unsigned char, 30> local{};
    in.seekg(static_cast<std::streamoff>(st.m_local_header_ofs));
    in.read(reinterpret_cast<char*>(local.data()), local.size());
    if (in.gcount() != static_cast<std::streamsize>(local.size()) || local[0] != 'P' || local[1] != 'K' ||
        local[2] != 3 || local[3] != 4) {
      set_error(error, "corrupt local header for '" + name + "' in package: " + file.string());
      ok = false;
      break;
    }
    package_entry e;
    e.path = name;
    e.index = i;
    e.data_offset = st.m_local_header_ofs + local.size() + le16(&local[26]) + le16(&local[28]);
    e.comp_size = st.m_comp_size;
    e.uncomp_size = st.m_uncomp_size;
    e.method = st.m_method;
    e.crc32 = st.m_crc32;
    if (!entries_.emplace(name, e).second) {
      set_error(error, "duplicate entry '" + name + "' in package: " + file.string());
      ok = false;
      break;
    }
  }
  mz_zip_reader_end(&zip);
  if (!ok)
    return false;

  name_ = file.stem().string();
  if (entries_.count(kPackageManifestPath)) {
    file_reader_ptr r = open(std::string(kPackageManifestPath));
    std::string text(r ? static_cast<std::size_t>(r->size()) : 0, '\0');
    if (!r || r->read(text.data(), text.size()) != text.size()) {
      set_error(error, "corrupt manifest in package: " + file.string());
      return false;
    }
    manifest_text_ = std::move(text);
    try {
      auto j = nlohmann::json::parse(manifest_text_);
      if (j.contains("name") && j["name"].is_string() && !j["name"].get<std::string>().empty())
        name_ = j["name"].get<std::string>();
      build_id_ = j.value("build_id", std::string{});
      format_ = j.value("format", 0);
    } catch (const std::exception&) {
      set_error(error, "invalid manifest in package: " + file.string());
      return false;
    }
  }
  return true;
}

bool package_archive::contains(const std::string& rel) const {
  return rel != kPackageManifestPath && entries_.count(rel) != 0;
}

const package_entry* package_archive::entry(const std::string& rel) const {
  auto it = entries_.find(rel);
  return it == entries_.end() ? nullptr : &it->second;
}

file_reader_ptr package_archive::open(const std::string& rel) const {
  const auto* e = entry(rel);
  if (!e)
    return nullptr;
  std::ifstream in(file_, std::ios::binary);
  if (!in)
    return nullptr;
  if (e->method == 0)
    return std::make_unique<stored_reader>(std::move(in), *e);
  return std::make_unique<deflate_reader>(std::move(in), *e);
}

std::vector<std::string> package_archive::entries() const {
  std::vector<std::string> out;
  out.reserve(entries_.size());
  for (const auto& [path, e] : entries_)
    if (path != kPackageManifestPath)
      out.push_back(path);
  std::sort(out.begin(), out.end());
  return out;
}

// ── Compression policy ───────────────────────────────────────────────────────

bool must_store(const std::string& path) {
  static const char* kStreamed[] = {"ogg", "mp3", "flac", "wav", "mp4", "webm", "avi", "ogv"};
  const auto ext = lower_ext(path);
  return std::any_of(std::begin(kStreamed), std::end(kStreamed), [&](const char* s) { return ext == s; });
}

package_compression auto_compression(const std::string& path) {
  static const char* kCompressed[] = {"png", "jpg", "jpeg", "webp", "spv"};
  const auto ext = lower_ext(path);
  if (must_store(path) ||
      std::any_of(std::begin(kCompressed), std::end(kCompressed), [&](const char* s) { return ext == s; }))
    return package_compression::store;
  return package_compression::deflate;
}

// ── package_writer ───────────────────────────────────────────────────────────

struct package_writer::impl {
  std::filesystem::path target;
  std::filesystem::path temp;
  mz_zip_archive zip{};
  bool open = false;
  bool finished = false;  // finished but not committed: the temp file is complete
  bool committed = false;
  std::map<std::string, std::unique_ptr<mz_zip_archive>> sources; // by package file
  std::set<std::string> names;

  ~impl() {
    for (auto& [file, src] : sources)
      mz_zip_reader_end(src.get());
    if (open)
      mz_zip_writer_end(&zip);
    if (!committed) {
      std::error_code ec;
      std::filesystem::remove(temp, ec);
    }
  }

  mz_zip_archive* source(const std::filesystem::path& file) {
    auto it = sources.find(file.string());
    if (it != sources.end())
      return it->second.get();
    auto src = std::make_unique<mz_zip_archive>();
    std::memset(src.get(), 0, sizeof(mz_zip_archive));
    if (!mz_zip_reader_init_file(src.get(), file.string().c_str(), 0))
      return nullptr;
    return sources.emplace(file.string(), std::move(src)).first->second.get();
  }

  void claim(const std::string& path) {
    if (vfs::normalize(path) != path)
      throw std::runtime_error("genie::package_writer: unsafe entry path '" + path + "'");
    if (!names.insert(path).second)
      throw std::runtime_error("genie::package_writer: duplicate entry '" + path + "'");
  }
};

package_writer::package_writer(std::filesystem::path target) : impl_(std::make_unique<impl>()) {
  impl_->target = std::move(target);
  impl_->temp = impl_->target;
  impl_->temp += ".tmp";
  std::error_code ec;
  std::filesystem::create_directories(impl_->target.parent_path(), ec);
  std::filesystem::remove(impl_->temp, ec);
  if (!mz_zip_writer_init_file(&impl_->zip, impl_->temp.string().c_str(), 0))
    throw std::runtime_error("genie::package_writer: cannot create " + impl_->temp.string());
  impl_->open = true;
}

package_writer::~package_writer() = default;

void package_writer::add(const std::string& path, const std::string& data, package_compression compression) {
  impl_->claim(path);
  const mz_uint level =
      compression == package_compression::store ? static_cast<mz_uint>(MZ_NO_COMPRESSION) : static_cast<mz_uint>(MZ_DEFAULT_LEVEL);
  if (!mz_zip_writer_add_mem_ex(&impl_->zip, path.c_str(), data.data(), data.size(), nullptr, 0, level, 0, 0))
    throw std::runtime_error("genie::package_writer: failed to add '" + path + "'");
}

bool package_writer::copy_raw(const package_archive& source, const std::string& path) {
  const auto* e = source.entry(path);
  if (!e || impl_->names.count(path))
    return false;
  mz_zip_archive* src = impl_->source(source.file());
  if (!src)
    return false;
  if (!mz_zip_writer_add_from_zip_reader(&impl_->zip, src, e->index))
    return false;
  impl_->names.insert(path);
  return true;
}

void package_writer::finish(const std::string& manifest_json) {
  add(kPackageManifestPath, manifest_json, package_compression::deflate);
  const bool ok = mz_zip_writer_finalize_archive(&impl_->zip) && mz_zip_writer_end(&impl_->zip);
  impl_->open = false;
  for (auto& [file, src] : impl_->sources)
    mz_zip_reader_end(src.get());
  impl_->sources.clear();
  if (!ok) {
    std::error_code ec;
    std::filesystem::remove(impl_->temp, ec);
    throw std::runtime_error("genie::package_writer: failed to finish " + impl_->target.string());
  }
  impl_->finished = true;
}

void package_writer::commit() {
  if (!impl_->finished)
    throw std::runtime_error("genie::package_writer: commit() before finish() for " + impl_->target.string());
  std::error_code ec;
  std::filesystem::rename(impl_->temp, impl_->target, ec);
  if (ec) {
    // Windows cannot rename over an existing file that is open elsewhere;
    // remove the target first, then retry once.
    std::filesystem::remove(impl_->target, ec);
    std::filesystem::rename(impl_->temp, impl_->target, ec);
  }
  if (ec)
    throw std::runtime_error("genie::package_writer: cannot replace " + impl_->target.string());
  impl_->finished = false;
  impl_->committed = true;
}

const std::filesystem::path& package_writer::temp_file() const {
  return impl_->temp;
}

std::uint64_t package_writer::bytes_written() const {
  return impl_->open ? impl_->zip.m_archive_size : 0;
}

} // namespace bdg::genie
