// MIT License © 2026 Binary Dice Games
/// @file asset_processor.cpp
#include "src/toolchains/asset_processor.hpp"

#include "src/toolchains/asset_meta.hpp"
#include "src/toolchains/file_hash.hpp"
#include "src/toolchains/json_write.hpp"
#include "src/toolchains/thread_pool.hpp"
#include "src/toolchains/thumbnail.hpp"

#include "src/bison/bison_sync.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace bdg::genie::toolchains {

using namespace bdg::bison;

namespace {

constexpr const char* kCacheFileName = ".genie_asset_cache.json";

/// @brief One `<output_dir>/.genie_asset_cache.json` entry: the signature
///        the asset was last successfully baked from, and the output files
///        that bake produced (relative to `output_dir`) -- see
///        `asset_processor.hpp`'s class doc comment for the schema.
struct cache_entry {
  std::string signature;
  /// Hash of the same inputs' bytes: an asset whose timestamps changed but
  /// whose content did not (a fresh checkout, an unpacked release archive)
  /// stays up to date. Empty in caches written before it existed.
  std::string content;
  /// Hash of the outputs' bytes as baked: the editor's Save overwrites a
  /// baked file, which then is not this bake's any more.
  std::string output_content;
  std::vector<std::string> outputs;
};
using cache_map = std::unordered_map<std::string, cache_entry>;

/// @brief Rejects a `.meta`-declared source path that could escape the
///        assets directory: an absolute path, or one whose `".."`
///        components climb above the root (@p meta_rel is the `.meta`'s
///        path relative to it). `".."` within the tree lets a generator
///        such as the `tileset` toolchain read a sibling folder's images.
bool is_safe_source_path(const std::string& meta_rel, const std::string& rel) {
  const std::filesystem::path p{rel};
  if (p.is_absolute() || p.has_root_name() || p.has_root_directory())
    return false;
  bool climbs = false;
  for (const auto& part : p)
    climbs = climbs || part == "..";
  if (!climbs)
    return true;
  const auto joined = (std::filesystem::path{meta_rel}.parent_path() / p).lexically_normal();
  return !joined.empty() && *joined.begin() != "..";
}

/// @brief A change-detection signature over @p files: combines each file's
///        last-write time and size via FNV-1a. Order matters (callers
///        always pass the `.meta` file first, then its declared sources in
///        declaration order) so the same asset hashes identically run to
///        run.
///
/// A directory entry (a `.meta` source role naming a whole folder rather
/// than a single file -- e.g. `texture_atlas_toolchain`'s `"images"` role)
/// is handled specially: `std::filesystem::file_size()` on a directory is
/// undefined/throwing on most implementations, so instead of hashing the
/// directory's own metadata, this hashes a sorted listing of every
/// contained regular file's (filename, mtime, size) -- this is what makes
/// adding, removing, or editing a file *inside* a declared source directory
/// correctly invalidate the cache, not just editing the `.meta` itself.
/// Non-recursive, matching `texture_atlas_toolchain`'s own directory scan.
/// @throws std::filesystem::filesystem_error if any file/directory is missing.
std::string compute_signature(const std::vector<std::filesystem::path>& files) {
  uint64_t h = kFnvBasis;
  for (const auto& f : files) {
    if (std::filesystem::is_directory(f)) {
      std::vector<std::filesystem::directory_entry> entries;
      for (const auto& e : std::filesystem::directory_iterator(f)) {
        if (e.is_regular_file())
          entries.push_back(e);
      }
      std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
        return a.path().filename() < b.path().filename();
      });
      for (const auto& e : entries) {
        h = fnv_combine_string(h, e.path().filename().string());
        h = fnv_combine(h, static_cast<uint64_t>(e.last_write_time().time_since_epoch().count()));
        h = fnv_combine(h, static_cast<uint64_t>(e.file_size()));
      }
      continue;
    }
    auto wt = std::filesystem::last_write_time(f);
    h = fnv_combine(h, static_cast<uint64_t>(wt.time_since_epoch().count()));
    h = fnv_combine(h, static_cast<uint64_t>(std::filesystem::file_size(f)));
  }
  return hash_to_string(h);
}

/// @brief A content signature over @p files: like compute_signature(), with
///        each file's bytes in place of its last-write time and size.
/// @throws std::filesystem::filesystem_error or std::runtime_error when a
///         file or directory cannot be read.
std::string compute_content_hash(const std::vector<std::filesystem::path>& files) {
  uint64_t h = kFnvBasis;
  for (const auto& f : files) {
    if (std::filesystem::is_directory(f)) {
      std::vector<std::filesystem::path> entries;
      for (const auto& e : std::filesystem::directory_iterator(f)) {
        if (e.is_regular_file())
          entries.push_back(e.path());
      }
      std::sort(entries.begin(), entries.end(),
          [](const auto& a, const auto& b) { return a.filename() < b.filename(); });
      for (const auto& e : entries) {
        h = fnv_combine_string(h, e.filename().string());
        h = fnv_combine_file(h, e);
      }
      continue;
    }
    h = fnv_combine_file(h, f);
  }
  return hash_to_string(h);
}

/// @brief The content hash of the baked files @p outputs under @p output_dir,
///        or "?" when one cannot be read.
std::string hash_outputs(const std::filesystem::path& output_dir, const std::vector<std::string>& outputs) {
  std::vector<std::filesystem::path> files;
  for (const auto& out : outputs)
    files.push_back(output_dir / out);
  try {
    return compute_content_hash(files);
  } catch (const std::exception&) {
    return "?";
  }
}

/// @brief Loads the persisted cache at @p cache_path. A missing or corrupt
///        cache is silently treated as empty -- safe, it just means every
///        asset reprocesses once.
cache_map load_cache(const std::filesystem::path& cache_path) {
  cache_map cache;
  std::ifstream file(cache_path);
  std::string text(
      (std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  if (!file || text.empty())
    return cache;

  dynamic_ptr root;
  try {
    root = extensions::from_json(text);
  } catch (const std::exception&) {
    return cache;
  }
  if (!root)
    return cache;

  const auto* entries_field = root->findField<dynamic_ptr>("entries"_key);
  if (!entries_field || !*entries_field)
    return cache;
  const dynamic_ptr& entries = *entries_field;
  for (size_t i = 0; i < entries->size(); ++i) {
    field& f = (*entries)[i];
    if (!f.is<dynamic_ptr>())
      continue;
    dynamic_ptr entry = f.as<dynamic_ptr>();
    if (!entry)
      continue;
    std::string meta_rel = entry->get_as<std::string>("meta_path"_key, "");
    if (meta_rel.empty())
      continue;

    cache_entry ce;
    ce.signature = entry->get_as<std::string>("signature"_key, "");
    ce.content = entry->get_as<std::string>("content"_key, "");
    ce.output_content = entry->get_as<std::string>("output_content"_key, "");
    if (const auto* outs = entry->findField<dynamic_ptr>("outputs"_key)) {
      for (size_t j = 0; j < (*outs)->size(); ++j) {
        field& of = (**outs)[j];
        if (of.is<std::string>())
          ce.outputs.push_back(of.as<std::string>());
      }
    }
    cache[meta_rel] = std::move(ce);
  }
  return cache;
}

/// @brief Persists @p cache to @p cache_path as `{"entries": [...]}`, one
///        `{meta_path, signature, outputs}` object per entry. Hand-written
///        rather than through `bison::extensions::to_json()` -- see
///        `json_write.hpp`'s doc comment for why.
void save_cache(
    const std::filesystem::path& cache_path,
    const cache_map& cache) {
  std::ostringstream oss;
  oss << "{\n  \"entries\": [\n";
  bool first_entry = true;
  for (const auto& [meta_rel, entry] : cache) {
    if (!first_entry)
      oss << ",\n";
    first_entry = false;
    oss << "    {\"meta_path\": " << json_string(meta_rel)
        << ", \"signature\": " << json_string(entry.signature)
        << ", \"content\": " << json_string(entry.content)
        << ", \"output_content\": " << json_string(entry.output_content)
        << ", \"outputs\": [";
    for (size_t i = 0; i < entry.outputs.size(); ++i) {
      if (i)
        oss << ", ";
      oss << json_string(entry.outputs[i]);
    }
    oss << "]}";
  }
  oss << "\n  ]\n}\n";

  std::ofstream file(cache_path, std::ios::trunc);
  file << oss.str();
}

} // namespace

asset_processor::asset_processor(
    asset_processor_options options,
    const toolchain_registry& registry)
    : options_(std::move(options)), registry_(registry) {}

std::vector<asset_process_result> asset_processor::run() {
  const source_tree tree{options_.assets_dir, options_.folders};
  std::filesystem::create_directories(options_.output_dir);
  std::filesystem::path cache_path = options_.output_dir / kCacheFileName;

  // Concurrently accessed once dispatch starts below -- see thread_pool.hpp's
  // doc comment on why bison::synchronized<T> is used here rather than a raw
  // mutex.
  synchronized<cache_map> cache(load_cache(cache_path));

  // The subset filters (the editor's "rebuild folder / type").
  const auto selected = [&](const std::filesystem::path& meta) {
    if (!options_.only_meta.empty() && meta.lexically_normal() != options_.only_meta.lexically_normal())
      return false;
    if (!options_.only_dir.empty()) {
      const auto rel = tree.relative(meta.parent_path()).generic_string();
      if (rel != options_.only_dir && rel.rfind(options_.only_dir + "/", 0) != 0)
        return false;
    }
    if (!options_.only_toolchain.empty()) {
      std::string ignored;
      auto parsed = parse_asset_meta(meta, ignored);
      if (!parsed || parsed->toolchain != options_.only_toolchain)
        return false;
    }
    return true;
  };

  // Every import ends before the first toolchain starts: one may write the
  // sources of several assets (spec/65_import_pipeline section 4). Only then
  // are the .meta files collected, which imports create and remove.
  std::vector<asset_process_result> import_results;
  std::unordered_set<std::string> imported, waiting;
  for (auto& r : run_imports(tree, options_.output_dir, options_.imports,
           [&](const std::string& meta) { return selected(tree.resolve(meta)); })) {
    imported.insert(r.metas.begin(), r.metas.end());
    waiting.insert(r.waiting.begin(), r.waiting.end());
    asset_process_result out;
    out.meta_path = tree.resolve(r.owner);
    out.is_import = true;
    out.processed = r.ran;
    out.success = r.success;
    out.error = std::move(r.error);
    out.warnings = std::move(r.warnings);
    import_results.push_back(std::move(out));
  }

  std::vector<std::filesystem::path> meta_files;
  if (!options_.only_meta.empty() && imported.empty()) {
    if (std::filesystem::exists(options_.only_meta))
      meta_files.push_back(options_.only_meta);
  } else if (std::filesystem::exists(options_.assets_dir)) {
    tree.for_each_file([&](const std::filesystem::path& file, const std::string&) {
      if (file.extension() == ".meta" && !is_package_meta(file))
        meta_files.push_back(file);
    });
    std::sort(meta_files.begin(), meta_files.end(), [&](const auto& a, const auto& b) {
      return tree.relative(a) < tree.relative(b);
    });
  }
  std::erase_if(meta_files, [&](const std::filesystem::path& meta) {
    return !imported.count(tree.relative(meta).generic_string()) && !selected(meta);
  });
  // A .meta holding only an "import" is no asset.
  std::erase_if(meta_files, [](const std::filesystem::path& meta) {
    std::string ignored;
    const auto parsed = parse_asset_meta(meta, ignored);
    return parsed && parsed->toolchain.empty();
  });

  // One slot per discovered .meta file, written by at most one thread each
  // (the task dispatched for that index, if any) -- safe without its own
  // lock since `results` is never resized after this point and no two
  // tasks ever touch the same index.
  std::vector<asset_process_result> results(meta_files.size());

  thread_pool pool(std::max<size_t>(1, options_.worker_count));

  for (size_t i = 0; i < meta_files.size(); ++i) {
    const std::filesystem::path& meta_path = meta_files[i];
    const std::string meta_rel = tree.relative(meta_path).generic_string();
    results[i].meta_path = meta_path;

    std::string parse_error;
    auto parsed = parse_asset_meta(meta_path, parse_error);
    if (!parsed) {
      results[i].success = false;
      results[i].error = parse_error;
      continue;
    }

    std::vector<std::filesystem::path> signature_files{meta_path};
    std::unordered_map<std::string, std::filesystem::path> resolved_sources;
    bool sources_ok = true;
    for (const auto& src : parsed->sources) {
      if (!is_safe_source_path(meta_rel, src.relative_path)) {
        results[i].error = meta_rel + ": source \"" + src.relative_path +
            "\" escapes the assets directory";
        sources_ok = false;
        break;
      }
      // By resource path, so a source may lie in another folder of the tree.
      const std::filesystem::path abs =
          tree.resolve((std::filesystem::path{meta_rel}.parent_path() / src.relative_path).lexically_normal());
      if (!std::filesystem::exists(abs)) {
        results[i].waiting = waiting.count(meta_rel) != 0;
        if (!results[i].waiting)
          results[i].error =
              meta_rel + ": missing source file " + src.relative_path;
        sources_ok = false;
        break;
      }
      resolved_sources[src.role] = abs;
      signature_files.push_back(abs);
    }
    if (!sources_ok) {
      results[i].success = results[i].waiting;
      continue;
    }

    // A hand-made thumbnail beside the .meta is a tracked input too, so
    // adding/editing/removing it rebakes the asset's sidecar.
    std::filesystem::path manual_thumbnail =
        meta_path.parent_path() / (meta_path.stem().string() + ".thumbnail.png");
    std::error_code thumb_ec;
    if (!std::filesystem::is_regular_file(manual_thumbnail, thumb_ec))
      manual_thumbnail.clear();
    else
      signature_files.push_back(manual_thumbnail);

    std::string signature;
    try {
      signature = compute_signature(signature_files);
    } catch (const std::filesystem::filesystem_error& e) {
      results[i].success = false;
      results[i].error = meta_rel + ": " + e.what();
      continue;
    }

    std::string version_suffix;
    if (auto versioned = registry_.find(parsed->toolchain); versioned && versioned->output_version() != 0)
      version_suffix = ":v" + std::to_string(versioned->output_version());
    signature += version_suffix;

    // The inputs' content hash, computed at most once, when needed: to
    // confirm a timestamp mismatch, or to record a new bake.
    std::string content;
    auto content_hash = [&]() -> const std::string& {
      if (content.empty()) {
        try {
          content = compute_content_hash(signature_files) + version_suffix;
        } catch (const std::exception&) {
          content = "?"; // unreadable: never matches, the bake reports it
        }
      }
      return content;
    };

    bool needs_process = options_.force;
    if (!needs_process) {
      std::optional<cache_entry> cached;
      cache.withRLock([&](const cache_map& c) {
        if (auto it = c.find(meta_rel); it != c.end())
          cached = it->second;
      });
      needs_process = !cached;
      for (size_t o = 0; !needs_process && o < cached->outputs.size(); ++o)
        needs_process = !std::filesystem::exists(options_.output_dir / cached->outputs[o]);
      if (!needs_process && cached->signature != signature) {
        // Other timestamps, same bytes: up to date under the new signature,
        // if the outputs are still the baked ones. A source saved by the
        // editor and then reverted has the old bytes beside a newer output.
        needs_process = cached->content.empty() || cached->content != content_hash() ||
            cached->output_content != hash_outputs(options_.output_dir, cached->outputs);
        if (!needs_process)
          cache.withWLock([&](cache_map& c) { c[meta_rel].signature = signature; });
      } else if (!needs_process && cached->content.empty()) {
        // Up to date, from a cache older than content hashes: record one, so
        // the next timestamp change (a copy, an unpacked archive) is checked
        // by content.
        cache.withWLock([&](cache_map& c) { c[meta_rel].content = content_hash(); });
      }
    }

    if (!needs_process) {
      results[i].processed = false;
      results[i].success = true;
      continue;
    }

    toolchain_ptr tc = registry_.find(parsed->toolchain);
    if (!tc) {
      results[i].success = false;
      results[i].error =
          meta_rel + ": unknown toolchain \"" + parsed->toolchain + "\"";
      continue;
    }

    const std::filesystem::path meta_rel_dir = std::filesystem::path{meta_rel}.parent_path();
    std::filesystem::path asset_output_dir = options_.output_dir / meta_rel_dir;
    std::filesystem::create_directories(asset_output_dir);

    pool.enqueue([this,
                  i,
                  &results,
                  &cache,
                  meta_rel,
                  meta = std::move(*parsed),
                  resolved_sources,
                  asset_output_dir,
                  tc,
                  manual_thumbnail,
                  signature,
                  content = content_hash(),
                  meta_abs = meta_path]() {
      toolchain_input input{
          meta.output_name, meta.raw, resolved_sources, asset_output_dir, meta.thumbnail, meta_abs};
      std::vector<std::filesystem::path> outputs;
      std::string error;
      bool ok = tc->process(input, outputs, error);

      // Thumbnail sidecar next to the primary output: a hand-made one wins,
      // else the toolchain's own render when "thumbnail" is true. Failing to
      // produce one never fails the bake (the panel falls back to its icon).
      if (ok && !outputs.empty() && tc->supports_thumbnail()) {
        const auto sidecar = thumbnail_sidecar_path(outputs.front());
        std::error_code ec;
        bool written = false;
        if (!manual_thumbnail.empty()) {
          written = std::filesystem::copy_file(
              manual_thumbnail, sidecar, std::filesystem::copy_options::overwrite_existing, ec);
        } else if (input.thumbnail) {
          thumbnail_image image;
          written = tc->make_thumbnail(input, image) && write_thumbnail_png(sidecar, image);
        }
        if (written)
          outputs.push_back(sidecar);
        else
          std::filesystem::remove(sidecar, ec); // stale sidecar of an earlier bake
      }

      results[i].processed = true;
      results[i].success = ok;
      results[i].error = error;

      if (ok) {
        cache_entry ce;
        ce.signature = signature;
        ce.content = content;
        for (const auto& out : outputs)
          ce.outputs.push_back(
              std::filesystem::relative(out, options_.output_dir)
                  .generic_string());
        ce.output_content = hash_outputs(options_.output_dir, ce.outputs);
        cache.withWLock([&](cache_map& c) { c[meta_rel] = std::move(ce); });
      } else {
        cache.withWLock([&](cache_map& c) { c.erase(meta_rel); });
      }
    });
  }

  pool.wait_idle();

  // Prune entries whose .meta is gone -- not merely outside this run's
  // subset filters.
  cache.withWLock([&](cache_map& c) {
    for (auto it = c.begin(); it != c.end();) {
      if (!std::filesystem::exists(tree.resolve(it->first)))
        it = c.erase(it);
      else
        ++it;
    }
  });

  save_cache(cache_path, cache.copy());
  results.insert(results.begin(), std::make_move_iterator(import_results.begin()),
      std::make_move_iterator(import_results.end()));
  return results;
}

bool is_package_meta(const std::filesystem::path& path) {
  const std::string name = path.filename().string();
  const std::string suffix = ".package.meta";
  return name.size() > suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0;
}

std::vector<asset_cache_record> read_asset_cache(const std::filesystem::path& output_dir) {
  std::vector<asset_cache_record> out;
  for (auto& [meta_rel, ce] : load_cache(output_dir / kCacheFileName))
    out.push_back({meta_rel, ce.outputs});
  std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.meta_path < b.meta_path; });
  return out;
}

} // namespace bdg::genie::toolchains
