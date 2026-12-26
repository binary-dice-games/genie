// MIT License © 2026 Binary Dice Games
/// @file import_merge.cpp
#include "src/toolchains/import_merge.hpp"

#include "src/toolchains/file_hash.hpp"
#include "src/toolchains/meta_merge.hpp"

#include <algorithm>
#include <fstream>
#include <set>
#include <system_error>

namespace bdg::genie::toolchains {

namespace {

namespace fs = std::filesystem;
using ojson = nlohmann::ordered_json;

constexpr const char* kPartial = ".importing"; ///< Of files being written.

std::optional<ojson> read_document(const fs::path& file) {
  std::ifstream in(file, std::ios::binary);
  if (!in)
    return std::nullopt;
  auto doc = ojson::parse(in, nullptr, /*allow_exceptions=*/false);
  return doc.is_object() ? std::optional{std::move(doc)} : std::nullopt;
}

bool is_meta(const std::string& path) {
  return fs::path(path).extension() == ".meta";
}

const import_lock::output* find_output(const import_lock* lock, const std::string& path) {
  if (lock)
    for (const auto& o : lock->outputs)
      if (o.path == path)
        return &o;
  return nullptr;
}

std::string joined(const std::vector<std::string>& items) {
  std::string out;
  for (const auto& item : items)
    out += (out.empty() ? "" : ", ") + item;
  return out;
}

/// Plans one `.meta`. @p theirs is empty when the import no longer writes it.
bool plan_meta(const import_merge_input& in, const std::string& path, const std::optional<ojson>& theirs,
    import_merge_plan& plan, std::string& error) {
  const fs::path file = in.assets_dir / path;
  std::error_code ec;
  if (!fs::exists(file, ec)) {
    if (theirs)
      plan.writes.push_back({path, std::nullopt});
    return true;
  }
  const auto mine = read_document(file);
  if (!mine) {
    error = path + " is not a JSON object";
    return false;
  }
  const auto* last = find_output(in.base, path);
  std::optional<ojson> base;
  if (last && !last->document.empty())
    base = ojson::parse(last->document);

  ojson merged;
  std::vector<std::string> kept;
  if (in.overwrite_edits && theirs) {
    if (mine->contains("import"))
      merged["import"] = (*mine)["import"];
    merged.update(*theirs);
  } else {
    merged = merge_meta(base, *mine, theirs.value_or(ojson::object()), kept);
  }
  if (!theirs && path != in.owner && !merged.empty()) {
    plan.warnings.push_back(path + " is no longer generated; kept, because it was edited");
    return true;
  }
  if (!kept.empty() && !base) {
    plan.conflicts.push_back(path + " (" + joined(kept) + ")");
    return true;
  }
  if (!kept.empty())
    plan.warnings.push_back(path + ": kept your edits of " + joined(kept) + " over the import's");
  if (merged.empty())
    plan.deletes.push_back(path);
  else if (theirs && same_json(merged, *theirs) && !same_json(merged, *mine))
    plan.writes.push_back({path, std::nullopt});
  else if (!same_json(merged, *mine))
    plan.writes.push_back({path, merged.dump(2) + "\n"});
  return true;
}

} // namespace

bool plan_import_merge(const import_merge_input& in, import_merge_plan& plan, std::string& error) {
  std::vector<std::string> staged;
  try {
    if (fs::exists(in.staging_dir))
      for (const auto& e : fs::recursive_directory_iterator(in.staging_dir)) {
        if (e.is_symlink()) {
          error = "the importer wrote a link: " + e.path().filename().string();
          return false;
        }
        if (e.is_regular_file())
          staged.push_back(e.path().lexically_relative(in.staging_dir).generic_string());
      }
  } catch (const fs::filesystem_error& e) {
    error = e.what();
    return false;
  }
  std::sort(staged.begin(), staged.end());

  std::error_code ec;
  for (const std::string& path : staged) {
    const fs::path from = in.staging_dir / path;
    const fs::path to = in.assets_dir / path;
    if (!path_inside(in.assets_dir, to)) {
      error = path + " leads outside the assets directory";
      return false;
    }
    if (fs::path(path).extension() == ".info") { // the user's, once written
      if (!fs::exists(to, ec))
        plan.writes.push_back({path, std::nullopt});
      continue;
    }
    if (is_meta(path)) {
      const auto theirs = read_document(from);
      if (!theirs) {
        error = "the importer wrote a malformed " + path;
        return false;
      }
      if (!plan_meta(in, path, theirs, plan, error))
        return false;
      plan.outputs.push_back({path, {}, theirs->dump()});
      continue;
    }
    const std::string theirs = portable_file_hash(from);
    if (theirs.empty()) {
      error = "cannot read the generated " + path;
      return false;
    }
    plan.outputs.push_back({path, theirs, {}});
    const auto* last = find_output(in.base, path);
    if (!fs::exists(to, ec)) {
      plan.writes.push_back({path, std::nullopt});
      continue;
    }
    const std::string mine = portable_file_hash(to);
    if (mine == theirs || (last && last->hash == theirs && !in.overwrite_edits))
      continue;
    if (in.overwrite_edits || (last && last->hash == mine))
      plan.writes.push_back({path, std::nullopt});
    else
      plan.conflicts.push_back(path);
  }

  // What the last import wrote and this one does not.
  for (const auto& last : in.base ? in.base->outputs : std::vector<import_lock::output>{}) {
    if (std::binary_search(staged.begin(), staged.end(), last.path) || !fs::exists(in.assets_dir / last.path, ec))
      continue;
    if (is_meta(last.path)) {
      if (!plan_meta(in, last.path, std::nullopt, plan, error))
        return false;
    } else if (portable_file_hash(in.assets_dir / last.path) == last.hash) {
      plan.deletes.push_back(last.path);
    } else {
      plan.warnings.push_back(last.path + " is no longer generated; kept, because it was edited");
    }
  }
  return true;
}

bool write_text_atomically(const fs::path& file, const std::string& text, std::string& error) {
  fs::path partial = file;
  partial += kPartial;
  std::error_code ec;
  {
    std::ofstream out(partial, std::ios::binary | std::ios::trunc);
    out << text;
    out.close();
    if (!out) {
      error = "cannot write " + file.string();
      fs::remove(partial, ec);
      return false;
    }
  }
  fs::rename(partial, file, ec);
  if (ec) {
    error = "cannot write " + file.string() + ": " + ec.message();
    fs::remove(partial, ec);
    return false;
  }
  return true;
}

bool apply_import_merge(const import_merge_input& in, const import_merge_plan& plan, std::string& error) {
  std::error_code ec;
  for (const bool metas : {false, true}) { // the files a .meta names first
    for (const auto& w : plan.writes) {
      if (is_meta(w.path) != metas)
        continue;
      const fs::path to = in.assets_dir / w.path;
      fs::create_directories(to.parent_path(), ec);
      if (w.text) {
        if (!write_text_atomically(to, *w.text, error))
          return false;
        continue;
      }
      fs::path partial = to;
      partial += kPartial;
      fs::copy_file(in.staging_dir / w.path, partial, fs::copy_options::overwrite_existing, ec);
      if (!ec)
        fs::rename(partial, to, ec);
      if (ec) {
        error = "cannot write " + to.string() + ": " + ec.message();
        fs::remove(partial, ec);
        return false;
      }
    }
  }
  std::set<fs::path> folders;
  for (const auto& path : plan.deletes) {
    fs::remove(in.assets_dir / path, ec);
    folders.insert(fs::path(path).parent_path());
  }
  for (const auto& folder : folders)
    if (!folder.empty() && fs::is_empty(in.assets_dir / folder, ec) && !ec)
      fs::remove(in.assets_dir / folder, ec);
  return true;
}

} // namespace bdg::genie::toolchains
