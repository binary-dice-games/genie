// MIT License © 2026 Binary Dice Games
/// @file memory_source.hpp
/// @brief In-memory `mount_source` for packaging tests.
#pragma once

#include "src/packaging/vfs.hpp"

#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace bdg::genie::testing {

/// @brief A read-only `file_reader` over an owned string.
class string_reader : public file_reader {
 public:
  explicit string_reader(std::string data) : data_(std::move(data)) {}
  std::size_t read(void* out, std::size_t n) override {
    const auto k = std::min<std::size_t>(n, data_.size() - pos_);
    std::memcpy(out, data_.data() + pos_, k);
    pos_ += k;
    return k;
  }
  bool seek(std::uint64_t off) override {
    if (off > data_.size())
      return false;
    pos_ = static_cast<std::size_t>(off);
    return true;
  }
  std::uint64_t tell() const override { return pos_; }
  std::uint64_t size() const override { return data_.size(); }

 private:
  std::string data_;
  std::size_t pos_ = 0;
};

/// @brief Mountable map of path -> contents.
class memory_source : public mount_source {
 public:
  memory_source(std::string name, std::map<std::string, std::string> files)
      : name_(std::move(name)), files_(std::move(files)) {}
  const std::string& name() const override { return name_; }
  bool contains(const std::string& rel) const override { return files_.count(rel) != 0; }
  file_reader_ptr open(const std::string& rel) const override {
    auto it = files_.find(rel);
    return it == files_.end() ? nullptr : std::make_unique<string_reader>(it->second);
  }
  std::vector<std::string> entries() const override {
    std::vector<std::string> out;
    for (const auto& [k, v] : files_)
      out.push_back(k);
    return out;
  }

 private:
  std::string name_;
  std::map<std::string, std::string> files_;
};

} // namespace bdg::genie::testing
