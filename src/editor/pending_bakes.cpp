// MIT License © 2026 Binary Dice Games
/// @file pending_bakes.cpp
#include "src/editor/pending_bakes.hpp"

#include <fstream>
#include <iterator>
#include <system_error>

namespace bdg::genie {

namespace fs = std::filesystem;

namespace {

std::string read_text(const fs::path& file) {
  std::ifstream in(file, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

/// Last write time, or the clock's minimum for a missing file.
fs::file_time_type time_of(const fs::path& file) {
  std::error_code ec;
  const auto t = fs::last_write_time(file, ec);
  return ec ? fs::file_time_type::min() : t;
}

} // namespace

void pending_bakes::note_edit(const entry& e, const std::string& previous) {
  std::lock_guard<std::mutex> lock(mtx_);
  auto it = records_.find(e.meta);
  if (it == records_.end())
    it = records_.emplace(e.meta, record{e, previous}).first;
  // Back to what is baked (an undo): nothing left to do. Not while a bake
  // runs, which may be writing the intermediate text.
  if (!baking_ && read_text(e.meta) == it->second.baked_text)
    records_.erase(it);
}

std::vector<pending_bakes::entry> pending_bakes::pending() {
  std::lock_guard<std::mutex> lock(mtx_);
  prune();
  std::vector<entry> out;
  for (const auto& [meta, r] : records_)
    out.push_back(r.info);
  return out;
}

bool pending_bakes::contains(const std::string& asset) {
  const std::string file = asset.substr(0, asset.find('#'));
  for (const entry& e : pending())
    if (e.asset == file)
      return true;
  return false;
}

void pending_bakes::begin_bake() {
  std::lock_guard<std::mutex> lock(mtx_);
  prune();
  baking_ = true;
  snapshots_.clear();
  for (const auto& [meta, r] : records_)
    snapshots_[meta] = {read_text(meta), time_of(r.info.baked)};
}

void pending_bakes::end_bake() {
  std::lock_guard<std::mutex> lock(mtx_);
  baking_ = false;
  for (auto it = records_.begin(); it != records_.end();) {
    auto snap = snapshots_.find(it->first);
    const bool rebaked = snap != snapshots_.end() && time_of(it->second.info.baked) != snap->second.baked_time;
    const std::string text = read_text(it->first);
    if (rebaked && text == snap->second.text) {
      it = records_.erase(it);
      continue;
    }
    // Edited while the bake ran: keep it newer than the baked file, so
    // prune() does not take it for baked.
    if (rebaked)
      it->second.baked_text = snap->second.text;
    if (snap == snapshots_.end() || rebaked) {
      std::error_code ec;
      fs::last_write_time(it->first, fs::file_time_type::clock::now(), ec);
    }
    ++it;
  }
  snapshots_.clear();
}

void pending_bakes::prune() {
  if (baking_)
    return;
  std::erase_if(records_, [](const auto& item) {
    const fs::file_time_type baked = time_of(item.second.info.baked);
    return baked > time_of(item.first);
  });
}

} // namespace bdg::genie
