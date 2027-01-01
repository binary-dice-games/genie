// MIT License © 2026 Binary Dice Games
/// @file import_pipeline.cpp
#include "src/toolchains/import_pipeline.hpp"

#include "src/toolchains/import_merge.hpp"
#include "src/toolchains/importer.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <map>
#include <system_error>

namespace bdg::genie::toolchains {

namespace {

namespace fs = std::filesystem;

constexpr const char* kHashCacheName = ".genie_import_cache.json";
constexpr const char* kStagingName = ".genie_import";

fs::path project_dir_of(const fs::path& assets_dir, const import_options& options) {
  return options.project_dir.empty() ? assets_dir.lexically_normal().parent_path() : options.project_dir;
}

/// The import of @p owner if its text has one; cheap for the many without.
std::optional<import_entry> read_entry(const fs::path& assets_dir, const std::string& owner) {
  std::ifstream in(assets_dir / owner, std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (text.find("\"import\"") == std::string::npos)
    return std::nullopt;
  std::string error;
  auto meta = parse_asset_meta(assets_dir / owner, error);
  if (!meta || !meta->import_section)
    return std::nullopt;
  return import_entry{owner, std::move(*meta->import_section), read_import_lock(import_lock_path(assets_dir / owner))};
}

std::vector<import_entry> find_imports_in(const fs::path& assets_dir);

/// Runs the imports of one pass.
class import_run {
 public:
  import_run(fs::path assets_dir, fs::path output_dir, const import_options& options)
      : assets_dir_(std::move(assets_dir)),
        output_dir_(std::move(output_dir)),
        project_dir_(project_dir_of(assets_dir_, options)),
        options_(options),
        importers_(read_importers(options.importers_dir)),
        hashes_(output_dir_ / kHashCacheName),
        entries_(find_imports_in(assets_dir_)) {}

  std::vector<import_result> run(const std::function<bool(const std::string&)>& selected) {
    std::vector<import_result> results;
    for (import_entry& entry : entries_) {
      bool wanted = selected(entry.owner);
      for (size_t i = 0; entry.lock && !wanted && i < entry.lock->outputs.size(); ++i)
        wanted = !entry.lock->outputs[i].document.empty() && selected(entry.lock->outputs[i].path);
      if (!wanted)
        continue;
      import_result result;
      result.owner = entry.owner;
      result.success = process(entry, result);
      results.push_back(std::move(result));
    }
    hashes_.save();
    return results;
  }

 private:
  /// Handles one import. @return false with `result.error` set on failure.
  bool process(import_entry& entry, import_result& result) {
    const fs::path owner = assets_dir_ / entry.owner;
    const auto fail = [&](const std::string& why) {
      result.error = entry.owner + ": " + why;
      return false;
    };
    std::vector<fs::path> sources;
    for (const auto& source : entry.section.sources) {
      sources.push_back((owner.parent_path() / source).lexically_normal());
      if (fs::path(source).is_absolute() || fs::path(source).has_root_name() ||
          !path_inside(project_dir_, sources.back()))
        return fail("import source \"" + source + "\" is outside the project");
    }
    const importer_info* importer = nullptr;
    if (importers_) {
      const auto it = importers_->find(entry.section.importer);
      if (it == importers_->end())
        return fail("unknown importer \"" + entry.section.importer + "\"");
      importer = &it->second;
    }

    const import_state state = check_import(owner, entry.section, entry.lock ? &*entry.lock : nullptr,
        importer ? std::optional{importer->version} : std::nullopt, project_dir_, assets_dir_, hashes_);
    const bool forced = options_.force && options_.mode == import_mode::run;
    if (!state.stale && !forced)
      return true;
    const std::string reason = "the import is out of date: " + state.reason;
    if (options_.mode == import_mode::check)
      return fail(reason);
    if (options_.mode == import_mode::skip) {
      result.warnings.push_back(entry.owner + ": " + reason);
      if (!state.outputs_exist) {
        result.waiting.push_back(entry.owner);
        for (size_t i = 0; entry.lock && i < entry.lock->outputs.size(); ++i)
          if (!entry.lock->outputs[i].document.empty())
            result.waiting.push_back(entry.lock->outputs[i].path);
      }
      return true;
    }
    // Without the art or the tools, what the last import wrote still bakes.
    const auto cannot_run = [&](const std::string& why) {
      if (!state.outputs_exist || forced)
        return fail("cannot import: " + why);
      result.warnings.push_back(entry.owner + ": " + reason + ", but cannot run: " + why);
      return true;
    };
    if (!state.missing_input.empty())
      return cannot_run(state.missing_input + " is missing");
    std::error_code ec;
    for (size_t i = 0; i < sources.size(); ++i)
      if (!fs::is_regular_file(sources[i], ec))
        return fail("missing import source " + entry.section.sources[i]);
    if (!importer)
      return cannot_run("the importers (tools/import) were not found");
    if (!python_)
      python_ = find_python(options_.python);
    if (python_->empty())
      return cannot_run("Python was not found; install it or set GENIE_PYTHON");

    // Hashed before the run: a file saved meanwhile counts as changed.
    std::map<std::string, std::string> before;
    for (const auto& source : sources)
      if (const auto rel = path_inside(project_dir_, source))
        before[*rel] = hashes_.hash(source);
    if (entry.lock)
      for (const auto& input : entry.lock->inputs)
        before[input.path] = hashes_.hash(project_dir_ / input.path);

    const fs::path work = output_dir_ / kStagingName;
    fs::remove_all(work, ec);
    fs::create_directories(work / "assets", ec);
    if (ec)
      return fail("cannot create " + work.string() + ": " + ec.message());
    struct cleanup {
      const fs::path& dir;
      ~cleanup() {
        std::error_code ignored;
        fs::remove_all(dir, ignored);
      }
    } remove_work{work};

    if (options_.log)
      options_.log("importing " + entry.owner + " (" + (state.stale ? state.reason : std::string{"forced"}) + ")");
    importer_request request{sources, owner.stem().string(), entry.section.options,
        fs::absolute(owner.parent_path()).lexically_normal(), fs::absolute(work / "assets"), fs::absolute(work)};
    for (auto& source : request.sources)
      source = fs::absolute(source);
    const importer_result done = run_importer(*python_, importer->script, request, options_.log);
    if (done.state == importer_result::status::unavailable)
      return cannot_run(done.error);
    if (done.state == importer_result::status::failed)
      return fail(done.error);

    import_lock lock;
    lock.importer = entry.section.importer;
    lock.version = importer->version;
    lock.settings = import_settings_hash(entry.section, request.name);
    std::vector<fs::path> inputs = sources;
    inputs.insert(inputs.end(), done.inputs.begin(), done.inputs.end());
    for (const auto& input : inputs) {
      const auto rel = path_inside(project_dir_, input);
      if (!rel)
        return fail("it reads " + input.generic_string() + ", which is outside the project");
      if (std::any_of(lock.inputs.begin(), lock.inputs.end(), [&](const auto& i) { return i.path == *rel; }))
        continue;
      const auto known = before.find(*rel);
      lock.inputs.push_back({*rel, known != before.end() ? known->second : hashes_.hash(input)});
    }

    const import_merge_input merge{
        work / "assets", assets_dir_, entry.owner, entry.lock ? &*entry.lock : nullptr, options_.overwrite_edits};
    import_merge_plan plan;
    std::string error;
    if (!plan_import_merge(merge, plan, error))
      return fail(error);
    if (plan.outputs.empty())
      return fail("the importer wrote nothing");
    lock.outputs = plan.outputs;
    if (!check_overlaps(entry, lock, error))
      return fail(error);
    if (!plan.conflicts.empty()) {
      error = "these generated files were edited, and importing would lose that:";
      for (const auto& path : plan.conflicts)
        error += " " + path + ";";
      return fail(error + " undo the edits, import with --overwrite_edits, or remove the \"import\" section");
    }
    if (!apply_import_merge(merge, plan, error) ||
        !write_text_atomically(import_lock_path(owner), import_lock_text(lock), error))
      return fail(error);

    result.ran = true;
    result.warnings = std::move(plan.warnings);
    for (auto& warning : result.warnings)
      warning = entry.owner + ": " + warning;
    for (const auto& o : lock.outputs)
      if (!o.document.empty())
        result.metas.push_back(o.path);
    entry.lock = std::move(lock);
    return true;
  }

  /// Two imports may not write one file, nor may one read what any of them
  /// wrote: the order of the imports would matter.
  bool check_overlaps(const import_entry& own, const import_lock& lock, std::string& error) const {
    const auto assets = path_inside(project_dir_, assets_dir_);
    const auto reads = [&](const import_lock& reader, const import_lock& writer) -> const std::string* {
      for (const auto& i : reader.inputs)
        if (assets && i.path.rfind(*assets + "/", 0) == 0)
          for (const auto& o : writer.outputs)
            if (i.path.compare(assets->size() + 1, std::string::npos, o.path) == 0)
              return &o.path;
      return nullptr;
    };
    if (const auto* path = reads(lock, lock)) {
      error = "it reads " + *path + ", which it also generates";
      return false;
    }
    for (const auto& other : entries_) {
      if (other.owner == own.owner)
        continue;
      for (const auto& o : lock.outputs)
        if (o.path == other.owner || other.generates(o.path)) {
          error = "it generates " + o.path + ", which belongs to the import of " + other.owner;
          return false;
        }
      if (!other.lock)
        continue;
      const auto* read = reads(lock, *other.lock);
      if (const auto* path = read ? read : reads(*other.lock, lock)) {
        error = *path + " is generated by one import and read by another (" + other.owner + ")";
        return false;
      }
    }
    return true;
  }

  fs::path assets_dir_;
  fs::path output_dir_;
  fs::path project_dir_;
  const import_options& options_;
  std::optional<std::map<std::string, importer_info>> importers_;
  file_hash_cache hashes_;
  std::vector<import_entry> entries_;
  std::optional<std::string> python_; ///< Looked for once, when first needed.
};

} // namespace

bool import_entry::generates(const std::string& path) const {
  return lock && std::any_of(lock->outputs.begin(), lock->outputs.end(), [&](const auto& o) { return o.path == path; });
}

namespace {

std::vector<import_entry> find_imports_in(const fs::path& assets_dir) {
  std::vector<import_entry> out;
  std::error_code ec;
  for (fs::recursive_directory_iterator it(assets_dir, ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code file_ec;
    if (it->path().extension() == ".meta" && it->is_regular_file(file_ec))
      if (auto entry = read_entry(assets_dir, it->path().lexically_relative(assets_dir).generic_string()))
        out.push_back(std::move(*entry));
  }
  std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.owner < b.owner; });
  return out;
}

/// An external folder is a project of its own to its imports: their sources,
/// outputs and lock files stay in it, the same for every project sharing it.
import_options folder_options(const import_options& options, const source_location& at) {
  import_options own = options;
  if (!at.prefix.empty())
    own.project_dir = at.dir;
  return own;
}

} // namespace

std::vector<import_entry> find_imports(const source_tree& sources) {
  std::vector<import_entry> out = find_imports_in(sources.root());
  for (const source_folder& folder : sources.folders())
    for (import_entry& entry : find_imports_in(folder.dir)) {
      entry.owner = folder.name + "/" + entry.owner;
      out.push_back(std::move(entry));
    }
  std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.owner < b.owner; });
  return out;
}

std::optional<import_entry> find_import_of(const source_tree& sources, const std::string& meta) {
  const source_location at = sources.locate(meta);
  const std::string rel = at.rel.generic_string();
  auto found = read_entry(at.dir, rel);
  if (!found)
    for (auto& entry : find_imports_in(at.dir))
      if (entry.generates(rel)) {
        found = std::move(entry);
        break;
      }
  if (found)
    found->owner = at.prefix + found->owner;
  return found;
}

import_state import_status(const import_entry& entry, const source_tree& sources, const fs::path& output_dir,
    const import_options& options) {
  const source_location at = sources.locate(entry.owner);
  std::optional<uint32_t> version;
  if (const auto importers = read_importers(options.importers_dir))
    if (const auto it = importers->find(entry.section.importer); it != importers->end())
      version = it->second.version;
  file_hash_cache hashes(output_dir / kHashCacheName);
  return check_import(at.dir / at.rel, entry.section, entry.lock ? &*entry.lock : nullptr, version,
      project_dir_of(at.dir, folder_options(options, at)), at.dir, hashes);
}

bool detach_import(const source_tree& sources, const std::string& owner, std::string& error) {
  const fs::path file = sources.resolve(owner);
  nlohmann::ordered_json doc;
  {
    std::ifstream in(file, std::ios::binary);
    doc = nlohmann::ordered_json::parse(in, nullptr, /*allow_exceptions=*/false);
  }
  if (!doc.is_object() || !doc.contains("import")) {
    error = owner + " has no \"import\" section";
    return false;
  }
  doc.erase("import");
  std::error_code ec;
  if (!doc.contains("toolchain"))
    fs::remove(file, ec);
  else if (!write_text_atomically(file, doc.dump(2) + "\n", error))
    return false;
  fs::remove(import_lock_path(file), ec);
  return true;
}

std::vector<import_result> run_imports(const source_tree& sources, const fs::path& output_dir,
    const import_options& options, const std::function<bool(const std::string&)>& selected) {
  if (options.mode == import_mode::off)
    return {};
  std::vector<import_result> results = import_run(sources.root(), output_dir, options).run(selected);
  for (const source_folder& folder : sources.folders()) {
    const std::string prefix = folder.name + "/";
    const import_options own = folder_options(options, {folder.dir, prefix, {}});
    for (import_result& r : import_run(folder.dir, output_dir, own).run(
             [&](const std::string& meta) { return selected(prefix + meta); })) {
      r.owner = prefix + r.owner;
      if (!r.error.empty())
        r.error = prefix + r.error;
      for (std::string& warning : r.warnings)
        warning = prefix + warning;
      for (auto* metas : {&r.metas, &r.waiting})
        for (std::string& meta : *metas)
          meta = prefix + meta;
      results.push_back(std::move(r));
    }
  }
  return results;
}

} // namespace bdg::genie::toolchains
