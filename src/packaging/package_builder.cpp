// MIT License © 2026 Binary Dice Games
/**
 * @file package_builder.cpp
 * @brief The package build pipeline (spec/36_asset_packages section 5).
 */
#include "src/packaging/package_builder.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/packaging/package_archive.hpp"
#include "src/packaging/package_catalog.hpp"
#include "src/packaging/package_declaration.hpp"
#include "src/packaging/package_links.hpp"
#include "src/packaging/vfs.hpp"
#include "src/scene/scene.hpp"

#include <miniz.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <sstream>
#include <thread>

namespace bdg::genie {

using json = nlohmann::ordered_json;

const char* to_string(package_build_state s) {
  switch (s) {
    case package_build_state::idle:
      return "idle";
    case package_build_state::running:
      return "running";
    case package_build_state::succeeded:
      return "succeeded";
    case package_build_state::failed:
      return "failed";
    case package_build_state::cancelled:
      return "cancelled";
  }
  return "idle";
}

namespace {

// ── Small helpers ────────────────────────────────────────────────────────────

constexpr int kBuildCacheFormat = 1;

struct file_stat {
  std::uint64_t size = 0;
  std::int64_t mtime = 0;
  bool exists = false;
};

file_stat stat_of(const std::filesystem::path& p) {
  file_stat s;
  std::error_code ec;
  s.size = static_cast<std::uint64_t>(std::filesystem::file_size(p, ec));
  if (ec)
    return {};
  s.mtime = static_cast<std::int64_t>(std::filesystem::last_write_time(p, ec).time_since_epoch().count());
  s.exists = !ec;
  return s;
}

std::uint64_t fnv(std::uint64_t h, const std::string& s) {
  for (unsigned char c : s) {
    h ^= c;
    h *= 1099511628211ull;
  }
  return h;
}

std::string hex(std::uint64_t v) {
  std::ostringstream o;
  o << std::hex << std::setw(16) << std::setfill('0') << v;
  return o.str();
}

std::string new_build_id() {
  std::random_device rd;
  std::mt19937_64 rng((static_cast<std::uint64_t>(rd()) << 32) ^ rd() ^
                      static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()));
  return hex(rng());
}

std::string read_text(const std::filesystem::path& p) {
  std::ifstream in(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

std::string human_bytes(std::uint64_t n) {
  std::ostringstream o;
  o << std::fixed << std::setprecision(1);
  if (n >= 1024ull * 1024ull)
    o << double(n) / (1024.0 * 1024.0) << " MB";
  else if (n >= 1024ull)
    o << double(n) / 1024.0 << " KB";
  else
    o << n << " B";
  return o.str();
}

std::string parent_dir(const std::string& rel) {
  const auto slash = rel.find_last_of('/');
  return slash == std::string::npos ? std::string{"."} : rel.substr(0, slash);
}

// ── Build cache ──────────────────────────────────────────────────────────────

struct cached_file {
  std::uint64_t size = 0;
  std::int64_t mtime = 0;
  std::uint32_t crc32 = 0;
};

struct cached_package {
  std::string signature;
  std::string build_id;
  std::uint64_t size = 0;
  std::string description;
  std::map<std::string, cached_file> files;
};

struct cached_scene {
  std::uint64_t size = 0;
  std::int64_t mtime = 0;
  std::string deps_signature;
  std::vector<used_file> used;
};

struct build_cache {
  std::map<std::string, cached_package> packages;
  std::map<std::string, cached_scene> scenes;
};

build_cache read_cache(const std::filesystem::path& file) {
  build_cache c;
  const std::string text = read_text(file);
  if (text.empty())
    return c;
  try {
    auto j = json::parse(text);
    if (j.value("format", 0) != kBuildCacheFormat)
      return c;
    for (const auto& p : j.at("packages")) {
      cached_package cp;
      cp.signature = p.at("signature").get<std::string>();
      cp.build_id = p.at("build_id").get<std::string>();
      cp.size = p.at("size").get<std::uint64_t>();
      cp.description = p.value("description", std::string{});
      for (const auto& f : p.at("files"))
        cp.files[f.at("path").get<std::string>()] = {
            f.at("size").get<std::uint64_t>(), f.at("mtime").get<std::int64_t>(), f.at("crc32").get<std::uint32_t>()};
      c.packages[p.at("name").get<std::string>()] = std::move(cp);
    }
    for (const auto& s : j.at("scenes")) {
      cached_scene cs;
      cs.size = s.at("size").get<std::uint64_t>();
      cs.mtime = s.at("mtime").get<std::int64_t>();
      cs.deps_signature = s.at("deps_signature").get<std::string>();
      for (const auto& u : s.at("used"))
        cs.used.push_back({u.at("path").get<std::string>(), u.value("via", std::string{})});
      c.scenes[s.at("path").get<std::string>()] = std::move(cs);
    }
  } catch (const std::exception&) {
    return {}; // a corrupt cache only costs a full rebuild
  }
  return c;
}

std::string cache_to_json(const build_cache& c) {
  json j;
  j["format"] = kBuildCacheFormat;
  j["packages"] = json::array();
  for (const auto& [name, p] : c.packages) {
    json files = json::array();
    for (const auto& [path, f] : p.files)
      files.push_back({{"path", path}, {"size", f.size}, {"mtime", f.mtime}, {"crc32", f.crc32}});
    j["packages"].push_back({{"name", name}, {"signature", p.signature}, {"build_id", p.build_id}, {"size", p.size},
        {"description", p.description}, {"files", files}});
  }
  j["scenes"] = json::array();
  for (const auto& [path, s] : c.scenes) {
    json used = json::array();
    for (const auto& u : s.used)
      used.push_back({{"path", u.path}, {"via", u.via}});
    j["scenes"].push_back({{"path", path}, {"size", s.size}, {"mtime", s.mtime}, {"deps_signature", s.deps_signature},
        {"used", used}});
  }
  return j.dump(1) + "\n";
}

} // namespace

// ── package_builder::state ───────────────────────────────────────────────────

/// @brief Per-run state shared by the steps.
struct package_builder::state {
  const package_build_options& options;
  const progress_fn& progress;
  const std::atomic<bool>& cancel;
  package_build_result result;
  std::mutex mutex; // guards lines/fraction/result counters from writer threads
  std::vector<std::string> lines;
  float fraction = 0.0f;
  std::string stage;
  std::string detail;

  state(const package_build_options& o, const progress_fn& p, const std::atomic<bool>& c)
      : options(o), progress(p), cancel(c) {}

  void log(const std::string& line) {
    std::lock_guard lock(mutex);
    lines.push_back(line);
  }
  void error(const std::string& message) {
    {
      std::lock_guard lock(mutex);
      result.errors.push_back(message);
      if (result.error.empty())
        result.error = message;
    }
    log("error: " + message);
  }
  void warning(const std::string& message) {
    {
      std::lock_guard lock(mutex);
      result.warnings.push_back(message);
    }
    log("warning: " + message);
  }
  /// @brief Report progress (monotonic); flushes queued log lines. One thread
  ///        at a time: the callback runs outside `mutex`.
  void report(float f, const std::string& new_stage, const std::string& new_detail = {}) {
    package_build_progress p;
    {
      std::lock_guard lock(mutex);
      fraction = std::max(fraction, std::min(f, 1.0f));
      if (!new_stage.empty())
        stage = new_stage;
      detail = new_detail;
      p.fraction = fraction;
      p.stage = stage;
      p.detail = detail;
      p.lines.swap(lines);
    }
    if (progress)
      progress(p);
  }
};

package_builder::package_builder(package_build_options options, progress_fn progress)
    : options_(std::move(options)), progress_(std::move(progress)) {}

package_build_result package_builder::run(const std::atomic<bool>& cancel) {
  const auto started = std::chrono::steady_clock::now();
  state st(options_, progress_, cancel);
  const project& proj = options_.source;
  const auto packages_dir = proj.build_dir / "packages";
  const auto cache_file = proj.build_dir / kPackageBuildCacheName;

  auto finish = [&](package_build_state s) {
    st.result.state = s;
    st.result.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    std::ostringstream summary;
    summary << to_string(s) << ": " << st.result.packages_written << " package(s) written, "
            << st.result.packages_skipped << " up to date; " << st.result.files_compressed << " file(s) compressed, "
            << st.result.files_reused << " reused; " << st.result.errors.size() << " error(s), "
            << st.result.warnings.size() << " warning(s) in " << std::fixed << std::setprecision(1)
            << st.result.seconds << " s";
    st.log(summary.str());
    st.report(s == package_build_state::succeeded ? 1.0f : st.fraction, "done");
    return st.result;
  };
  auto cancelled = [&] { return cancel.load(); };

  if (proj.packaged) {
    st.error("cannot build a packaged project");
    return finish(package_build_state::failed);
  }
  if (proj.startup_package.empty()) {
    st.error(proj.manifest.generic_string() + ": \"startup_package\" is required to build packages");
    return finish(package_build_state::failed);
  }

  // ── 1. Bake ──
  st.report(0.0f, "bake");
  if (options_.bake) {
    st.log("baking " + proj.assets_dir.generic_string());
    st.report(0.0f, "bake"); // flush before the processor's own output
    std::string error;
    if (!options_.bake(error)) {
      st.error("bake failed" + (error.empty() ? std::string{} : ": " + error));
      return finish(package_build_state::failed);
    }
  }
  if (cancelled())
    return finish(package_build_state::cancelled);

  // ── 2. Declarations ──
  st.report(0.15f, "declarations");
  std::vector<std::string> decl_errors;
  auto decls = scan_package_declarations(proj.sources(), decl_errors);
  for (const auto& e : decl_errors)
    st.error(e);
  std::set<std::string> known;
  for (const auto& d : decls)
    known.insert(d.name);
  if (!known.count(proj.startup_package))
    st.error("startup package \"" + proj.startup_package + "\" is not declared (add " + proj.startup_package +
             kPackageMetaSuffix + " to a folder of " + proj.assets_dir.generic_string() + ")");
  st.log(std::to_string(decls.size()) + " package declaration(s)");

  // ── 3. Assign files ──
  st.report(0.17f, "assign");
  auto assignment = assign_files(decls, proj.sources(), proj.resources_dir);
  for (const auto& e : assignment.errors)
    st.error(e);
  for (const auto& d : decls)
    if (assignment.files[d.name].empty())
      st.error("package \"" + d.name + "\" has no files");
  if (!assignment.unassigned.empty()) {
    std::map<std::string, int> by_dir;
    for (const auto& f : assignment.unassigned)
      ++by_dir[parent_dir(f)];
    std::string list;
    for (const auto& [dir, n] : by_dir)
      list += (list.empty() ? "" : ", ") + dir + " (" + std::to_string(n) + ")";
    st.warning(std::to_string(assignment.unassigned.size()) + " baked file(s) are in no package and will not ship: " +
               list);
  }
  if (cancelled())
    return finish(package_build_state::cancelled);

  // ── 4. Scene links ──
  st.report(0.2f, "links");
  build_cache old_cache = options_.clean ? build_cache{} : read_cache(cache_file);
  build_cache new_cache;
  package_catalog catalog;
  catalog.startup_package = proj.startup_package;
  catalog.files = assignment.owner;
  std::set<std::string> referenced; // packages some visible set contains
  referenced.insert(proj.startup_package);

  auto assets = asset_manager::instantiate(proj.resources_dir, nullptr);
  auto deps_signature = [&](const std::vector<used_file>& used) {
    std::uint64_t h = 1469598103934665603ull;
    for (const auto& u : used) {
      const auto s = stat_of(proj.resources_dir / u.path);
      h = fnv(h, u.path + "|" + std::to_string(s.size) + "|" + std::to_string(s.mtime));
    }
    return hex(h);
  };
  // Used files of a scene, through the cache when nothing it used changed.
  auto used_files_of = [&](const std::string& scene_path, std::vector<std::string>& linked) -> std::vector<used_file> {
    const auto file = proj.resources_dir / scene_path;
    const auto s = stat_of(file);
    scene_ptr sc = scene::load(scene_path, proj.resources_dir);
    linked = sc->packages();
    auto it = old_cache.scenes.find(scene_path);
    if (it != old_cache.scenes.end() && it->second.size == s.size && it->second.mtime == s.mtime &&
        it->second.deps_signature == deps_signature(it->second.used)) {
      new_cache.scenes[scene_path] = it->second;
      return it->second.used;
    }
    auto used = discover_used_files(*sc, *assets);
    new_cache.scenes[scene_path] = {s.size, s.mtime, deps_signature(used), used};
    return used;
  };

  std::vector<std::string> scenes;
  for (const auto& [file, pkg] : assignment.owner)
    if (file.size() > 6 && file.compare(file.size() - 6, 6, ".scene") == 0)
      scenes.push_back(file);
  const std::string loading_scene = [&] {
    if (!proj.settings)
      return std::string{};
    const auto* loading = proj.settings->findField<bison::dynamic_ptr>(bison::key_t{"loading"});
    if (!loading || !*loading)
      return std::string{};
    return (*loading)->get_as<std::string>(bison::key_t{"scene"}, std::string{});
  }();
  for (std::size_t i = 0; i < scenes.size(); ++i) {
    if (cancelled())
      return finish(package_build_state::cancelled);
    const auto& scene_path = scenes[i];
    st.report(0.2f + 0.08f * float(i) / float(std::max<std::size_t>(scenes.size(), 1)), "links", scene_path);
    try {
      std::vector<std::string> linked;
      auto used = used_files_of(scene_path, linked);
      const bool startup_only = scene_path == loading_scene;
      if (startup_only)
        linked.clear(); // the loading scene may use the startup package only
      for (const auto& issue :
           check_scene_links(scene_path, linked, used, assignment.owner, known, proj.startup_package)) {
        if (issue.error)
          st.error(issue.message);
        else
          st.warning(issue.message);
      }
      const auto own = assignment.owner[scene_path];
      auto vis = visible_set(own, proj.startup_package, linked);
      referenced.insert(vis.begin(), vis.end());
      vis.erase(std::remove(vis.begin(), vis.end(), proj.startup_package), vis.end());
      catalog.scenes[scene_path] = vis;
    } catch (const std::exception& e) {
      st.error(scene_path + ": cannot load scene: " + e.what());
    }
  }

  // ── 5. Validate the startup closure ──
  st.report(0.28f, "validate");
  auto require_startup = [&](const std::string& path, const std::string& what) {
    if (path.empty())
      return;
    const auto it = assignment.owner.find(path);
    if (it == assignment.owner.end())
      st.error(what + " \"" + path + "\" is in no package; it must be in the startup package \"" +
               proj.startup_package + "\"");
    else if (it->second != proj.startup_package)
      st.error(what + " \"" + path + "\" is in package \"" + it->second + "\"; it must be in the startup package \"" +
               proj.startup_package + "\"");
  };
  require_startup(proj.startup_scene, "startup scene");
  for (const auto& m : proj.input_maps)
    require_startup(m, "input map");
  require_startup(loading_scene, "loading scene");
  for (const auto& d : decls)
    if (!referenced.count(d.name))
      st.warning("package \"" + d.name + "\" is not linked by any scene");
  if (!st.result.errors.empty()) {
    st.log("build stopped: fix the errors above; nothing was written");
    return finish(package_build_state::failed);
  }
  if (cancelled())
    return finish(package_build_state::cancelled);

  // ── 6. Write packages ──
  const std::string build_id = new_build_id();
  catalog.build_id = build_id;
  std::error_code ec;
  std::filesystem::create_directories(packages_dir, ec);

  struct package_job {
    const package_declaration* decl = nullptr;
    std::string signature;
    bool up_to_date = false;
    std::vector<std::string> files;
    std::vector<file_stat> stats;
    std::unique_ptr<package_writer> writer;
    cached_package cached;
    std::uint64_t bytes = 0; // uncompressed input bytes (progress weight)
  };
  std::vector<package_job> jobs;
  std::uint64_t total_bytes = 0;
  for (const auto& d : decls) {
    package_job job;
    job.decl = &d;
    job.files = assignment.files[d.name];
    std::uint64_t h = fnv(1469598103934665603ull, read_text(d.meta_file));
    h = fnv(h, d.compression + "|" + std::to_string(kPackageFormat));
    for (const auto& f : job.files) {
      job.stats.push_back(stat_of(proj.resources_dir / f));
      h = fnv(h, f + "|" + std::to_string(job.stats.back().size) + "|" + std::to_string(job.stats.back().mtime));
      job.bytes += job.stats.back().size;
    }
    job.signature = hex(h);
    const auto file = packages_dir / (d.name + kPackageExtension);
    auto old = old_cache.packages.find(d.name);
    if (old != old_cache.packages.end() && old->second.signature == job.signature) {
      const auto s = stat_of(file);
      std::string error;
      auto existing = s.exists && s.size == old->second.size ? package_archive::open_file(file, &error) : nullptr;
      if (existing && existing->build_id() == old->second.build_id) {
        job.up_to_date = true;
        job.cached = old->second;
      }
    }
    if (!job.up_to_date)
      total_bytes += job.bytes;
    jobs.push_back(std::move(job));
  }

  std::atomic<std::uint64_t> bytes_done{0};
  std::atomic<std::size_t> files_done{0};
  std::size_t files_total = 0;
  for (const auto& j : jobs)
    if (!j.up_to_date)
      files_total += j.files.size();
  std::mutex pack_report_mutex;
  auto pack_progress = [&] {
    // Until the report is delivered: a worker held up in between would hand
    // over older numbers after newer ones.
    std::lock_guard lock(pack_report_mutex);
    const float f = total_bytes ? float(double(bytes_done.load()) / double(total_bytes)) : 1.0f;
    st.report(0.3f + 0.65f * f, "pack",
        "packing " + std::to_string(files_done.load()) + "/" + std::to_string(files_total) + " files, " +
            human_bytes(bytes_done.load()));
  };
  std::atomic<bool> failed{false};

  auto write_package = [&](package_job& job) {
    const auto& d = *job.decl;
    const auto file = packages_dir / (d.name + kPackageExtension);
    std::shared_ptr<const package_archive> previous;
    cached_package* old = nullptr;
    if (!options_.clean) {
      auto it = old_cache.packages.find(d.name);
      if (it != old_cache.packages.end()) {
        old = &it->second;
        previous = package_archive::open_file(file);
      }
    }
    job.writer = std::make_unique<package_writer>(file);
    job.cached.signature = job.signature;
    job.cached.build_id = build_id;
    job.cached.description = d.description;
    for (std::size_t i = 0; i < job.files.size(); ++i) {
      if (cancelled() || failed.load())
        return;
      const auto& path = job.files[i];
      const auto& s = job.stats[i];
      bool reused = false;
      if (previous && old) {
        auto cf = old->files.find(path);
        const auto* entry = previous->entry(path);
        if (cf != old->files.end() && cf->second.size == s.size && cf->second.mtime == s.mtime && entry &&
            entry->crc32 == cf->second.crc32 && job.writer->copy_raw(*previous, path)) {
          job.cached.files[path] = cf->second;
          reused = true;
          st.log("= " + path + " (reused)");
          std::lock_guard lock(st.mutex);
          ++st.result.files_reused;
        }
      }
      if (!reused) {
        auto data = vfs::read_all(proj.resources_dir / path);
        if (!data) {
          st.error("cannot read " + (proj.resources_dir / path).generic_string());
          failed = true;
          return;
        }
        package_compression c = d.compression == "store" ? package_compression::store
            : d.compression == "deflate"                 ? package_compression::deflate
                                                         : auto_compression(path);
        if (c == package_compression::deflate && must_store(path)) {
          if (d.compression == "deflate")
            st.warning(path + ": streamed media is stored uncompressed");
          c = package_compression::store;
        }
        const auto before = job.writer->bytes_written();
        try {
          job.writer->add(path, *data, c);
        } catch (const std::exception& e) {
          st.error(e.what());
          failed = true;
          return;
        }
        const auto crc = static_cast<std::uint32_t>(
            mz_crc32(MZ_CRC32_INIT, reinterpret_cast<const unsigned char*>(data->data()), data->size()));
        job.cached.files[path] = {s.size, s.mtime, crc};
        st.log("+ " + path + " (" + (c == package_compression::store ? "store" : "deflate") + ", " +
               human_bytes(data->size()) + " -> " + human_bytes(job.writer->bytes_written() - before) + ")");
        std::lock_guard lock(st.mutex);
        ++st.result.files_compressed;
      }
      bytes_done += s.size;
      ++files_done;
      pack_progress();
    }
    json manifest;
    manifest["format"] = kPackageFormat;
    manifest["name"] = d.name;
    manifest["description"] = d.description;
    manifest["build_id"] = build_id;
    manifest["engine_version"] = "genie";
    manifest["files"] = json::array();
    for (const auto& [path, f] : job.cached.files)
      manifest["files"].push_back({{"path", path}, {"size", f.size}, {"crc32", f.crc32}});
    try {
      job.writer->finish(manifest.dump(1));
    } catch (const std::exception& e) {
      st.error(e.what());
      failed = true;
    }
  };

  std::vector<package_job*> todo;
  for (auto& job : jobs) {
    if (job.up_to_date) {
      st.log("skip " + job.decl->name + " (up to date)");
      ++st.result.packages_skipped;
    } else {
      todo.push_back(&job);
    }
  }
  pack_progress();
  {
    std::atomic<std::size_t> next{0};
    auto worker = [&] {
      for (std::size_t i = next++; i < todo.size(); i = next++)
        write_package(*todo[i]);
    };
    unsigned n = options_.workers ? options_.workers : std::max(1u, std::thread::hardware_concurrency());
    n = static_cast<unsigned>(std::min<std::size_t>(n, std::max<std::size_t>(todo.size(), 1)));
    std::vector<std::thread> threads;
    for (unsigned t = 1; t < n; ++t)
      threads.emplace_back(worker);
    worker();
    for (auto& t : threads)
      t.join();
  }
  if (failed.load())
    return finish(package_build_state::failed); // writers' destructors delete their temp files
  if (cancelled())
    return finish(package_build_state::cancelled);

  // ── 7. Commit packages, then catalog, player manifest and cache ──
  st.report(0.95f, "write");
  try {
    for (auto* job : todo) {
      job->writer->commit();
      job->cached.size = stat_of(packages_dir / (job->decl->name + kPackageExtension)).size;
      ++st.result.packages_written;
    }
    for (auto& job : jobs) {
      new_cache.packages[job.decl->name] = job.cached;
      catalog.packages.push_back({job.decl->name, job.decl->name + kPackageExtension, job.cached.size,
          job.cached.build_id, job.decl->description});
    }
    // Packages whose declaration is gone.
    for (const auto& entry : std::filesystem::directory_iterator(packages_dir, ec)) {
      const auto p = entry.path();
      if (p.extension() == kPackageExtension && !known.count(p.stem().string())) {
        std::filesystem::remove(p, ec);
        st.log("- " + p.filename().string() + " (declaration removed)");
      }
    }
    write_file_atomically(proj.build_dir / "packages" / "catalog.json", catalog.to_json());

    json player = json::object();
    try {
      player = json::parse(read_text(proj.manifest));
    } catch (const std::exception&) {
    }
    for (const char* k : {"assets_dir", "resources_dir", "folders", "build_dir"})
      player.erase(k);
    player["packaged"] = true;
    player["packages_dir"] = "packages";
    if (!proj.packages_url.empty())
      player["packages_url"] = proj.packages_url;
    write_file_atomically(proj.build_dir / kProjectManifestName, player.dump(2) + "\n");
    write_file_atomically(cache_file, cache_to_json(new_cache));
  } catch (const std::exception& e) {
    st.error(e.what());
    return finish(package_build_state::failed);
  }
  return finish(package_build_state::succeeded);
}

// ── bake_project ─────────────────────────────────────────────────────────────

std::string bake_command(const project& p, const std::filesystem::path& processor, const std::string& imports) {
  auto quote = [](const std::filesystem::path& path) { return "\"" + path.string() + "\""; };
  return quote(processor) + " --assets_dir=" + quote(p.assets_dir) + " --output_dir=" + quote(p.resources_dir) +
      " --project_dir=" + quote(p.root) + " --imports=" + imports;
}

bool bake_project(const project& p, const std::filesystem::path& processor,
    const std::function<void(const std::string&)>& log, std::string& error, const std::string& imports) {
  std::error_code ec;
  if (!std::filesystem::is_directory(p.assets_dir, ec))
    return true; // a project shipped pre-baked
  if (processor.empty() || !std::filesystem::exists(processor, ec)) {
    error = "no genie_asset_processor in this build";
    return false;
  }
  std::string cmd = bake_command(p, processor, imports) + " 2>&1";
#if defined(_WIN32)
  cmd = "\"" + cmd + "\""; // cmd.exe strips one outer quote pair
  FILE* pipe = _popen(cmd.c_str(), "r");
#else
  FILE* pipe = popen(cmd.c_str(), "r");
#endif
  if (!pipe) {
    error = "cannot start " + processor.string();
    return false;
  }
  std::string line;
  char buf[512];
  while (std::fgets(buf, sizeof buf, pipe)) {
    line += buf;
    if (!line.empty() && line.back() == '\n') {
      line.pop_back();
      if (log)
        log(line);
      line.clear();
    }
  }
  if (!line.empty() && log)
    log(line);
#if defined(_WIN32)
  const int status = _pclose(pipe);
#else
  const int status = pclose(pipe);
#endif
  if (status != 0) {
    error = "genie_asset_processor reported errors";
    return false;
  }
  return true;
}

} // namespace bdg::genie
