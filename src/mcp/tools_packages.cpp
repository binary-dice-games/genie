// MIT License © 2026 Binary Dice Games
/// @file tools_packages.cpp
/// @brief MCP tools listing and building asset packages
///        (spec/36_asset_packages/DESIGN.md section 6.7). Declarations are
///        edited as ordinary files.
#include "src/editor/editor_manager.hpp"
#include "src/mcp/tool_helpers.hpp"
#include "src/mcp/tool_registry.hpp"
#include "src/packaging/package_catalog.hpp"
#include "src/packaging/vfs.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/package_manager.hpp"

#include <algorithm>
#include <chrono>
#include <string>

namespace bdg::genie::mcp {

using namespace bdg::bison;

namespace {

package_manager& packages_of(tool_context& tc) {
  if (!tc.ctx.package_manager)
    throw tool_error("internal", "the session has no package manager");
  return *tc.ctx.package_manager;
}

json build_json(const package_manager::build_status& st) {
  return {{"state", to_string(st.state)}, {"progress", st.progress}, {"stage", st.stage}, {"error", st.error},
      {"packages_written", st.result.packages_written}, {"packages_skipped", st.result.packages_skipped},
      {"files_compressed", st.result.files_compressed}, {"files_reused", st.result.files_reused},
      {"warnings", st.result.warnings}, {"errors", st.result.errors}, {"seconds", st.result.seconds}};
}

json list_packages(tool_context& tc, const json& a) {
  auto& pm = packages_of(tc);
  const bool include_files = a.value("include_files", false);
  // Sizes of the last build's packages, from its catalog.
  std::optional<package_catalog> built;
  if (const auto* cat = pm.catalog()) {
    built = *cat;
  } else if (auto src = pm.source_project()) {
    try {
      built = package_catalog::read(src->catalog_file());
    } catch (const std::exception&) {
      // not built yet
    }
  }
  json list = json::array();
  for (const auto& name : pm.package_names()) {
    const auto files = pm.package_files(name);
    json j = {{"name", name}, {"declaration", pm.declaration_file(name)}, {"file_count", files.size()},
        {"startup", name == pm.startup_package()}};
    if (include_files)
      j["files"] = files;
    if (built)
      if (const auto* entry = built->find_package(name))
        j["built_size"] = entry->size;
    list.push_back(j);
  }
  return {{"packages", list}, {"startup_package", pm.startup_package()}, {"packaged", pm.packaged()},
      {"last_build", build_json(pm.current_build())},
      {"usage", "Declare a package by writing <folder>/<name>.package.meta (JSON, may be {}) under the assets "
                "directory; link packages to a scene with set_fields on its \"packages\" list; build with "
                "build_packages."}};
}

json build_packages(tool_context& tc, const json& a) {
  auto& pm = packages_of(tc);
  if (tc.em.current_play_state(tc.ctx) != editor_manager::play_state::editing)
    throw tool_error("wrong_state", "stop play mode before building");
  try {
    pm.build(a.value("clean", false), false);
  } catch (const std::exception& e) {
    throw tool_error("wrong_state", e.what());
  }
  if (!a.value("wait", true))
    return {{"build", build_json(pm.current_build())}};
  const int timeout = std::clamp(a.value("timeout_seconds", 300), 1, 1800);
  if (!pm.wait_build(std::chrono::seconds(timeout)))
    return {{"build", build_json(pm.current_build())},
        {"note", "still running: call list_packages for last_build, or build_packages again later"}};
  tc.ctx.reload_built_assets(); // the next call sees them
  const auto st = pm.current_build();
  json result = {{"build", build_json(st)}};
  // The tail of the log: what was packed and why it failed.
  const size_t from = st.log.size() > 60 ? st.log.size() - 60 : 0;
  result["log_tail"] = std::vector<std::string>(st.log.begin() + static_cast<std::ptrdiff_t>(from), st.log.end());
  return result;
}

} // namespace

void register_package_tools(tool_registry& reg) {
  tool_def list;
  list.name = "list_packages";
  list.description =
      "Asset packages of the project (spec/36): each declaration with its file count, whether it is the startup "
      "package and its size in the last build; the last build's status. include_files lists each package's files.";
  list.input_schema = {{"type", "object"},
      {"properties", {{"include_files", {{"type", "boolean"}, {"description", "List every package's files"}}}}}};
  list.kind = tool_kind::query;
  list.fn = list_packages;
  reg.add(std::move(list));

  tool_def build;
  build.name = "build_packages";
  build.description =
      "Bake the project and build its .package files, catalog and player project into the build directory "
      "(incremental; clean recompresses everything). Waits for the end by default (the editor is blocked "
      "meanwhile) and returns the status, counts, errors and the log tail. The editor reloads the assets it baked "
      "anew. Refused while playing.";
  build.input_schema = {{"type", "object"},
      {"properties",
          {{"clean", {{"type", "boolean"}, {"description", "Ignore the build cache"}}},
              {"wait", {{"type", "boolean"}, {"description", "Wait for the build to end (default true)"}}},
              {"timeout_seconds", {{"type", "integer"}, {"description", "Longest wait (default 300)"}}}}}};
  build.kind = tool_kind::editor;
  build.fn = build_packages;
  reg.add(std::move(build));
}

} // namespace bdg::genie::mcp
